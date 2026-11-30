"""GMPOL001：单线程 C++ 推理与 NumPy 训练共用的行主序策略网络。"""
from pathlib import Path

import numpy as np

from arena.rules import Position, SIZE

MAGIC = b"GMPOL001"
SHAPES = {"W1": (8, 5, 5, 5), "b1": (8,), "W2": (8, 8, 3, 3),
          "b2": (8,), "W3": (8,), "b3": (1,)}
BYTE_COUNT = len(MAGIC) + 4 * sum(int(np.prod(s)) for s in SHAPES.values())


def encode(history):
    pos = Position(history)
    if pos.result:
        raise ValueError("终局不能作为策略训练或提名输入")
    return planes(pos.moves)


def planes(validated_history):
    turn = len(validated_history) % 2
    a = np.zeros((5, SIZE, SIZE), dtype=np.float32)
    for i, (x, y) in enumerate(validated_history):
        a[int(i % 2 != turn), y, x] = 1
    if validated_history:
        x, y = validated_history[-1]
        a[2, y, x] = 1
    a[3].fill(1 - turn)
    a[4].fill(1)
    return a


def initialize(seed):
    rng = np.random.default_rng(seed)
    def matrix(shape, fan_in):
        return (rng.normal(size=shape) * np.sqrt(2 / fan_in)).astype(np.float32)
    return {k: np.zeros(s, np.float32) if k.startswith("b") else
            matrix(s, {"W1": 125, "W2": 72, "W3": 8}[k]) for k, s in SHAPES.items()}


def write_weights(path, weights):
    if set(weights) != set(SHAPES):
        raise ValueError("权重字段不符")
    blob = bytearray(MAGIC)
    for key, shape in SHAPES.items():
        value = np.asarray(weights[key], dtype="<f4")
        if value.shape != shape or not np.isfinite(value).all():
            raise ValueError("权重形状或值非法：" + key)
        blob.extend(value.tobytes(order="C"))
    with Path(path).open("xb") as f:
        f.write(blob)


def load_weights(path):
    path = Path(path)
    if path.stat().st_size != BYTE_COUNT:
        raise ValueError("权重大小不匹配")
    blob = path.read_bytes()
    if len(blob) != BYTE_COUNT or not blob.startswith(MAGIC):
        raise ValueError("权重版本或大小不匹配")
    flat = np.frombuffer(blob, dtype="<f4", offset=len(MAGIC))
    if not np.isfinite(flat).all():
        raise ValueError("权重包含非有限值")
    offset, result = 0, {}
    for key, shape in SHAPES.items():
        count = int(np.prod(shape))
        result[key] = flat[offset:offset + count].reshape(shape).astype(np.float32, copy=True)
        offset += count
    return result


def _columns(x, k, dilation):
    border = (k // 2) * dilation
    xp = np.pad(x, ((0, 0), (0, 0), (border, border), (border, border)))
    s = 2 * border + 1
    windows = np.lib.stride_tricks.sliding_window_view(xp, (s, s), axis=(2, 3))
    return np.ascontiguousarray(windows[..., ::dilation, ::dilation].transpose(0, 2, 3, 1, 4, 5)
                                ).reshape(-1, x.shape[1] * k * k)


def _nchw(flat, n):
    return flat.reshape(n, SIZE, SIZE, -1).transpose(0, 3, 1, 2)


def _forward(w, x):
    n = len(x)
    c1 = _columns(x, 5, 1)
    h1 = np.maximum(c1 @ w["W1"].reshape(8, -1).T + w["b1"], 0)
    c2 = _columns(_nchw(h1, n), 3, 2)
    h2 = np.maximum(c2 @ w["W2"].reshape(8, -1).T + w["b2"], 0)
    z = (h2 @ w["W3"] + w["b3"]).reshape(n, SIZE * SIZE)
    return z, (c1, h1, c2, h2)


def logits(weights, x):
    a = np.asarray(x, dtype=np.float32)
    if a.shape != (5, SIZE, SIZE):
        raise ValueError("应传入一张 CHW 棋盘")
    return _forward(weights, a[None])[0].reshape(SIZE, SIZE)


def distribution(z, legal):
    if not np.isfinite(z).all() or not legal.any(axis=1).all():
        raise ValueError("非有限分数或无合法着")
    shifted = np.where(legal, z, -np.inf)
    peak = shifted.max(axis=1, keepdims=True)
    exp = np.exp(shifted - peak)
    total = exp.sum(axis=1, keepdims=True)
    return exp / total, (peak + np.log(total)).ravel()


def batch(weights, x, target, gradient=False):
    z, (c1, h1, c2, h2) = _forward(weights, x)
    legal = (x[:, :2].sum(axis=1) == 0).reshape(target.shape)
    prob, logsum = distribution(z, legal)
    losses = logsum - (target * z).sum(axis=1)
    if not gradient:
        return losses, prob
    n = len(x)
    dz = ((prob - target) / n).reshape(-1, 1)
    dh2 = (dz * weights["W3"]) * (h2 > 0)
    dc2 = (dh2 @ weights["W2"].reshape(8, -1)).reshape(n, SIZE, SIZE, 8, 3, 3)
    # 空洞卷积的多个窗口重叠，传到同一格的所有梯度必须相加。
    padded = np.zeros((n, SIZE + 4, SIZE + 4, 8), dtype=np.float32)
    for j in range(3):
        for i in range(3):
            padded[:, 2*j:2*j+SIZE, 2*i:2*i+SIZE] += dc2[..., j, i]
    dh1 = padded[:, 2:2+SIZE, 2:2+SIZE].reshape(-1, 8) * (h1 > 0)
    grad = {"W3": (h2.T @ dz).ravel(), "b3": dz.sum(axis=0),
            "W2": (dh2.T @ c2).reshape(SHAPES["W2"]), "b2": dh2.sum(axis=0),
            "W1": (dh1.T @ c1).reshape(SHAPES["W1"]), "b1": dh1.sum(axis=0)}
    return losses, prob, grad
