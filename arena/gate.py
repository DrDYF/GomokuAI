"""冻结正式挑战条件；按完整换色对、开局家族和执色复核比赛。"""
import argparse
import hashlib
import json
import math
from pathlib import Path, PureWindowsPath
import random
import re
import sys

from .audit import audit
from .opponents import gomokuai_settings


BOOT_SEED = 412761
BOOT_SAMPLES = 10000
COLORS = ("black", "white")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(json.dumps(data, sort_keys=True, ensure_ascii=False,
                                     separators=(",", ":"), allow_nan=False).encode()).hexdigest()


def hex_digest(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value) is not None


def profile_digest(p, request_ms):
    # 安装路径不代表版本；实际加载的相对文件名、内容和启动参数才代表版本。
    cwd = PureWindowsPath(p["cwd"])
    files = {PureWindowsPath(k).relative_to(cwd).as_posix(): v for k, v in p["hashes"].items()}
    arguments = p["command"]
    exe = p["exe"]
    require(files.keys() == {exe, *p.get("files", [])} and all(map(hex_digest, files.values())),
            "引擎或依赖缺少有效指纹")
    require(PureWindowsPath(arguments[0]) == cwd / exe and arguments[1:] == p["args"],
            "实际启动参数与配置不符")
    settings = {k: v for k, v in p.items() if k not in ("cwd", "command", "hashes")}
    require(p["threads"] == 1 and p["protocol"] in ("gomocup", "tcp-json"), "非法引擎配置")
    if p["protocol"] == "tcp-json":
        settings["wire_settings"] = gomokuai_settings(p.get("preset", "legacy-no-book"), request_ms)
    return digest([settings, files])


def scheduled_seeds(plan):
    rows = plan["schedule"]
    require(isinstance(rows, list) and rows and len(rows) % 2 == 0, "换色赛程不完整")
    candidate, opponent = (rows[0][c] for c in COLORS)
    require(candidate != opponent and all(isinstance(s, str) and s for s in (candidate, opponent))
            and set(plan["profiles"]) == {candidate, opponent}, "参赛双方不唯一")
    seen, seeds = set(), []
    for a, b in zip(rows[::2], rows[1::2]):
        require((a["black"], a["white"]) == (candidate, opponent)
                and (b["black"], b["white"]) == (opponent, candidate), "对手或换色顺序改变")
        seed = {k: a[k] for k in ("id", "family", "moves")}
        require(all(a[k] == b[k] for k in seed) and isinstance(a["family"], str) and a["family"]
                and isinstance(a["id"], str) and a["id"] and a["id"] not in seen, "开局配对无效")
        seeds.append(seed)
        seen.add(a["id"])
    return candidate, opponent, seeds


