"""冻结局面的估值开关诊断；无参数只预检，--run 才调用引擎。"""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
from pathlib import Path
import hashlib
import itertools
import json
import re
import subprocess
import sys

from arena.pool import canonical, family_key
from arena.probe import before_move
from arena.runner import CONFIG, ROOT, engine_profiles, engine_request_ms, save, sha, source_hashes

SOURCE = ROOT / "runs/probe-20261201-004348-selfplay"
ON, OFF = "value-on-n1", "value-off-n1"
FULL = "value-full-reference"
BUDGET = 60000
SEED1 = "08a28d193052e763a2c9cf36d3d7bde86edfa1d8e9da4682e34566545e62bafd"
CASES = "c3cf36e938b7a1ed5b18b315b99a9d1d26158deda5aba2741ca1b179e7e00dce"


def read(path):
    return json.loads(path.read_bytes())


def freeze(config=CONFIG,compare_backends=False):
    manifest = SOURCE / "manifest.json"
    if sha(manifest) != "8c18f902017c7098130d8fdc42a18e02079038f5498a9ef0be913b964176d10c":
        raise ValueError("来源赛程指纹不符")
    profiles = engine_profiles(config, (ON, OFF, FULL) if compare_backends else (ON, OFF))
    spec = profiles[ON]
    args = spec["args"].copy()
    index = args.index("--value-scale") + 1
    if args[index] != "3000" or args[args.index("--value-share")+1] != "30" or args[args.index("--nn")+1] != "off":
        raise ValueError("开启臂配置不符")
    args[index] = "0"
    if profiles[OFF] != dict(spec, args=args, command=[spec["command"][0], *args]) or SEED1 not in spec["hashes"].values():
        raise ValueError("两臂须同程序、同权重且仅有 scale 不同")
    if compare_backends:
        args=spec["args"].copy()
        ix=args.index("--value-backend")+1
        if args[ix]!="incremental": raise ValueError("开启臂不是增量后端")
        args[ix]="full"
        if profiles[FULL]!=dict(spec,args=args,command=[spec["command"][0],*args]):
            raise ValueError("整盘对照除推理后端外均须一致")
    groups = defaultdict(list)
    for i, row in enumerate(read(manifest)["schedule"], 1):
        groups[row["family"]].append(i)
    rank = lambda f: hashlib.sha256(("v60-frozen-01:"+f).encode()).digest()
    cases, seen = [], set()
    for k, fam in enumerate(sorted(groups, key=rank)[:32]):
        for j, ply in enumerate((9+k%2, 20-k%2)):
            for game in groups[fam][::1 if j == 0 else -1]:
                if len(read(SOURCE / f"game-{game:04}/receipt.json")["history"]) >= ply:
                    break
            else:
                raise ValueError(f"缺少指定手数：{fam}/{ply}")
            row, origin = before_move(SOURCE, game, ply)
            key = canonical(row["moves"])
            if key in seen or family_key(row["moves"]) != fam:
                raise ValueError("重复局面或家族不符")
            seen.add(key)
            # 分块对调先跑的臂，使先后顺序不与颜色或阶段绑定。
            order = [ON, OFF] if (k//2+j)%2 == 0 else [OFF, ON]
            if compare_backends:
                order=list(tuple(itertools.permutations((ON,OFF,FULL)))[(k+3*j)%6])
            cases.append(dict(**origin, family=fam, order=order))
    ids = " ".join(f"{s['game']}:{s['ply']}" for s in cases)
    if hashlib.sha256(ids.encode()).hexdigest() != CASES:
        raise ValueError("固定名单变更")
    return dict(kind="diagnostic_only", budget_ms=BUDGET, request_ms=engine_request_ms(BUDGET),
                cases_sha256=CASES, profiles=profiles, config_sha256=sha(config),
                product_source_sha256=source_hashes(), cases=cases)


def metrics(folder, name, backend=None):
    result = read(folder / f"{name}.json")
    if result["status"] != "move" or not 0 <= result["wall_ms"] <= BUDGET:
        raise ValueError(f"{folder.name}/{name}: 未正常落子或超时")
    lines = [s for d, _, s in map(json.loads, (folder / f"{name}.wire.jsonl").read_bytes().splitlines()) if d == "out"]
    neural, = [s for s in lines if s.startswith("MESSAGE neural ")]
    if backend and not all(t in neural.split() for t in
                           ("value_loaded=1","mode=off","value_share=30","value_backend="+backend)):
        raise ValueError("冻结的估值后端或参数与实际运行不符")
    local, = [s for s in lines if s.startswith("MESSAGE local ")]
    _, _, depth, nodes, _, reason = local.split()
    fields = {k:int(v) for k,v in re.findall(r"\bvalue_(scale|calls|hits|skips|fail|us)=(\d+)\b", neural)}
    if set(fields) != {"scale","calls","hits","skips","fail","us"} or fields["fail"] or fields["scale"] != (0 if name == OFF else 3000):
        raise ValueError("神经计数或开关异常")
    if name == OFF and any(fields.values()):
        raise ValueError("关闭臂意外调用网络")
    return dict(move=result["move"], wall_ms=result["wall_ms"], depth=int(depth), nodes=int(nodes), reason=reason, **fields)


def snapshot(rows,on=ON,off=OFF):
    comparable = [r for r in rows if all(r[n]["reason"] == "normal" and r[n]["depth"] > 0 for n in (on,off))]
    delta = [r[on]["depth"]-r[off]["depth"] for r in comparable]
    c,h,s = (sum(r[on][k] for r in rows) for k in ("calls","hits","skips"))
    return dict(pairs=len(rows), depth_pairs=len(delta), depth_delta_mean=sum(delta)/len(delta) if delta else None,
                depth_delta_counts=dict(Counter(delta)), different_moves=sum(r[on]["move"]!=r[off]["move"] for r in rows),
                calls=c, hits=h, skips=s, fresh_share=c/(c+h+s) if c+h+s else None,
                effective_share=(c+h)/(c+h+s) if c+h+s else None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true")
    parser.add_argument("--config",type=Path,default=CONFIG)
    parser.add_argument("--compare-backends",action="store_true")
    args=parser.parse_args()
    plan = freeze(args.config,args.compare_backends)
    if not args.run:
        print(f"预检通过：{len(plan['cases'])} 个局面，双方请求 {plan['request_ms']} ms，未启动引擎")
        return
    tag = datetime.now().strftime("v60-%Y%m%d-%H%M%S")
    out = ROOT / ".local/neural-lab" / tag
    out.mkdir(exist_ok=False)
    save(out/"plan.json", plan)
    print(out, flush=True)
    rows = []
    with (out/"pairs.jsonl").open("x", encoding="utf-8") as log:
        for i, case in enumerate(plan["cases"], 1):
            run = f"{tag}-p{i:02}"
            subprocess.run([sys.executable,"-B","-m","arena.probe","--from-run",str(SOURCE),"--game",str(case["game"]),
                            "--ply",str(case["ply"]),"--engines",*case["order"],"--budget-ms",str(BUDGET),
                            "--config",str(args.config.resolve()),"--run-id",run],
                           cwd=ROOT, check=True)
            folder = ROOT/"runs"/run
            receipt = read(folder/"probe-manifest.json")
            if (receipt["profiles"] != plan["profiles"] or receipt["config_sha256"] != plan["config_sha256"]
                    or receipt["product_source_sha256"] != plan["product_source_sha256"]
                    or receipt["origin"]["receipt_sha256"] != case["receipt_sha256"]):
                raise ValueError(f"{run}: 来源或引擎指纹漂移")
            row = {**case, "source_run": case["run"], "run": run, "index": i}
            for name in case["order"]:
                params=plan["profiles"][name]["args"]
                row[name] = metrics(folder,name,params[params.index("--value-backend")+1] if "--value-backend" in params else None)
            rows.append(row)
            print(json.dumps(row,ensure_ascii=False), file=log, flush=True)
            if i in (24,64):
                report = snapshot(rows)
                if args.compare_backends:
                    report["incremental_minus_full"]=snapshot(rows,ON,FULL)
                    report["full_minus_off"]=snapshot(rows,FULL,OFF)
                save(out/f"snapshot-{i}.json",report)
                print(report,flush=True)
                avg = report["depth_delta_mean"]
                if not report["calls"] or avg is None or avg <= -2:
                    raise ValueError("停止：网络未实际推理、无可比主搜深度或平均损失至少两层")


if __name__ == "__main__":
    main()
