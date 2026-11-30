"""从仓根运行 python -m arena.runner；同盘双向换色，默认每手 60 秒。"""
import argparse
import contextlib
import datetime
import hashlib
import json
import platform
import re
import subprocess
import sys
import time
from pathlib import Path

from .protocol import ProtocolError, new_player
from .rules import Position, openings

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT/"arena/profiles.json"


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def source_hashes():
    files=[ROOT/"CMakeLists.txt",*sorted((ROOT/"src").rglob("*.h")),
           *sorted((ROOT/"src").rglob("*.cpp")),*sorted((ROOT/"arena/local").glob("*.cpp")),
           *sorted((ROOT/"engines/challenger").rglob("*.h")),*sorted((ROOT/"engines/challenger").rglob("*.cpp")),
           *sorted((ROOT/"engines/neural").glob("*.h")),*sorted((ROOT/"engines/neural").glob("*.cpp"))]
    return {f.relative_to(ROOT).as_posix():sha(f) for f in files}

def engine_request_ms(budget):
    # 后端可能在第一张棋盘才初始化估值。三方同样扣除余量，不延长裁判时限。
    return budget-min(750,budget//10)


def save(path,data):
    with path.open("x",encoding="utf-8") as f:
        json.dump(data,f,ensure_ascii=False,indent=2,allow_nan=False)
        f.write("\n")


def engine_profiles(config, names):
    catalog=json.loads(config.read_text(encoding="utf-8"))
    selected={}
    for name in names:
        p=catalog[name].copy()
        cwd=(ROOT/p["cwd"]).resolve()
        exe=cwd/p["exe"]
        if p.get("threads")!=1 or p.get("protocol") not in ("gomocup","tcp-json"):
            raise ValueError("CPU league requires a single-thread match profile: "+name)
        files=[exe,*[cwd/f for f in p.get("files",[])]]
        for f in files:
            if not f.is_file(): raise ValueError(f"{name}: required file not found: {f}")
        p.update(command=[str(exe),*p["args"]],cwd=str(cwd),hashes={str(f):sha(f) for f in files})
        selected[name]=p
    return selected


def game(folder, row, profiles, budget, request):
    folder.mkdir()
    pos=Position(row["moves"])
    players={}
    status, result, offender, detail="error",None,None,None
    with (folder/"turns.jsonl").open("x",encoding="utf-8") as transcript, contextlib.ExitStack() as stack:
        try:
            for label in ("black","white"):
                offender=label
                agent,close=new_player(profiles[row[label]],folder,label,request)
                stack.callback(close)
                players[label]=agent
            while not pos.result:
                offender=("black","white")[len(pos.moves)%2]
                start=time.monotonic_ns()
                event=dict(ply=len(pos.moves)+1,side=offender,start_ns=start)
                try:
                    mv,at,raw=players[offender].move(pos.moves,start+budget*1_000_000)
                    event.update(raw=raw,arrival_ns=at,wall_ns=at-start,move=mv)
                    if not 0<=at-start<=budget*1_000_000: raise TimeoutError("strict deadline")
                    try:
                        pos.play(mv)
                    except ValueError as e:
                        status,detail="illegal",str(e)
                        event["fault"]=status
                        break
                except TimeoutError as e:
                    status,detail="timeout",str(e)
                    event.update(fault=status,wall_ns=time.monotonic_ns()-start)
                    break
                except (OSError, ValueError, ProtocolError) as e:
                    detail=str(e)
                    event.update(fault="error",wall_ns=time.monotonic_ns()-start)
                    break
                finally:
                    transcript.write(json.dumps(event,ensure_ascii=False)+"\n")
                    transcript.flush()
            if pos.result:
                status,result,offender="played",pos.result,None
            elif status in ("timeout","illegal"):
                result="white" if offender=="black" else "black"
        except (OSError, TimeoutError, ValueError, ProtocolError) as e:
            detail=str(e)
    rec=dict(status=status,result=result,offender=offender,detail=detail,history=pos.moves,
             files={p.name:sha(p) for p in sorted(folder.iterdir()) if p.is_file()})
    save(folder/"receipt.json",rec)
    return rec


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--black-first",default="local")
    p.add_argument("--opponent",required=True)
    inputs=p.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--openings",type=Path)
    inputs.add_argument("--endgame",action="store_true",help="多手协议自检；不用于棋力判断")
    p.add_argument("--config",type=Path,default=CONFIG)
    p.add_argument("--gate-contract",type=Path,help="正式挑战必须在开赛前绑定冻结合同")
    p.add_argument("--budget-ms",type=int,default=60000)
    p.add_argument("--run-id",required=True)
    a=p.parse_args()
    if not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,70}",a.run_id): p.error("invalid run id")
    if not 1<=a.budget_ms<=2_000_000_000 or a.opponent==a.black_first: p.error("invalid budget/opponent")
    try:
        profiles=engine_profiles(a.config,(a.black_first,a.opponent))
        if a.endgame:
            from .endgame import fixture
            seeds=fixture()
            opening_hash=hashlib.sha256(json.dumps(seeds).encode()).hexdigest()
        else:
            seeds=openings(a.openings)
            opening_hash=sha(a.openings)
    except (OSError,ValueError,KeyError) as e: p.error(str(e))
    request=engine_request_ms(a.budget_ms)
    schedule=[dict(id=s["id"],family=s["family"],moves=s["moves"],black=x,white=y)
              for s in seeds for x,y in ((a.black_first,a.opponent),(a.opponent,a.black_first))]
    rev=subprocess.run(["git","rev-parse","HEAD"],cwd=ROOT,capture_output=True,text=True)
    plan=dict(schema=1,rules="freestyle15",budget_ms=a.budget_ms,
        request_ms=request,threads=1,temperature="one process per side per game",
        utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),platform=platform.platform(),
        git_head=rev.stdout.strip(),product_source_sha256=source_hashes(),
        profiles=profiles,openings_sha256=opening_hash,
        openings_source="builtin:endgame" if a.endgame else str(a.openings.resolve()),
        config_sha256=sha(a.config),arena_sha256={f.name:sha(f) for f in sorted((ROOT/"arena").glob("*.py"))},
        schedule=schedule)
    evidence={}
    try:
        if a.gate_contract:
            from .gate import validate_contract
            if a.endgame: raise ValueError("残局功能题不可进入正式挑战")
            data=a.gate_contract.read_bytes()
            contract=json.loads(data)
            validate_contract(contract,plan)
            pool=(a.openings.parent/"pool-manifest.json").read_bytes()
            if hashlib.sha256(pool).hexdigest()!=contract["pool_manifest_sha256"]:
                raise ValueError("本次留出池清单与冻结版本不符")
            plan["gate_contract_sha256"]=hashlib.sha256(data).hexdigest()
            evidence={"gate-contract.json":data,"pool-manifest.json":pool}
        folder=ROOT/"runs"/a.run_id
        folder.mkdir(parents=True,exist_ok=False)
        for name,data in evidence.items():
            with (folder/name).open("xb") as f: f.write(data)
        save(folder/"manifest.json",plan)
    except (OSError,ValueError,KeyError,TypeError,IndexError) as e: p.error(str(e))
    for i,row in enumerate(schedule,1):
        r=game(folder/f"game-{i:04}",row,profiles,a.budget_ms,request)
        print(i,row["id"],row["black"],row["white"],r["status"],r["result"],r["detail"] or "",flush=True)
    from .audit import audit
    report=audit(folder)
    save(folder/"summary.json",report)
    return 0 if report["all_played"] else 1


if __name__=="__main__": sys.exit(main())
