"""训练小型 CPU 策略网，只写入新目录；验证集用于选轮，不能当成比赛留出集。"""
import argparse
from collections import defaultdict
from dataclasses import dataclass
import hashlib
import json
import math
import os
from pathlib import Path

# 小矩阵来自同一批棋盘；默认避免 BLAS 为每次乘法额外调度大量线程。
os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
os.environ.setdefault("MKL_NUM_THREADS", "1")
import numpy as np

from arena.pool import canonical, family_key
from arena.rules import Position, SIZE
from . import model


@dataclass
class Sample:
    family: str
    history: tuple
    target: np.ndarray


def sha_file(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def save(path, value):
    with path.open("x", encoding="utf-8") as f:
        json.dump(value, f, ensure_ascii=False, indent=2, allow_nan=False)
        f.write("\n")


def load_samples(folder):
    manifest = folder / "dataset.json"
    info = json.loads(manifest.read_bytes())
    if info.get("schema") != 1 or info.get("kind") != "katagomo-policy-dataset":
        raise ValueError("不支持的数据集版本或用途")
    samples, hh = [], hashlib.sha256()
    with (folder / "samples.jsonl").open("rb") as f:
        for i, line in enumerate(f, 1):
            hh.update(line)
            row = json.loads(line)
            pos = Position(row["history"])
            hist = tuple(pos.moves)
            if pos.result or len(hist) < 3 or row["family"] != family_key(hist):
                raise ValueError(f"第 {i} 行棋盘或家族非法")
            side = ("black", "white")[len(hist) % 2]
            if row.get("side", side) != side:
                raise ValueError(f"第 {i} 行行动方标签不符")
            y = np.array(row["policy"], dtype=np.float32)
            if (y.shape != (SIZE * SIZE,) or not np.isfinite(y).all() or (y < 0).any() or
                    abs(float(y.sum()) - 1) > .001 or any(y[b*SIZE+a] != 0 for a, b in hist)):
                raise ValueError(f"第 {i} 行策略分布非法")
            samples.append(Sample(row["family"], hist, y / y.sum()))
    if (type(info.get("count")) is not int or not samples or len(samples) != info["count"] or
            hh.hexdigest() != info.get("samples_sha256")):
        raise ValueError("数据集为空、数量不符或文件指纹不符")
    return samples, {"dataset_sha256": sha_file(manifest), "samples_sha256": hh.hexdigest()}


def split_samples(samples, seed, fraction):
    if not 0 < fraction < 1:
        raise ValueError("验证比例应在 0 与 1 之间")
    parent = {s.family:s.family for s in samples}
    def find(k):
        while parent[k] != k:
            parent[k] = parent[parent[k]]
            k = parent[k]
        return k
    owners = {}
    for s in samples:
        # 着序不同也可能到达同一盘面，保守地把整个家族一起留在同一侧。
        key = canonical(s.history)
        other = owners.setdefault(key, s.family)
        a, b = sorted((find(other), find(s.family)))
        parent[b] = a
    components = defaultdict(list)
    for family in sorted(parent):
        components[find(family)].append(family)
    if len(components) < 2:
        raise ValueError("排除同盘泄漏后不足两个可独立划分的家族组")
    rng = np.random.default_rng(seed)
    ids = sorted(components)
    rng.shuffle(ids)
    nv = min(len(ids)-1, max(1, round(len(ids) * fraction)))
    valid = set(ids[:nv])
    train, val = [], []
    for s in samples:
        (val if find(s.family) in valid else train).append(s)
    return train, val, {"validation_groups": [components[i] for i in ids[:nv]],
                        "training_groups": [components[i] for i in ids[nv:]],
                        "training_rows":len(train), "validation_rows":len(val)}


def transform(array, symmetry):
    if symmetry & 4:
        array = np.flip(array, axis=-1)
    return np.rot90(array, symmetry & 3, axes=(-2, -1))


def tensors(rows, rng=None):
    xs, ys = [], []
    for s in rows:
        x, y = model.planes(s.history), s.target.reshape(SIZE, SIZE)
        if rng is not None:
            sym = int(rng.integers(8))
            x, y = transform(x, sym), transform(y, sym)
        xs.append(x)
        ys.append(y.ravel())
    return np.stack(xs), np.stack(ys)


def metrics(weights, rows, batch_size):
    groups = defaultdict(list)
    for i in range(0, len(rows), batch_size):
        subset = rows[i:i+batch_size]
        x, y = tensors(subset)
        ce, prob = model.batch(weights, x, y)
        for s, target, p, loss in zip(subset, y, prob, ce):
            best = int(np.argmax(target))
            # 稳定排序使相同分数的策略在不同平台有相同的诊断口径。
            order = np.argsort(-p, kind="stable")[:3]
            legal = target[target > 0]
            ent = float(-np.sum(legal * np.log(legal)))
            groups[s.family].append((float(loss), float(loss)-ent, float(best==order[0]),
                                     float(best in order), math.log(SIZE*SIZE-len(s.history))))
    by_family = [np.mean(v, axis=0) for v in groups.values()]
    mean = np.mean(by_family, axis=0)
    return dict(zip(("cross_entropy","kl_teacher_student","teacher_top1","teacher_top3",
                     "uniform_legal_cross_entropy"), map(float, mean)))


def train(data, out, epochs=12, seed=1, batch_size=16, lr=.002, val_fraction=.2, progress=False):
    if epochs < 1 or batch_size < 1 or not np.isfinite(lr) or not 0 < lr <= 1 or seed < 0:
        raise ValueError("非法训练参数")
    if out.exists():
        raise FileExistsError(out)
    samples, digests = load_samples(data)
    training, val, split = split_samples(samples, seed, val_fraction)
    out.mkdir(parents=True, exist_ok=False)
    save(out/"split.json", split)
    w = model.initialize(seed)
    m = {k:np.zeros_like(v) for k,v in w.items()}
    v = {k:np.zeros_like(a) for k,a in w.items()}
    initial = metrics(w, val, batch_size)
    rng = np.random.default_rng(np.random.SeedSequence([seed, 1]))
    step, best_epoch, best_ce, best = 0, 0, math.inf, None
    curve = []
    for epoch in range(1, epochs+1):
        order = rng.permutation(len(training))
        loss_sum = 0.
        for i in range(0, len(order), batch_size):
            subset = [training[j] for j in order[i:i+batch_size]]
            x,y = tensors(subset, rng)
            losses,_,grads = model.batch(w, x, y, True)
            loss_sum += float(losses.sum(dtype=np.float64))
            step += 1
            for k,g in grads.items():
                if not np.isfinite(g).all():
                    raise ValueError("非有限梯度，未导出候选权重")
                m[k] *= .9
                m[k] += .1*g
                v[k] *= .999
                v[k] += .001*g*g
                w[k] -= lr*(m[k]/(1-.9**step))/(np.sqrt(v[k]/(1-.999**step))+1e-8)
        measured = metrics(w, val, batch_size)
        epoch_row = dict(epoch=epoch, augmented_training_cross_entropy=loss_sum/len(training),
                         validation_family_mean=measured)
        curve.append(epoch_row)
        if measured["cross_entropy"] < best_ce:
            best_ce, best_epoch = measured["cross_entropy"], epoch
            best = {k:t.copy() for k,t in w.items()}
        if progress:
            print(f"epoch {epoch}: train_ce={loss_sum/len(training):.5f} val_ce={measured['cross_entropy']:.5f}",
                  flush=True)
    if best is None:
        raise ValueError("没有有限的验证结果")
    model.write_weights(out/"policy.bin", best)
    report = dict(schema=1, kind="neural-policy-training", format=model.MAGIC.decode(),
                  data=str(data.resolve()), **digests, seed=seed, epochs=epochs, batch_size=batch_size,
                  learning_rate=lr, validation_fraction=val_fraction, optimizer="Adam",
                  device="NumPy CPU", numpy=np.__version__, augmentation="one uniform D4 per training sample per epoch",
                  split_sha256=sha_file(out/"split.json"), initial_validation_family_mean=initial, epochs_log=curve,
                  trainable_parameters=sum(a.size for a in w.values()), selected_epoch=best_epoch,
                  selected_validation_family_mean=curve[best_epoch-1]["validation_family_mean"],
                  policy_sha256=sha_file(out/"policy.bin"), policy_bytes=(out/"policy.bin").stat().st_size,
                  code_sha256={p.name:sha_file(p) for p in (Path(__file__), Path(model.__file__))},
                  limitation="验证家族用来选择权重；这里只验证教师策略拟合。不得据此推断实战胜率或达到 Rapfi 水平。")
    save(out/"training.json", report)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--epochs", type=int, default=12)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--batch-size", type=int, default=16)
    parser.add_argument("--lr", type=float, default=.002)
    parser.add_argument("--val-fraction", type=float, default=.2)
    args = parser.parse_args()
    try:
        report = train(**vars(args), progress=True)
    except (ValueError, OSError, KeyError, TypeError) as exc:
        parser.exit(1, f"train: {exc}\n")
    print(f"best epoch={report['selected_epoch']} policy_sha256={report['policy_sha256']}")
