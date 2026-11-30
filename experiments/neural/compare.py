"""汇总神经旁路与经典实着的分歧，若有同盘同程序的完整根列表则进一步分类。"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re

from arena.runner import sha
from arena.rules import Position


def windows():
    for x in range(15):
        for y in range(15):
            for dx,dy in ((1,0),(0,1),(1,1),(1,-1)):
                if 0<=x+4*dx<15 and 0<=y+4*dy<15:
                    yield frozenset((x+k*dx,y+k*dy) for k in range(5))


WINDOWS=tuple(windows())


def short_refutation(history,white_move):
    if len(history)%2!=1: raise ValueError("本检查只适用于实战白方待行")
    b=Position([*history,white_move])
    if b.result: return None
    stones=[{p for p,v in b.cells.items() if v==i} for i in (0,1)]
    black_now=set()
    forks=defaultdict(set)
    white_next=set()
    for w in WINDOWS:
        if w.isdisjoint(stones[1]):
            empty=w-stones[0]
            if len(empty)==1: black_now.update(empty)
            if len(empty)==2:
                a,c=sorted(empty)
                forks[a].add(c)
                forks[c].add(a)
        if w.isdisjoint(stones[0]) and len(w-stones[1])==1: white_next.update(w-stones[1])
    if black_now: return dict(black_win_now=min(black_now))
    # 黑落子不能创造白方即胜；它只能占掉现有白胜点。剩余白胜点优先于黑双杀。
    for p,replies in sorted(forks.items()):
        if len(replies)>=2 and not white_next-{p}:
            return dict(black_fork=p,distinct_wins=sorted(replies)[:2])
    return None


def read(path):
    return json.loads(path.read_bytes())


def root_lists(source, engine):
    result={}
    source_hash=sha(source/"manifest.json")
    plan=read(source/"manifest.json")
    side=plan["profiles"][engine]
    for m in sorted(source.parent.glob("*/probe-manifest.json")):
        p=read(m)
        origin=p.get("origin") or {}
        if (origin.get("manifest_sha256")!=source_hash or origin.get("engine")!=engine
                or p.get("budget_ms")!=plan["budget_ms"] or p.get("request_ms")!=plan["request_ms"]): continue
        for name,prof in p["profiles"].items():
            if (prof.get("hashes")!=side["hashes"] or
                prof.get("args")!=side["args"]+["--root-audit","1"]): continue
            wire=m.parent/f"{name}.wire.jsonl"
            if not wire.is_file(): continue
            messages=[s for direction,_,s in map(json.loads,wire.read_bytes().splitlines())
                      if direction=="out" and s and s.startswith("MESSAGE challenger ") and " root=" in s]
            if len(messages)!=1: continue
            root=messages[0].split(" root=")[1].strip().strip(";")
            if not root: continue
            items={}
            for token in root.split(";"):
                found=re.fullmatch(r"(\d+),(\d+):(-?\d+):(upper|exact)",token)
                if not found: raise ValueError("未知的根列表格式")
                x,y,val,bound=found.groups()
                items[int(x),int(y)]=dict(score=int(val),bound=bound)
            key=(origin["game"],origin["ply"],origin["receipt_sha256"])
            result.setdefault(key,[]).append((p["opening"]["moves"],items,m.parent.name))
    return result


def summarize(source,exp):
    done,manifest=read(exp/"complete.json"),read(exp/"manifest.json")
    if (sha(exp/"labels.jsonl")!=done["labels_sha256"] or sha(exp/"katagomo.wire.jsonl")!=done["wire_sha256"]
            or sha(source/"manifest.json")!=manifest["source_manifest_sha256"]):
        raise ValueError("实验未完成或输入不匹配")
    rows=list(map(json.loads,(exp/"labels.jsonl").read_bytes().splitlines()))
    if len(rows)!=done["positions"] or len(rows)!=manifest["positions"]: raise ValueError("标注数量不符")
    roots=root_lists(source,manifest["engine"])
    common=defaultdict(Counter)
    annotated=[]
    refuted=[]
    for row in rows:
        if sha(source/f"game-{row['game']:04}"/"receipt.json")!=row["receipt_sha256"]:
            raise ValueError("棋谱指纹已变")
        top=tuple(row["nn_top"])
        for move in sorted({top,tuple(row["played"])}):
            proof=short_refutation(row["history"],move)
            if proof:
                refuted.append(dict(game=row["game"],ply=row["ply"],move=move,is_neural=top==move,
                                    is_played=tuple(row["played"])==move,proof=proof))
        if row["ply"] in manifest["plies"]:
            group=common[{"white":"white_won","black":"white_lost","draw":"draw"}[row["result"]]]
            group["positions"]+=1
            group["agreed"]+=top==tuple(row["played"])
            group["different"]+=top!=tuple(row["played"])
        for history,items,probe in roots.get((row["game"],row["ply"],row["receipt_sha256"]),[]):
            if history!=row["history"]: raise ValueError("神经盘面与根部审计盘面不符")
            annotated.append(dict(game=row["game"],ply=row["ply"],probe=probe,played=row["played"],
                                  neural_top=top,in_cold_root=top in items,classic=items.get(top)))
    return dict(positions=len(rows),fixed_plies=manifest["plies"],common_sample=dict(common),
                cold_roots=annotated,short_refutations=refuted)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    p.add_argument("experiment",type=Path)
    a=p.parse_args()
    print(json.dumps(summarize(a.source,a.experiment),ensure_ascii=False,indent=2))
