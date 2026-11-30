"""不用引擎，从原始应答、逐手时间和独立五格窗口重新判定整场比赛。"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys
from .opponents import gomokuai_settings


def need(condition, message):
    if not condition: raise ValueError(message)


def outcome(cells,x,y,stone):
    for dx,dy in ((1,0),(0,1),(1,1),(1,-1)):
        for offset in range(5):
            if all(cells.get((x+(k-offset)*dx,y+(k-offset)*dy))==stone for k in range(5)):
                return ("black","white")[stone]
    return "draw" if len(cells)==225 else None


def parsed(raw,proto):
    if proto=="gomocup":
        m=re.fullmatch(r"(-?\d+)\s*,\s*(-?\d+)",raw.strip())
        need(m,"invalid raw coordinate")
        return list(map(int,m.groups()))
    d=json.loads(raw)
    need(d["type"]=="move" and d["idx"]==d["x"]*15+d["y"],"invalid JSON move")
    return [d["y"],d["x"]]


def inspect(folder,row,plan):
    r=json.loads((folder/"receipt.json").read_bytes())
    need("turns.jsonl" in r["files"],"missing turn log")
    for name,digest in r["files"].items():
        need(name in {"turns.jsonl","black.stderr","white.stderr","black.wire.jsonl","white.wire.jsonl"},
             "invalid artifact name")
        with (folder/name).open("rb") as f: need(hashlib.file_digest(f,"sha256").hexdigest()==digest,"digest: "+name)
    moves=r["history"]
    opening=row["moves"]
    need(moves[:len(opening)]==opening,"opening mismatch")
    events=[json.loads(l) for l in (folder/"turns.jsonl").read_bytes().splitlines()]
    cells={}
    result=None
    def add(p):
        need(isinstance(p,list) and len(p)==2 and all(type(v) is int and 0<=v<15 for v in p),
             "coordinate out of range")
        key=tuple(p)
        need(not result and key not in cells,"terminal continuation or duplicate")
        color=len(cells)%2
        cells[key]=color
        return outcome(cells,*p,color)
    for p in opening:
        result=add(p)
        need(not result,"terminal opening")
    wires={}
    for side in ("black","white"):
        name=f"{side}.wire.jsonl"
        if name in r["files"]:
            commands={}
            last=None
            for direction,t,s in map(json.loads,(folder/name).read_bytes().splitlines()):
                if direction=="in": last=(t,s)
                elif direction=="out" and s is not None: commands[(t,s.strip())]=last
            wires[side]=commands
    limit=plan["budget_ms"]*1_000_000
    fault=None
    max_wall=0
    for i,e in enumerate(events):
        side=("black","white")[len(cells)%2]
        need(not result and e["side"]==side and e["ply"]==len(cells)+1,"wrong player or ply")
        wall=e["wall_ns"]
        need(type(wall) is int and wall>=0,"invalid clock")
        max_wall=max(max_wall,wall)
        if "move" in e:
            need((e["arrival_ns"],e["raw"].strip()) in wires.get(side,set()),"move missing from protocol trace")
            proto=plan["profiles"][row[side]]["protocol"]
            need(parsed(e["raw"],proto)==e["move"],"raw answer differs")
            sent,cmd=wires[side][(e["arrival_ns"],e["raw"].strip())]
            need(e["start_ns"]<=sent<=e["arrival_ns"],"response not from this turn")
            if proto=="gomocup":
                state=cmd.splitlines()
                need(state[0]==f"INFO timeout_turn {plan['request_ms']}","wrong requested time")
                expected=[f"{x},{y},{1 if color==len(cells)%2 else 2}" for (x,y),color in cells.items()]
                need(state[1:]==(["BOARD",*expected,"DONE"] if expected else ["BEGIN"]),"protocol board mismatch")
            else:
                req=json.loads(cmd)
                settings=gomokuai_settings(plan["profiles"][row[side]].get("preset","legacy-no-book"),plan["request_ms"])
                need(all(req.get(k)==v for k,v in settings.items()),"JSON opponent preset mismatch")
                grid=[[cells.get((x,y),-1)+1 for x in range(15)] for y in range(15)]
                need(req["type"]=="compute" and req["board"]==grid and req["rules"]=="free" and
                     req["player"]==len(cells)%2+1 and json.loads(e["raw"])["id"]==req["id"]==len(cells)+1 and
                     req["time_limit"]==plan["request_ms"]/1000,"JSON position/time mismatch")
            if e.get("fault")!="timeout": need(e["arrival_ns"]-e["start_ns"]==wall,"wall clock differs")
        if "fault" in e:
            fault=e["fault"]
            need(i==len(events)-1 and r["offender"]==side and r["status"]==fault,"fault mismatch")
            if fault=="illegal":
                x,y=e["move"]
                need(not (0<=x<15 and 0<=y<15) or (x,y) in cells,"legal move marked illegal")
            elif fault=="timeout":
                need(wall>=limit,"premature timeout")
            else:
                need(fault=="error","unknown fault")
            break
        need(wall<=limit and e["move"]==moves[len(cells)],"move or deadline mismatch")
        result=add(e["move"])
    need(len(cells)==len(moves),"receipt contains unplayed moves")
    status=r["status"]
    if status=="played":
        need(result and result==r["result"] and r["offender"] is None and not fault,"false result")
    elif status in ("timeout","illegal"):
        need(fault==status and r["result"]==("white" if r["offender"]=="black" else "black"),"false forfeit")
    else:
        need(status=="error" and result is None and r["result"] is None and (fault=="error" or not events),"false error")
    return r,max_wall


def audit(folder):
    folder=Path(folder)
    plan=json.loads((folder/"manifest.json").read_bytes())
    need(plan.get("schema")==1 and plan.get("rules")=="freestyle15" and plan["threads"]==1
         and 0<plan["request_ms"]<=plan["budget_ms"],"invalid match configuration")
    schedule=plan["schedule"]
    need(schedule and not len(schedule)%2,"unpaired schedule")
    by_status, wins, pairs, colors=Counter(),Counter(),{},Counter()
    missing=[]
    max_wall=0
    used=set()
    for i,row in enumerate(schedule):
        if i%2==0:
            other=schedule[i+1]
            need(row["id"] not in used and row["black"]!=row["white"] and
                 row["black"]==other["white"] and row["white"]==other["black"] and
                 all(row[k]==other[k] for k in ("id","moves","family")),"pair differs")
            used.add(row["id"])
        game=folder/f"game-{i+1:04}"
        if not (game/"receipt.json").is_file():
            missing.append(i+1)
            continue
        rec,wall=inspect(game,row,plan)
        max_wall=max(max_wall,wall)
        status=rec["status"]
        by_status[status]+=1
        if status=="played":
            result=rec["result"]
            colors[result]+=1
            winner="draw" if result=="draw" else row[result]
            pairs.setdefault(row["id"],[]).append(winner)
    for pair in pairs.values():
        if len(pair)==2: wins.update(pair)
    return dict(scheduled=len(schedule),missing=missing,status=dict(by_status),
                all_played=by_status["played"]==len(schedule),completed_pairs=sum(len(p)==2 for p in pairs.values()),
                paired_wins=dict(wins),played_colors=dict(colors),max_wall_ms=round(max_wall/1e6,3))


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("run",type=Path)
    try:
        report=audit(p.parse_args().run)
        print(json.dumps(report,indent=2))
        sys.exit(0 if report["all_played"] else 1)
    except (ValueError,OSError,KeyError,TypeError,IndexError) as exc:
        sys.exit(f"audit failed: {exc}")
