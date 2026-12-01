"""为筛选赛和留出赛生成互不复用的开局。"""
import argparse
import hashlib
import json
import random
from collections import Counter
from pathlib import Path

from .rules import Position, SIZE

ROOT = Path(__file__).resolve().parents[1]
VERSION = 1
MIN_PLIES, MAX_PLIES = 4, 7
KINDS = ("screen", "holdout", "training")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def canonical(moves):
    # 颜色不能交换；同色着序和棋盘边缘距离不作为新形状的证据。
    if not moves:
        return ()
    variants = []
    for swap in (False, True):
        for sx in (1, -1):
            for sy in (1, -1):
                pts = [(i % 2, sx * (y if swap else x), sy * (x if swap else y))
                       for i, (x, y) in enumerate(moves)]
                mx, my = min(x for _, x, _ in pts), min(y for _, _, y in pts)
                variants.append(tuple(sorted((c, x - mx, y - my) for c, x, y in pts)))
    return min(variants)


def family_key(moves):
    if len(moves) < 3:
        raise ValueError("family requires three plies")
    shape = canonical(moves[:3])
    return "p3-" + "-".join(f"{c}.{x}.{y}" for c, x, y in shape)


def distance(a, b):
    return max(abs(a[0]-b[0]), abs(a[1]-b[1]))


def compact_family(moves):
    a, b, c = moves[:3]
    # 家族键不区分两枚黑子的着序，交换后能紧凑生成的也要留给比赛池。
    return ((distance(a, b) <= 2 and min(distance(c, a), distance(c, b)) <= 2)
            or (distance(c, b) <= 2 and min(distance(a, c), distance(a, b)) <= 2))


def acceptable(moves, kind="screen"):
    pos = Position(moves)
    if pos.result or not MIN_PLIES <= len(moves) <= MAX_PLIES:
        return False
    if any(not 3 <= z < SIZE - 3 for xy in moves for z in xy):
        return False
    if kind == "training" and compact_family(moves):
        return False
    for i, point in enumerate(moves[1:], 1):
        if min(distance(point, earlier) for earlier in moves[:i]) > (4 if kind == "training" and i < 3 else 2):
            return False
    # 未阻挡五格窗口里已有三子就退回开发集；这是粗筛，不能证明局面均衡。
    for (x, y), side in pos.cells.items():
        for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
            for offset in range(5):
                x0, y0 = x - dx*offset, y - dy*offset
                x1, y1 = x0 + 4*dx, y0 + 4*dy
                if not all(0 <= n < SIZE for n in (x0, y0, x1, y1)):
                    continue
                colors = [pos.cells.get((x0 + k*dx, y0 + k*dy)) for k in range(5)]
                if 1-side not in colors and colors.count(side) >= 3:
                    return False
    return True


def read_pool(folder, expected_kind=None):
    folder = Path(folder)
    meta = json.loads((folder/"pool-manifest.json").read_bytes())
    data = (folder/"openings.json").read_bytes()
    rows = json.loads(data)
    allowed = (expected_kind,) if isinstance(expected_kind, str) else expected_kind
    if (meta["schema"] != VERSION or meta["kind"] not in KINDS
            or (allowed is not None and meta["kind"] not in allowed)
            or digest(data) != meta["openings_sha256"]
            or not isinstance(rows, list) or not rows or meta["count"] != len(rows)):
        raise ValueError(f"invalid pool receipt: {folder}")
    if meta["kind"] == "holdout" and not (meta.get("screen_sha256") and meta.get("freeze_sha256")):
        raise ValueError(f"unfrozen holdout: {folder}")
    ids, families, positions = set(), set(), set()
    for row in rows:
        moves, name = row["moves"], row["id"]
        if not isinstance(name, str) or not name or name in ids or not acceptable(moves, meta["kind"]):
            raise ValueError(f"invalid opening: {name} in {folder}")
        family, board = family_key(moves), canonical(moves)
        if row["family"] != family or family in families or board in positions:
            raise ValueError(f"duplicate or mislabeled opening: {name} in {folder}")
        ids.add(name)
        families.add(family)
        positions.add(board)
    return meta, rows


def legacy_rows(text):
    for n, line in enumerate(text.splitlines(), 1):
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        if len(fields) < 4 or len(fields) % 2:
            raise ValueError(f"invalid legacy opening on line {n}")
        nums = list(map(int, fields[2:]))
        yield list(zip(nums[::2], nums[1::2]))


