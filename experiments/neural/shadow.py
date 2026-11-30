"""在已重放的实战上测 KataGomo 原始策略与价值；不改变比赛着法。"""
import argparse
import json
import math
import time
from pathlib import Path

from arena.audit import audit
from arena.protocol import ProtocolError, Wire
from arena.rules import Position
from arena.runner import ROOT, save, sha
from arena.teacher import GTP, RULES, vertex


def prediction(raw, history):
    lines=raw.splitlines()
    fields={t[0]:t[1] for line in lines if len(t:=line.split())==2}
    if fields.get("symmetry")!="0": raise ValueError("缺少固定方向输出")
    win,loss,other=(float(fields[k]) for k in ("whiteWin","whiteLoss","noResult"))
    if not all(0<=p<=1 for p in (win,loss,other)) or abs(win+loss+other-1)>0.002:
        raise ValueError("价值头输出不完整")
    start=lines.index("policy")+1
    grid=[list(map(float,line.split())) for line in lines[start:start+15]]
    if len(grid)!=15 or any(len(row)!=15 for row in grid): raise ValueError("策略头不是 15 路")
    occupied=set(map(tuple,history))
    moves={}
    for y,row in enumerate(grid):
        for x,p in enumerate(row):
            if math.isnan(p): continue
            if not 0<=p<=1 or ((x,y) in occupied and p>0):
                raise ValueError("策略坐标、占用或概率不合法")
            if (x,y) not in occupied: moves[x,y]=p
    if not moves or sum(moves.values())<=0: raise ValueError("没有可比较的合法策略着")
    return win-loss,moves


def replay_position(gtp, history):
    def ask(cmd): return gtp.ask(cmd,time.monotonic_ns()+30_000_000_000)
    ask("clear_board")
    for i,p in enumerate(history): ask(f"play {'BW'[i%2]} {vertex(p)}")
    return prediction(ask("kata-raw-nn 0"),history)


def evaluate(gtp,case):
    history=case["history"]
    root,policy=replay_position(gtp,history)
    played=tuple(case["played"])
    top=max(policy,key=policy.get)
    def child(move):
        line=[*history,move]
        ended=Position(line).result
        if ended: return {"white":1.,"black":-1.,"draw":0.}[ended]
        return replay_position(gtp,line)[0]
    a=child(played)
    b=a if played==top else child(top)
    return dict(**case,nn_top=top,nn_prior=policy[top],played_prior=policy.get(played),
                played_rank=1+sum(p>policy[played] for p in policy.values()) if played in policy else None,
                root_white_value=root,played_white_value=a,top_white_value=b,delta_white_value=b-a)


def cases(folder, engine, plies, extra):
    plan=json.loads((folder/"manifest.json").read_bytes())
    if not audit(folder)["all_played"]: raise ValueError("只接受完整可重放的赛程")
    selected=[]
    for i,row in enumerate(plan["schedule"],1):
        if row["white"]!=engine: continue
        receipt=folder/f"game-{i:04}"/"receipt.json"
        rec=json.loads(receipt.read_bytes())
        for n in sorted(set(plies)|{p for g,p in extra if g==i}):
            if n%2 or n<=len(row["moves"]) or n>len(rec["history"]):
                raise ValueError(f"第 {i} 局第 {n} 手不是实战白着")
            selected.append(dict(game=i,ply=n,opening=row["id"],family=row["family"],
                                 result=rec["result"],history=rec["history"][:n-1],
                                 played=rec["history"][n-1],receipt_sha256=sha(receipt)))
    if not selected or not set(extra)<={(r["game"],r["ply"]) for r in selected}:
        raise ValueError("未找到指定的白方样本")
    return selected


def trial(folder,out,engine,plies,extra):
    rows=cases(folder,engine,plies,extra)
    lock=ROOT/"references/katagomo/lock.json"
    spec=json.loads(lock.read_bytes())
    cwd=ROOT/".local/references/katagomo/runtime"/spec["runtime_dirname"]
    hashes={k:sha(cwd/k) for k in spec["primary_files"]}
    if hashes!=spec["primary_files"]: raise ValueError("神经网络或运行时指纹不符")
    out=out.resolve()
    out.mkdir(exist_ok=False,parents=True)
    args=[str(cwd/"engine/gom15x_trt.exe"),"gtp","-model",str(cwd/"weights/zhizi_renju28b_s1600.bin.gz"),
          "-config",str(cwd/"engine.cfg"),"-override-config",
          f"numSearchThreads=1,nnMaxBatchSize=32,ponderingEnabled=false,homeDataDir=cache,logDir={(out/'gtp_logs').as_posix()}"]
    save(out/"manifest.json",dict(kind="offline-raw-policy-value",source_run=folder.name,
         source_manifest_sha256=sha(folder/"manifest.json"),script_sha256=sha(Path(__file__)),args=args,
         rules=RULES,files=hashes,engine=engine,plies=plies,extra=extra,positions=len(rows),symmetry=0))
    w=Wire(dict(command=args,cwd=cwd,protocol="gtp"),out,"katagomo")
    try:
        g=GTP(w)
        startup=time.monotonic_ns()+600_000_000_000
        if g.ask("protocol_version",startup)!="2": raise ProtocolError("需要 GTP 2")
        g.ask("boardsize 15",startup)
        g.ask("kata-set-rules "+json.dumps(RULES,separators=(",",":")),startup)
        if json.loads(g.ask("kata-get-rules",startup))!=RULES: raise ProtocolError("自由规则回读失败")
        with (out/"labels.jsonl").open("x",encoding="utf-8") as f:
            for row in rows:
                f.write(json.dumps(evaluate(g,row),ensure_ascii=False,allow_nan=False)+"\n")
                f.flush()
    finally:
        w.close()
    save(out/"complete.json",dict(positions=len(rows),labels_sha256=sha(out/"labels.jsonl"),
                                  wire_sha256=sha(out/"katagomo.wire.jsonl")))
    print(f"完成 {len(rows)} 个白方实战局面：{out}")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--from-run",type=Path,required=True)
    p.add_argument("--out",type=Path,required=True)
    p.add_argument("--engine",default="challenge")
    p.add_argument("--plies",type=int,nargs="+",default=[6,14,18])
    p.add_argument("--extra",nargs=2,type=int,action="append",default=[],metavar=("GAME","PLY"))
    a=p.parse_args()
    trial(a.from_run,a.out,a.engine,a.plies,list(map(tuple,a.extra)))
