"""同盘同预算逐臂诊断，不能作为对局得分。"""
import argparse
import json
import re
import time
from pathlib import Path

from .audit import inspect
from .protocol import ProtocolError, new_player
from .rules import Position, openings, point
from .runner import ROOT, CONFIG, engine_profiles, engine_request_ms, save, sha, source_hashes


def before_move(folder, game, ply):
    manifest=folder/"manifest.json"
    plan=json.loads(manifest.read_bytes())
    if not 1<=game<=len(plan["schedule"]): raise ValueError("局号不在该次赛程")
    row=plan["schedule"][game-1]
    logs=folder/f"game-{game:04}"
    receipt,_=inspect(logs,row,plan)
    if receipt["status"]!="played" or not len(row["moves"])<ply<=len(receipt["history"]):
        raise ValueError("只接受已正常完成并能重放的实战着，不能分析预置或未发生的着法")
    seed=dict(id=f"{row['id']}-g{game}-p{ply}",family=row["family"],moves=receipt["history"][:ply-1])
    side=("black","white")[(ply-1)%2]
    origin=dict(run=folder.name,game=game,ply=ply,side=side,engine=row[side],
                played=receipt["history"][ply-1],result=receipt["result"],
                receipt_sha256=sha(logs/"receipt.json"),manifest_sha256=sha(manifest))
    return seed,origin


def main():
    p=argparse.ArgumentParser(description=__doc__)
    src=p.add_mutually_exclusive_group(required=True)
    src.add_argument("--openings",type=Path)
    src.add_argument("--from-run",type=Path,help="从已独立重放的比赛抽取一手之前的局面")
    p.add_argument("--id")
    p.add_argument("--game",type=int)
    p.add_argument("--ply",type=int)
    p.add_argument("--run-id",required=True)
    p.add_argument("--engines",nargs="+",default=["local","rapfi","gomokuai"])
    p.add_argument("--budget-ms",type=int,default=60000)
    p.add_argument("--config",type=Path,default=CONFIG)
    a=p.parse_args()
    if (not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,70}",a.run_id) or
        len(a.engines)!=len(set(a.engines)) or not 1<=a.budget_ms<=2_000_000_000): p.error("invalid arguments")
    origin=None
    try:
        if a.from_run is not None:
            if a.id or a.game is None or a.ply is None: p.error("--from-run requires --game and --ply, not --id")
            row,origin=before_move(a.from_run,a.game,a.ply)
            seed_hash=origin["manifest_sha256"]
        else:
            if not a.id or a.game is not None or a.ply is not None: p.error("--openings requires --id, not --game/--ply")
            cases=[r for r in openings(a.openings) if r["id"]==a.id]
            if len(cases)!=1: p.error("opening id not found")
            row=cases[0]
            seed_hash=sha(a.openings)
    except (OSError,ValueError,TypeError,IndexError,KeyError) as exc: p.error(str(exc))
    selected=engine_profiles(a.config,a.engines)
    out=ROOT/"runs"/a.run_id
    out.mkdir(parents=True,exist_ok=False)
    ms=engine_request_ms(a.budget_ms)
    save(out/"probe-manifest.json", dict(kind="same-position-diagnostic",opening=row,origin=origin,
         source_sha256=seed_hash,config_sha256=sha(a.config),budget_ms=a.budget_ms,request_ms=ms,profiles=selected,
         product_source_sha256=source_hashes(),**({"openings_sha256":seed_hash} if origin is None else {})))
    failed=False
    for name,spec in selected.items():
        board=Position(row["moves"])
        close=None
        try:
            player,close=new_player(spec,out,name,ms)
            start=time.monotonic_ns()
            xy,at,raw=player.move(board.moves,start+a.budget_ms*1_000_000)
            board.play(point(xy))
            result=dict(engine=name,status="move",move=xy,wall_ms=(at-start)/1e6,raw=raw)
        except (OSError,ValueError,ProtocolError) as exc:
            failed=True
            result=dict(engine=name,status="timeout" if isinstance(exc,TimeoutError) else "error",error=str(exc))
        finally:
            if close: close()
        save(out/f"{name}.json",result)
        print(result,flush=True)
    return int(failed)


if __name__=="__main__": raise SystemExit(main())