def gui_histories(text):
    lines = text.splitlines()
    if not lines or lines[0].strip() != "gomoku-record 1":
        raise ValueError("unsupported GUI record")
    moves = []
    for line in lines[1:]:
        parts = line.split()
        if not parts or parts[0] in ("meta", "end"):
            continue
        if parts[0] == "undo" and len(parts) == 3 and 0 < int(parts[2]) <= len(moves):
            del moves[-int(parts[2]):]
        elif (parts[0] == "move" and len(parts) >= 6 and int(parts[2]) == len(moves)+1
              and parts[5] == "BW"[len(moves) % 2]):
            moves.append((int(parts[3]), int(parts[4])))
            if len(moves) <= MAX_PLIES:
                yield moves.copy()
        else:
            raise ValueError(f"unsupported GUI event: {line}")


class History:
    def __init__(self):
        self.families, self.positions, self.sources = set(), set(), {}

    def add(self, moves):
        pos = Position(moves)
        if len(pos.moves) >= 3:
            self.families.add(family_key(pos.moves))
        for size in range(MIN_PLIES, min(MAX_PLIES, len(pos.moves))+1):
            self.positions.add(canonical(pos.moves[:size]))

    def read(self, path, fmt):
        path = Path(path).resolve()
        if str(path) in self.sources:
            return
        try:
            data = path.read_bytes()
            text = data.decode("utf-8-sig")
            if fmt == "legacy":
                histories = legacy_rows(text)
            elif fmt == "gui":
                histories = gui_histories(text)
            elif fmt == "teacher":
                histories = (json.loads(s)["history"] for s in text.splitlines() if s.strip())
            else:
                obj = json.loads(text)
                if fmt == "schedule":
                    histories = (r["moves"] for r in obj["schedule"])
                elif fmt == "receipt":
                    histories = [obj["history"]]
                elif fmt == "probe":
                    histories = [obj["opening"]["moves"]]
                elif fmt == "openings" and isinstance(obj, list):
                    histories = (r["moves"] for r in obj)
                else:
                    raise ValueError("unrecognized source format")
            count = 0
            for moves in histories:
                if not isinstance(moves, (list, tuple)):
                    raise ValueError("invalid history")
                self.add(moves)
                count += 1
            if not count and fmt not in ("gui",):
                raise ValueError("empty historical source")
        except (ValueError, KeyError, TypeError, OSError) as exc:
            raise ValueError(f"cannot index {path}: {exc}") from exc
        self.sources[str(path)] = dict(sha256=digest(data), kind=fmt, histories=count)

    def contains(self, moves):
        # 即使两条着序的前三手不同，也不能重复使用已见过的中间盘面。
        return (family_key(moves) in self.families or any(
            canonical(moves[:n]) in self.positions for n in range(MIN_PLIES, len(moves)+1)))


def index_history(root, extra):
    hist = History()
    hist.read(root/"tools/openings.txt", "legacy")
    for required in ("development.json", "smoke.json", "challenger-probes.json"):
        hist.read(root/"arena/openings"/required, "openings")
    for path in sorted((root/"arena/openings").glob("*.json")):
        hist.read(path, "openings")
    for folder in (root/"records", root/".local/build/records"):
        for path in sorted(folder.glob("*.txt")):
            hist.read(path, "gui")
    for folder in sorted((root/"runs").glob("*")):
        if not folder.is_dir():
            continue
        # 正式赛也保存开局池凭据，但退役的依据是实际赛程和走过的棋谱。
        if (folder/"manifest.json").is_file():
            hist.read(folder/"manifest.json", "schedule")
            for path in sorted(folder.glob("game-*/receipt.json")):
                hist.read(path, "receipt")
        elif (folder/"pool-manifest.json").is_file():
            read_pool(folder)
            hist.read(folder/"openings.json", "openings")
        elif (folder/"probe-manifest.json").is_file():
            hist.read(folder/"probe-manifest.json", "probe")
        elif (folder/"teacher-manifest.json").is_file():
            hist.read(folder/"labels.jsonl", "teacher")
        else:
            raise ValueError(f"unclassified run directory: {folder}")
    for path in extra:
        hist.read(path, "legacy" if path.suffix.lower() == ".txt" else "openings")
    return hist


