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
RAPFI_EXE = "pbrain-rapfi-windows-sse.exe"
RAPFI_DEPS = ["config.toml", "mix9svqfreestyle_bsmix.bin.lz4", "model210901.bin"]
RAPFI_INFO = ["rule 0", "thread_num 1", "time_left 2147483647", "timeout_match 0",
              "strength 100", "max_depth 99", "pondering 0"]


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


def rapfi_version(plan, candidate):
    root = Path(__file__).resolve().parents[1]
    lock_data = (root / "references/rapfi/lock.json").read_bytes()
    lock = json.loads(lock_data)
    r, n = plan["profiles"]["rapfi"], plan["profiles"][candidate]
    require(lock["tag"] == "250615" and r["exe"] == RAPFI_EXE and r["protocol"] == "gomocup"
            and r["args"] == [] and r.get("files") == RAPFI_DEPS and r.get("info") == RAPFI_INFO,
            "Rapfi 不符合固定自由规则最高强度配置")
    actual = {PureWindowsPath(k).name:v for k,v in r["hashes"].items()}
    require(all(actual.get(k) == lock["runtime"][k] for k in [RAPFI_EXE, *RAPFI_DEPS]),
            "Rapfi 程序、配置或网络与版本锁不符")
    args = n["args"]
    require(n["protocol"]=="gomocup" and n["exe"]=="gomoku_neural.exe" and
            n.get("info")==["rule 0","thread_num 1"],"神经候选的程序或协议不符")
    if candidate=="value-inc-frozen":
        require(len(args)==12 and args[:5]==["--profile","challenge","--nn","off","--value-model"] and
                args[6:]==["--value-scale","3000","--value-share","30","--value-backend","incremental"],
                "估值候选不符合冻结配置")
        model=args[5]
    else:
        require(candidate=="neural-on" and len(args)==6 and
                args[:5]==["--profile","challenge","--nn","on","--model"],"未知或未冻结的策略候选")
        model=args[-1]
    match = re.fullmatch(r"models/([a-f0-9]{64})\.bin",model)
    files = {PureWindowsPath(k).relative_to(n["cwd"]).as_posix():v for k,v in n["hashes"].items()}
    require(match and n.get("files") == [model] and files.get(model) == match[1], "神经模型路径和指纹不一致")
    return dict(rapfi_lock_sha256=hashlib.sha256(lock_data).hexdigest(), model_sha256=match[1])


def selection(plan, candidate, opponent, families, minimum_score, minimum_white_score):
    from .runner import engine_request_ms
    require(plan["rules"] == "freestyle15" and plan["threads"] == 1 and plan["budget_ms"] == 60000
            and plan["request_ms"] == engine_request_ms(60000), "正式赛必须固定 60 秒、请求余量和单线程")
    require(opponent in ("gomokuai-top","rapfi") and opponent != candidate and
            set(plan["profiles"]) == {candidate, opponent}, "正式赛对手或候选不符")
    require(type(families) is int and 16 <= families <= 500, "家族数无效")
    judges = plan["arena_sha256"]
    require({"gate.py", "runner.py", "audit.py", "pool.py", "protocol.py", "rules.py", "opponents.py"} <= judges.keys()
            and all(map(hex_digest, judges.values())) and hex_digest(plan["config_sha256"]), "裁判或配置指纹缺失")
    profiles = {n: profile_digest(p, plan["request_ms"]) for n,p in plan["profiles"].items()}
    require(profiles[candidate] != profiles[opponent], "双方配置相同")
    if opponent == "rapfi":
        require(minimum_score is None and minimum_white_score is None, "Rapfi 不接受原联赛的门槛覆盖")
        return dict(schema=2, kind="holdout-declaration", candidate=candidate, opponent=opponent, families=families,
                    family_interval="four-thresholds-kl-bonferroni-v1", confidence=.95, equivalence_band=[.45,.55],
                    superiority_lower_exclusive=.50, stopping="all-declared-families-no-interim-decisions",
                    profile_sha256=profiles, **rapfi_version(plan,candidate),
                    **{k: plan[k] for k in ("rules", "threads", "budget_ms", "request_ms", "arena_sha256", "config_sha256")})
    minimum_score=.55 if minimum_score is None else minimum_score
    minimum_white_score=.50 if minimum_white_score is None else minimum_white_score
    require(plan["profiles"][opponent].get("protocol") == "tcp-json"
            and plan["profiles"][opponent].get("preset") == "gomocup-scaled-v451", "正式赛对手或候选不符")
    require(.55 <= minimum_score <= 1 and .50 <= minimum_white_score <= 1, "统计门槛无效")
    return dict(schema=1, kind="holdout-declaration", candidate=candidate, opponent=opponent, families=families,
                minimum_score=minimum_score, minimum_white_score=minimum_white_score, interval_lower_exclusive=0.5,
                bootstrap_seed=BOOT_SEED, bootstrap_samples=BOOT_SAMPLES, profile_sha256=profiles,
                **{k: plan[k] for k in ("rules", "threads", "budget_ms", "request_ms", "arena_sha256", "config_sha256")})


