"""导出同一白方决策的两个后继局面，交给独立引擎按照相同预算复核。"""
import argparse
import json
from pathlib import Path

from arena.probe import before_move
from arena.rules import Position
from arena.runner import save, sha
from .compare import read


def branches(run,experiment,game,ply):
    meta=read(experiment/"manifest.json")
    if (meta["source_manifest_sha256"]!=sha(run/"manifest.json") or
            sha(experiment/"labels.jsonl")!=read(experiment/"complete.json")["labels_sha256"]):
        raise ValueError("原始比赛或标注指纹不符")
    seed,origin=before_move(run,game,ply)
    labels=[r for r in map(json.loads,(experiment/"labels.jsonl").read_bytes().splitlines())
            if (r["game"],r["ply"])==(game,ply)]
    if len(labels)!=1: raise ValueError("没有唯一标签")
    row=labels[0]
    if (origin["side"]!="white" or origin["receipt_sha256"]!=row["receipt_sha256"]
            or row["played"]!=origin["played"] or seed["moves"]!=row["history"]):
        raise ValueError("标签与原始棋谱不符")
    if row["played"]==row["nn_top"]: raise ValueError("着法相同，不需要两次搜索")
    result=[]
    for key in ("played","nn_top"):
        moves=seed["moves"]+[row[key]]
        if Position(moves).result: raise ValueError("分支已终局，用棋规判胜即可")
        result.append(dict(id=key,family=seed["family"],moves=moves))
    return result


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("run",type=Path)
    p.add_argument("experiment",type=Path)
    p.add_argument("--game",type=int,required=True)
    p.add_argument("--ply",type=int,required=True)
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    save(a.out,branches(a.run,a.experiment,a.game,a.ply))