def sample(rng, kind="screen"):
    moves = [(7, 7)]
    while len(moves) < 5:
        x, y = rng.choice(moves)
        radius = 4 if kind == "training" and len(moves) < 3 else 2
        p = (x + rng.randint(-radius, radius), y + rng.randint(-radius, radius))
        if p not in moves and all(3 <= z < SIZE-3 for z in p):
            moves.append(p)
    return moves


def encoded(value):
    return (json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False)+"\n").encode("utf-8")


def build(kind, seed, count, out, *, root=ROOT, source=None, extra=(), screen=None, freeze=None):
    if kind not in KINDS or not seed or not 1 <= count <= 500:
        raise ValueError("invalid pool mode, seed or count")
    if out.exists():
        raise FileExistsError(out)
    if (kind == "holdout") != bool(screen and freeze) or (kind != "holdout" and (screen or freeze)):
        raise ValueError("holdout requires both --screen and --freeze; other kinds accept neither")
    seed_hash = digest(seed.encode("utf-8"))
    source_info = dict(generator="wide-prefix-training-v1" if kind == "training" else "connected-central-five-v1")
    hist = index_history(root, extra)
    frozen = {}
    if screen:
        prior, _ = read_pool(screen, "screen")
        if prior["seed_sha256"] == seed_hash:
            raise ValueError("holdout seed must be independent of screen seed")
        hist.read(screen/"openings.json", "openings")
        protocol = freeze.read_bytes()
        if not protocol.strip():
            raise ValueError("empty freeze file")
        frozen = dict(screen_sha256=prior["openings_sha256"], freeze_sha256=digest(protocol),
                      screen=str(screen.resolve()), freeze=str(freeze.resolve()))
    rng = random.Random(seed)
    if source:
        data = source.read_bytes()
        candidates = json.loads(data)
        if not isinstance(candidates, list) or not candidates:
            raise ValueError("expected nonempty opening array")
        for row in candidates:
            if not isinstance(row, dict) or not isinstance(row.get("moves"), list):
                raise ValueError("expected opening objects with a moves list")
            Position(row["moves"])
        rng.shuffle(candidates)
        source_info = dict(path=str(source.resolve()), sha256=digest(data))
    else:
        candidates = (dict(moves=sample(rng, kind)) for _ in range(max(5000, 500*count)))
    rows, rejected = [], Counter()
    for item in candidates:
        moves = item["moves"]
        if not acceptable(moves, kind):
            rejected["shape_filter"] += 1
            continue
        if hist.contains(moves):
            rejected["known_family_or_board"] += 1
            continue
        name = f"{kind}-{len(rows)+1:03d}"
        row = dict(id=name, name=str(item.get("name", item.get("id", name))),
                   family=family_key(moves), moves=moves)
        rows.append(row)
        hist.add(moves)
        if len(rows) == count:
            break
    if len(rows) < count:
        raise ValueError(f"only {len(rows)}/{count} eligible families; no files written ({dict(rejected)})")
    payload = encoded(rows)
    manifest = dict(schema=VERSION, kind=kind, count=count, seed=seed, seed_sha256=seed_hash,
                    openings_sha256=digest(payload), input=source_info, excluded_sources=hist.sources,
                    rejected=dict(rejected), tool_sha256=digest(Path(__file__).read_bytes()),
                    rules_sha256=digest(Path(__file__).with_name("rules.py").read_bytes()),
                    limits="D4+translation, color-preserving shapes; family=3-ply prefix. "
                           "Local history only, not a proof of balance or strategic independence.", **frozen)
    out.mkdir(exist_ok=False)
    for filename, data in (("openings.json", payload), ("pool-manifest.json", encoded(manifest))):
        with (out/filename).open("xb") as handle:
            handle.write(data)
    return read_pool(out, kind)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("kind", choices=KINDS)
    p.add_argument("--seed", required=True)
    p.add_argument("--count", type=int, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--input", dest="source", type=Path)
    p.add_argument("--exclude", dest="extra", action="append", type=Path, default=[])
    p.add_argument("--screen", type=Path)
    p.add_argument("--freeze", type=Path)
    args = p.parse_args()
    try:
        receipt, _ = build(**vars(args))
    except (OSError, KeyError, TypeError, ValueError) as exc:
        p.exit(2, f"pool: {exc}\n")
    print(f"{args.out}  {receipt['count']} families  sha256={receipt['openings_sha256']}")


if __name__ == "__main__":
    main()