def declare(config, candidate, opponent, families, out, minimum_score=None, minimum_white_score=None):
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
                      contract.get("minimum_score"), contract.get("minimum_white_score"))
    if opponent == "rapfi":
        require(len(seeds) == terms["families"], "Rapfi 每个家族必须恰好一个换色对")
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
                      selected.get("minimum_score") if minimum_score is None else minimum_score,
                      selected.get("minimum_white_score") if minimum_white_score is None else minimum_white_score)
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


def rapfi_interval(scores):
    # 每族得分等于跨过四个 1/4 阈值的次数除以四，家族内两局不能当成独立试验。
    require(scores and all(v in (0,.25,.5,.75,1) for v in scores), "非法家族配对得分")
    n = len(scores)
    limit = math.log(8/.05)/n
    def lower(q):
        if q == 0: return 0.
        if q == 1: return math.exp(-limit)
        lo, hi = 0., q
        for _ in range(60):
            p=(lo+hi)/2
            kl=q*math.log(q/p)+(1-q)*(math.log1p(-q)-math.log1p(-p))
            if kl > limit: lo=p
            else: hi=p
        return lo
    counts = [sum(s >= k/4 for s in scores) for k in range(1,5)]
    # 对八个单侧 Chernoff 界同时控制错误，故即使全是和分区间也不会退化成一个点。
    lo = sum(lower(c/n) for c in counts)/4
    hi = sum(1-lower((n-c)/n) for c in counts)/4
    status = ("rapfi_superior" if lo>.50 else
              "rapfi_equivalent" if lo>=.45 and hi<=.55 else
              "rapfi_below_band" if hi<.45 else "rapfi_inconclusive")
    return dict(status=status, ci95_family_kl=[lo,hi],
                paired_score_counts={str(s):scores.count(s) for s in (0,.25,.5,.75,1)})


def value_notice(text):
    tokens=[p.split("=",1) for p in text.split()[2:] if "=" in p]
    fields=dict(tokens)
    require(len(fields)==len(tokens) and all(fields.get(k)==v for k,v in dict(mode="off",value_loaded="1",
            value_scale="3000",value_share="30",value_backend="incremental",value_fail="0").items()),
            "实战估值模型或开关与冻结配置不符")
    require(all(re.fullmatch(r"[0-9]+",fields.get(k,"")) for k in ("value_calls","value_hits","value_skips","value_us")),
            "逐手估值计数缺失或非法")
    return int(fields["value_calls"])


def rapfi_wiring(run,plan):
    evidence=0
    value_calls=0
    for i,row in enumerate(plan["schedule"],1):
        d=run/f"game-{i:04}"
        events=list(map(json.loads,(d/"turns.jsonl").read_bytes().splitlines()))
        files=json.loads((d/"receipt.json").read_bytes())["files"]
        for side in COLORS:
            wire=f"{side}.wire.jsonl"
            require(wire in files, "缺少已审计的启动配置原始协议")
            records=list(map(json.loads,(d/wire).read_bytes().splitlines()))
            info=plan["profiles"][row[side]]["info"]
            sent=[s for direction,_,s in records if direction=="in"]
            require(sent[:1+len(info)] == ["START 15", *("INFO "+s for s in info)],"引擎实际启动参数与配置不符")
            require(all(s=="END" or s.startswith(f"INFO timeout_turn {plan['request_ms']}\n")
                        for s in sent[1+len(info):]),"赛中出现计划外的命令")
            if row[side]=="rapfi": continue
            notices=[(t,s) for direction,t,s in records if direction=="out" and s and s.startswith("MESSAGE neural ")]
            turns=[e for e in events if e["side"]==side]
            require(len(notices)==len(turns),"缺失或重复的逐手神经模型证据")
            for (at,s),e in zip(notices,turns):
                require(e["start_ns"]<=at<=e["arrival_ns"],"模型证据不属于当手")
                if row[side]=="value-inc-frozen":
                    value_calls+=value_notice(s)
                else:
                    require(re.search(r"\bmode=on\b",s) and re.search(r"\bloaded=1\b",s),
                            "实战没有按计划加载神经模型")
                evidence+=1
    if "value-inc-frozen" in plan["profiles"]:
        require(value_calls>0,"整场没有估值前向调用")
    return evidence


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
        if opponent=="rapfi":
            report["neural_turns_checked"]=rapfi_wiring(run,plan)
            report.update(rapfi_interval([v["score"] for v in report["families"].values()]))
            for key in ("ci95_family_bootstrap", "bootstrap_samples", "bootstrap_seed"):
                report.pop(key)
            return report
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
            parser.add_argument("--minimum-score", type=float)
            parser.add_argument("--minimum-white-score", type=float)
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