def declaration_bytes(terms):
    return (json.dumps(terms, ensure_ascii=False, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def current_plan(config, candidate, opponent):
    from .runner import ROOT, engine_profiles, engine_request_ms, sha
    return dict(rules="freestyle15", threads=1, budget_ms=60000, request_ms=engine_request_ms(60000),
                profiles=engine_profiles(config, (candidate, opponent)), config_sha256=sha(config),
                arena_sha256={f.name: sha(f) for f in (ROOT / "arena").glob("*.py")})


def selection(plan, candidate, opponent, families, minimum_score, minimum_white_score):
    from .runner import engine_request_ms
    require(plan["rules"] == "freestyle15" and plan["threads"] == 1 and plan["budget_ms"] == 60000
            and plan["request_ms"] == engine_request_ms(60000), "正式赛必须固定 60 秒、请求余量和单线程")
    require(opponent == "gomokuai-top" and opponent != candidate and set(plan["profiles"]) == {candidate, opponent}
            and plan["profiles"][opponent].get("protocol") == "tcp-json"
            and plan["profiles"][opponent].get("preset") == "gomocup-scaled-v451", "正式赛对手或候选不符")
    require(type(families) is int and 16 <= families <= 500 and 0.55 <= minimum_score <= 1
            and 0.50 <= minimum_white_score <= 1, "家族数或统计门槛无效")
    judges = plan["arena_sha256"]
    require({"gate.py", "runner.py", "audit.py", "pool.py", "protocol.py", "rules.py", "opponents.py"} <= judges.keys()
            and all(map(hex_digest, judges.values())) and hex_digest(plan["config_sha256"]), "裁判或配置指纹缺失")
    profiles = {n: profile_digest(p, plan["request_ms"]) for n,p in plan["profiles"].items()}
    require(profiles[candidate] != profiles[opponent], "双方配置相同")
    return dict(schema=1, kind="holdout-declaration", candidate=candidate, opponent=opponent, families=families,
                minimum_score=minimum_score, minimum_white_score=minimum_white_score, interval_lower_exclusive=0.5,
                bootstrap_seed=BOOT_SEED, bootstrap_samples=BOOT_SAMPLES, profile_sha256=profiles,
                **{k: plan[k] for k in ("rules", "threads", "budget_ms", "request_ms", "arena_sha256", "config_sha256")})


def declare(config, candidate, opponent, families, out, minimum_score=0.55, minimum_white_score=0.50):
    plan = current_plan(config, candidate, opponent)
    terms = selection(plan, candidate, opponent, families, minimum_score, minimum_white_score)
    with out.open("xb") as f:
        f.write(declaration_bytes(terms))
    return terms


def validate_contract(contract, plan):
    try:
        _validate_contract(contract, plan)
    except (TypeError, KeyError, IndexError, AttributeError) as exc:
        raise ValueError(f"冻结合同或对局清单格式错误: {exc}") from exc


def _validate_contract(contract, plan):
    from .pool import family_key

    candidate, opponent, seeds = scheduled_seeds(plan)
    terms = selection(plan, candidate, opponent, len({s["family"] for s in seeds}),
                      contract["minimum_score"], contract["minimum_white_score"])
    require(contract["kind"] == "holdout-contract" and all(contract[k] == v for k,v in terms.items() if k != "kind")
            and contract["declaration_sha256"] == hashlib.sha256(declaration_bytes(terms)).hexdigest(),
            "赛前声明、家族数、裁判或双方引擎指纹与冻结合同不符")
    require(hex_digest(contract["openings_sha256"]) and contract["openings_sha256"] == plan["openings_sha256"]
            and hex_digest(contract["pool_manifest_sha256"]),
            "开局池或配置指纹与合同不符")
    require(contract["schedule_sha256"] == digest(seeds)
            and contract["pairs"] == len(seeds) and all(row["family"] == family_key(row["moves"]) for row in seeds),
            "赛程、局面或家族标识与合同不符")


def freeze(openings, config, candidate, opponent, out, minimum_score=None, minimum_white_score=None, declaration=None):
    from .pool import read_pool
    from .runner import save, sha

    receipt, seeds = read_pool(openings.parent, expected_kind="holdout")
    opening_hash = sha(openings)
    require(receipt["openings_sha256"] == opening_hash, "指定文件不是留出池清单所绑定的开局")
    raw = (declaration or Path(receipt["freeze"])).read_bytes()
    require(hashlib.sha256(raw).hexdigest() == receipt["freeze_sha256"], "留出池绑定的预声明指纹不符")
    selected = json.loads(raw)
    plan = current_plan(config, candidate, opponent)
    plan.update(openings_sha256=opening_hash, schedule=[dict(**s, black=a, white=b) for s in seeds
                for a,b in ((candidate, opponent), (opponent, candidate))])
    _, _, rows = scheduled_seeds(plan)
    terms = selection(plan, candidate, opponent, len({r["family"] for r in rows}),
                      selected["minimum_score"] if minimum_score is None else minimum_score,
                      selected["minimum_white_score"] if minimum_white_score is None else minimum_white_score)
    require(raw == declaration_bytes(terms), "当前候选、裁判、家族数或门槛与生成留出池前的预声明不符")
    contract = {**terms, "kind": "holdout-contract", "pairs": len(rows), "schedule_sha256": digest(rows),
                "openings_sha256": opening_hash, "pool_manifest_sha256": sha(openings.parent / "pool-manifest.json"),
                "declaration_sha256": receipt["freeze_sha256"]}
    validate_contract(contract, plan)
    save(out, contract)
    return contract


def bootstrap(scores):
    if len(scores) < 2:
        return None
    rng = random.Random(BOOT_SEED)
    n = len(scores)
    estimates = sorted(sum(rng.choices(scores, k=n)) / n for _ in range(BOOT_SAMPLES))
    def quantile(q):
        at = q * (len(estimates) - 1)
        i = math.floor(at)
        return estimates[i] + (at-i) * (estimates[i+1] - estimates[i])
    return [quantile(0.025), quantile(0.975)]


def tally(seeds, schedule, results, candidate):
    require(len(schedule) == len(results) == 2 * len(seeds), "未完成全部换色配对")
    colors = {c: dict(wins=0, draws=0, losses=0) for c in COLORS}
    board = dict(black=0, white=0, draw=0)
    families = {}
    tied_pairs = 0
    for seed, a, b, x, y in zip(seeds, schedule[::2], schedule[1::2], results[::2], results[1::2]):
        family = families.setdefault(seed["family"], dict(pairs=0, black=0., white=0.))
        family["pairs"] += 1
        pair_points = 0.
        for row, winner in ((a, x), (b, y)):
            side = "black" if row["black"] == candidate else "white"
            require(winner in board, "非法终局结果")
            board[winner] += 1
            kind = "wins" if winner == side else ("draws" if winner == "draw" else "losses")
            colors[side][kind] += 1
            points = {"wins": 1., "draws": 0.5, "losses": 0.}[kind]
            family[side] += points
            pair_points += points
        tied_pairs += pair_points == 1.
    for f in families.values():
        for c in COLORS:
            f[c] /= f["pairs"]
        f["score"] = (f["black"] + f["white"]) / 2
    scores = [families[n]["score"] for n in sorted(families)]
    for c in COLORS:
        colors[c]["family_score"] = sum(f[c] for f in families.values()) / len(families)
    return dict(pairs=len(seeds), tied_pairs=tied_pairs, all_pairs_tied=tied_pairs == len(seeds),
                family_count=len(families), board_results=board, candidate_by_color=colors,
                family_score=sum(scores) / len(scores), families=families, ci95_family_bootstrap=bootstrap(scores),
                bootstrap_seed=BOOT_SEED, bootstrap_samples=BOOT_SAMPLES)


def grade(run):
    fresh = audit(run)
    require(fresh["all_played"] and not fresh["missing"] and fresh["completed_pairs"] * 2 == fresh["scheduled"],
            "比赛不完整或含超时/非法/故障，不发布得分")
    plan = json.loads((run / "manifest.json").read_bytes())
    candidate, opponent, seeds = scheduled_seeds(plan)
    contract_file = run / "gate-contract.json"
    pool_file = run / "pool-manifest.json"
    contract = None
    if "gate_contract_sha256" in plan or contract_file.exists() or pool_file.exists():
        data = contract_file.read_bytes()
        require(plan.get("gate_contract_sha256") == hashlib.sha256(data).hexdigest(), "冻结合同指纹不符")
        contract = json.loads(data)
        validate_contract(contract, plan)
        pool = pool_file.read_bytes()
        require(contract["pool_manifest_sha256"] == hashlib.sha256(pool).hexdigest()
                and json.loads(pool)["freeze_sha256"] == contract["declaration_sha256"],
                "留出池清单、选型声明或归档指纹不符")
    results = [json.loads((run / f"game-{i:04}" / "receipt.json").read_bytes())["result"]
               for i in range(1, fresh["scheduled"] + 1)]
    report = dict(complete_clean=True, candidate=candidate, opponent=opponent, budget_ms=plan["budget_ms"],
                  max_wall_ms=fresh["max_wall_ms"], status="diagnostic_only",
                  **tally(seeds, plan["schedule"], results, candidate))
    if contract is not None:
        report["checks"] = dict(overall=report["family_score"] >= contract["minimum_score"],
                                white=report["candidate_by_color"]["white"]["family_score"] >= contract["minimum_white_score"],
                                interval=report["ci95_family_bootstrap"][0] > contract["interval_lower_exclusive"])
        report["status"] = "passes_statistical_gate" if all(report["checks"].values()) else "below_statistical_gate"
    return report


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    parser = argparse.ArgumentParser(description=__doc__)
    try:
        if args[:1] in (["freeze"], ["declare"]):
            from .runner import CONFIG
            draft = args[0] == "declare"
            if draft:
                parser.add_argument("--families", type=int, required=True)
            else:
                parser.add_argument("--openings", type=Path, required=True)
                parser.add_argument("--declaration", type=Path)
            parser.add_argument("--config", type=Path, default=CONFIG)
            parser.add_argument("--candidate", default="challenge")
            parser.add_argument("--opponent", default="gomokuai-top")
            parser.add_argument("--out", type=Path, required=True)
            parser.add_argument("--minimum-score", type=float, default=0.55 if draft else None)
            parser.add_argument("--minimum-white-score", type=float, default=0.50 if draft else None)
            result = (declare if draft else freeze)(**vars(parser.parse_args(args[1:])))
        else:
            parser.add_argument("run", type=Path)
            result = grade(parser.parse_args(args).run)
        print(json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False))
        return 0
    except (ValueError, OSError, KeyError, IndexError, TypeError) as exc:
        print(f"gate: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
