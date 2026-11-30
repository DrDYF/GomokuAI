"""KataGomo 离线复盘：接收任意合法开局集，不参与 CPU 胜负计分。"""
import argparse
import json
import re
import sys
import time
from pathlib import Path

from .protocol import ProtocolError, Wire
from .rules import openings
from .runner import ROOT, save, sha

COLS="ABCDEFGHJKLMNOP"
RULES={"basicrule":"FREESTYLE","vcnrule":"NOVC","firstpasswin":False,"maxmoves":0}


def vertex(p):
    return COLS[p[0]]+str(15-p[1])


def point(s):
    m=re.fullmatch(r"([A-HJ-P])([1-9]|1[0-5])",s.upper())
    if not m: raise ProtocolError("not a freestyle board move: "+s)
    return [COLS.index(m[1]),15-int(m[2])]


class GTP:
    def __init__(self,wire):
        self.wire=wire
        self.i=0

    def ask(self,s,deadline):
        self.i+=1
        self.wire.send(f"{self.i} {s}")
        _,first=self.wire.recv(deadline)
        m=re.fullmatch(r"([=?])(\d+)(?:\s+(.*))?",first)
        if not m or int(m[2])!=self.i or m[1]!="=": raise ProtocolError("unexpected GTP reply: "+first)
        lines=[m[3]] if m[3] else []
        while True:
            _,line=self.wire.recv(deadline)
            if not line: return "\n".join(lines)
            lines.append(line)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--openings",type=Path,required=True)
    p.add_argument("--run-id",required=True)
    p.add_argument("--visits",type=int,default=512)
    p.add_argument("--seconds",type=int,default=5)
    a=p.parse_args()
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,70}",a.run_id) or min(a.visits,a.seconds)<1:
        p.error("invalid run id or budget")
    seeds=openings(a.openings)
    lock=ROOT/"references/katagomo/lock.json"
    cwd=ROOT/".local/references/katagomo/runtime"/json.loads(lock.read_bytes())["runtime_dirname"]
    files=[cwd/"engine/gom15x_trt.exe",cwd/"weights/zhizi_renju28b_s1600.bin.gz",cwd/"engine.cfg"]
    if not all(f.is_file() for f in files): p.error("fetch KataGomo first")
    folder=ROOT/"runs"/a.run_id
    folder.mkdir(parents=True,exist_ok=False)
    args=[str(files[0]),"gtp","-model",str(files[1]),"-config",str(files[2]),"-override-config",
          f"numSearchThreads=8,nnMaxBatchSize=32,maxVisits={a.visits},maxTime={a.seconds},"
          f"ponderingEnabled=false,homeDataDir=cache,logDir={(folder/'gtp_logs').as_posix()},"
          "logSearchInfo=true,logAllGTPCommunication=true,logToStderr=false"]
    save(folder/"teacher-manifest.json",dict(kind="offline-reference",source_sha256=sha(a.openings),
         args=args,cwd=str(cwd),sha256={f.name:sha(f) for f in files},lock_sha256=sha(lock),rules=RULES))
    w=Wire(dict(command=args,cwd=cwd,protocol="gtp"),folder,"katagomo")
    g=GTP(w)
    try:
        startup=time.monotonic_ns()+1_800_000_000_000
        if g.ask("protocol_version",startup)!="2": raise ProtocolError("requires GTP2")
        g.ask("boardsize 15",startup)
        g.ask("kata-set-rules "+json.dumps(RULES,separators=(",",":")),startup)
        if json.loads(g.ask("kata-get-rules",startup))!=RULES: raise ProtocolError("freestyle not confirmed")
        with (folder/"labels.jsonl").open("x",encoding="utf-8") as out:
            for row in seeds:
                g.ask("clear_board",time.monotonic_ns()+10_000_000_000)
                for i,xy in enumerate(row["moves"]):
                    g.ask(f"play {'BW'[i%2]} {vertex(xy)}",time.monotonic_ns()+10_000_000_000)
                side="BW"[len(row["moves"])%2]
                start=time.monotonic_ns()
                raw=g.ask("genmove "+side,start+(a.seconds+30)*1_000_000_000)
                xy=point(raw)
                if xy in row["moves"]: raise ProtocolError("teacher answered an occupied vertex")
                out.write(json.dumps(dict(id=row["id"],history=row["moves"],side=side,move=xy,gtp=raw,
                         requested_visits=a.visits,wall_ms=(time.monotonic_ns()-start)/1e6))+"\n")
                out.flush()
    finally: w.close()
    print(folder/"labels.jsonl")
    return 0


if __name__=="__main__": sys.exit(main())
