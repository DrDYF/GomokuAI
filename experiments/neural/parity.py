"""在固定非对称局面上，逐格核对 Python 和原生策略网的落点坐标与原始分数。"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys

import numpy as np

from arena.rules import SIZE
from .model import encode, load_weights, logits


CASES = {
    "empty-black": (),
    "corner-white": ((0, 14),),
    "off-axis-black": ((1, 4), (13, 2), (14, 14), (0, 8)),
    "asymmetric-white": ((8, 7), (9, 7), (4, 10), (7, 6), (8, 9), (14, 4), (0, 13)),
    "same-stones-order-a": ((0, 0), (13, 1), (8, 7), (7, 6), (7, 8)),
    "same-stones-order-b": ((7, 8), (13, 1), (8, 7), (7, 6), (0, 0)),
    "edge-black": ((0, 3), (2, 1), (0, 4), (1, 4), (0, 6), (2, 2), (1, 1), (1, 0),
                   (4, 3), (4, 2), (7, 6), (14, 13)),
}


def point(idx):
    return [int(idx % SIZE), int(idx // SIZE)]


def compare(history, ref, raw, atol, rtol):
    if not all(math.isfinite(v) and v >= 0 for v in (atol, rtol)):
        raise ValueError("绝对、相对容差须为非负有限数")
    py = np.asarray(ref, dtype=np.float64).reshape(-1)
    cpp = np.asarray(raw, dtype=np.float64)
    if py.shape != (SIZE*SIZE,) or cpp.shape != py.shape or not np.isfinite([py, cpp]).all():
        raise ValueError("要求两组各 225 个有限原始分数")
    delta = np.abs(py - cpp)
    band = atol + rtol * np.maximum(np.abs(py), np.abs(cpp))
    legal = np.ones(SIZE*SIZE, dtype=bool)
    for x,y in history:
        legal[y*SIZE+x] = False
    if not legal.any():
        raise ValueError("没有可比较的合法着")
    a = int(np.argmax(np.where(legal, py, -np.inf)))
    b = int(np.argmax(np.where(legal, cpp, -np.inf)))
    tie_band = float(band[a] + band[b])
    py_gap = float(py[a] - py[b])
    cpp_gap = float(cpp[b] - cpp[a])
    top = "same" if a == b else ("near_tie" if max(py_gap, cpp_gap) <= tie_band else "mismatch")
    bad = int(np.count_nonzero(delta > band))
    imax = int(np.argmax(delta))
    return dict(ok=not bad and top!="mismatch", bad_cells=bad, max_abs=float(delta[imax]),
                worst_xy=point(imax), py_top=point(a), cpp_top=point(b), top=top,
                py_top_gap=py_gap, cpp_top_gap=cpp_gap, tie_tolerance=tie_band)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run(exe, model, atol, rtol):
    exe, model = exe.resolve(strict=True), model.resolve(strict=True)
    w = load_weights(model)
    report = dict(exe_sha256=digest(exe), model_sha256=digest(model), atol=atol, rtol=rtol, cases={})
    for name, history in CASES.items():
        cmd = [str(exe), str(model), *(f"{x},{y}" for x,y in history)]
        result = subprocess.run(cmd, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise ValueError(f"{name}：原生程序退出码 {result.returncode}："
                             + result.stderr.decode("utf-8", errors="replace")[:400])
        native = json.loads(result.stdout)
        if not isinstance(native, list) or any(type(v) not in (float, int) for v in native):
            raise ValueError(f"{name}：原生输出不是数值数组")
        report["cases"][name] = compare(history, logits(w, encode(history)), native, atol, rtol)
    report["ok"] = all(r["ok"] for r in report["cases"].values())
    report["cells_compared"] = SIZE*SIZE*len(CASES)
    report["max_abs"] = max(r["max_abs"] for r in report["cases"].values())
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--exe", type=Path, required=True)
    p.add_argument("--model", type=Path, required=True)
    p.add_argument("--atol", type=float, default=2e-5)
    p.add_argument("--rtol", type=float, default=2e-5)
    a = p.parse_args()
    try:
        result = run(a.exe, a.model, a.atol, a.rtol)
    except (ValueError, TypeError, OSError, subprocess.TimeoutExpired) as exc:
        p.exit(1, f"parity: {exc}\n")
    print(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False))
    return int(not result["ok"])


if __name__ == "__main__":
    sys.exit(main())
