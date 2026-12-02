"""复盘冻结诊断中的分歧着；默认只预检，--run 启动 60 秒 Rapfi。"""
import argparse
from datetime import datetime
import json
import subprocess
import sys

from arena.runner import CONFIG, ROOT, engine_profiles, save, sha
from arena.rules import Position
from .value_probe64 import ON, OFF, CASES, metrics, read

BATCH = "v60-20261201-125310"
ORDER = (22, 14, 33, 55, 1, 3, 8, 57, 63)


def cases():
    base = ROOT/".local/neural-lab"/BATCH
    ledger = base/"pairs.jsonl"
    plan = read(base/"plan.json")
    rows = [json.loads(line) for line in ledger.read_bytes().splitlines()]
    if plan["cases_sha256"] != CASES or [r["index"] for r in rows] != list(range(1,65)):
        raise ValueError("来源批次不完整")
    found = {}
    for row in rows:
        i = row["index"]
        if row[ON]["move"] == row[OFF]["move"]:
            continue
        folder = ROOT/"runs"/f"{BATCH}-p{i:02}"
        receipt = read(folder/"probe-manifest.json")
        seed = receipt["opening"]
        if receipt["origin"]["receipt_sha256"] != plan["cases"][i-1]["receipt_sha256"]:
            raise ValueError(f"p{i}: 来源不符")
        for arm in (ON, OFF):
            if metrics(folder, arm) != row[arm]:
                raise ValueError(f"p{i}: 原始着法或遥测不符")
            Position([*seed["moves"],row[arm]["move"]])
        found[i] = dict(index=i, family=seed["family"], moves=seed["moves"],
                        on=row[ON]["move"], off=row[OFF]["move"], source=folder.name)
    if set(found) != set(ORDER):
        raise ValueError("分歧名单变化")
    return dict(ledger_sha256=sha(ledger), profiles=engine_profiles(CONFIG,["rapfi"]),
                cases=[found[i] for i in ORDER])


def review(out, tag, plan, item):
    i, hist = item["index"], item["moves"]
    def ask(label, moves):
        name = f"{tag}-p{i:02}-{label}"
        path = out/f"{name}.json"
        save(path,[dict(id=label, family=item["family"], moves=moves)])
        subprocess.run([sys.executable,"-B","-m","arena.probe","--openings",str(path),
                        "--id",label,"--engines","rapfi","--budget-ms","60000","--run-id",name],
                       cwd=ROOT,check=True)
        folder = ROOT/"runs"/name
        receipt, reply = read(folder/"probe-manifest.json"), read(folder/"rapfi.json")
        if receipt["profiles"] != plan["profiles"] or receipt["openings_sha256"] != sha(path):
            raise ValueError(f"{name}: 指纹变化")
        if reply["status"] != "move" or not 0 <= reply["wall_ms"] <= 60000:
            raise ValueError(f"{name}: 应答失败或超时")
        messages = (json.loads(line) for line in (folder/"rapfi.wire.jsonl").read_bytes().splitlines())
        scores = [s for direction, _, s in messages if direction == "out" and " | Eval " in s]
        return dict(move=reply["move"], run=name, wall_ms=reply["wall_ms"],
                    score_message=scores[-1] if scores else None)

    root = ask("root", hist)
    result = dict(index=i, source=item["source"], on=item["on"], off=item["off"], root=root,
                  agrees=next((a for a in ("on","off") if item[a]==root["move"]), "neither"))
    for arm in ("on","off"):
        moves = [*hist, item[arm]]
        replies = []
        for ply in range(1,5):
            if Position(moves).result:
                break
            reply = ask(f"{arm}-{ply}",moves)
            replies.append(reply)
            moves.append(reply["move"])
        result[arm+"_line"] = dict(replies=replies, terminal=Position(moves).result)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run",action="store_true")
    args = parser.parse_args()
    plan = cases()
    print(f"cases={len(plan['cases'])} max_searches={len(plan['cases'])*9}",flush=True)
    if not args.run:
        return
    tag = datetime.now().strftime("vref-%Y%m%d-%H%M%S")
    out = ROOT/".local/neural-lab"/tag
    out.mkdir(exist_ok=False)
    save(out/"plan.json",plan)
    print(out,flush=True)
    with (out/"review.jsonl").open("x",encoding="utf-8") as log:
        for item in plan["cases"]:
            result = review(out,tag,plan,item)
            print(json.dumps(result,ensure_ascii=False),file=log,flush=True)
            print(f"p{item['index']:02} complete: {result['agrees']}",flush=True)


if __name__ == "__main__":
    main()
