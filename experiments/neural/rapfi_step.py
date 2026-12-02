"""准备经典压力赛与估值网复测材料；默认不启动长赛。"""
import argparse
from datetime import datetime
import json
import subprocess
import sys
from pathlib import Path

from arena.pool import read_pool
from arena.probe import before_move
from arena.runner import CONFIG, ROOT, engine_profiles, save, sha
from .value_probe64 import SEED1, SOURCE, read

BUILD = ROOT/".local/build-value-inc1"
MODEL = ROOT/".local/neural-lab/night-20261201-074500-value-s1/value.bin"
OLD = ROOT/".local/neural-lab/v60-20261201-125310"
POOL = ROOT/"runs/probe-20261201-004348-pool"


def prepare(out):
    pool, rows = read_pool(POOL,"screen")
    if pool["openings_sha256"] != "fbb94f7b00d6db985487412b213bcde2dd7eaa5de9f143e32676a96e083b7365":
        raise ValueError("开发池指纹改变")
    cfg=read(CONFIG)
    players=engine_profiles(CONFIG,["challenge","rapfi"])
    expected=read(ROOT/"references/rapfi/lock.json")["runtime"]
    for p,h in players["rapfi"]["hashes"].items():
        if expected.get(Path(p).name)!=h: raise ValueError("Rapfi 指纹改变")
    original=read(ROOT/"runs/student-20261130-160500-dev/manifest.json")["profiles"]["challenge"]
    if players["challenge"]!=original: raise ValueError("经典参赛配置改变")
    if sha(MODEL)!=SEED1 or not (BUILD/"gomoku_neural.exe").is_file(): raise ValueError("缺少冻结模型或新构建")
    name=f"models/{SEED1}.bin"
    dst=BUILD/name
    dst.parent.mkdir(exist_ok=True)
    if not dst.exists():
        with dst.open("xb") as f: f.write(MODEL.read_bytes())
    if sha(dst)!=SEED1: raise ValueError("登记模型损坏")
    for key,scale,backend in (("value-on-n1",3000,"incremental"),("value-off-n1",0,"incremental"),
                              ("value-full-reference",3000,"full"),("value-inc-frozen",3000,"incremental")):
        cfg[key]=dict(protocol="gomocup",cwd=BUILD.relative_to(ROOT).as_posix(),exe="gomoku_neural.exe",
                      threads=1,info=["rule 0","thread_num 1"],files=[name],
                      args=["--profile","challenge","--nn","off","--value-model",name,"--value-scale",str(scale),
                            "--value-share","30","--value-backend",backend])
    out.mkdir(exist_ok=False)
    save(out/"profiles.json",cfg)
    save(out/"openings.json",rows[:16])
    save(out/"plan.json",dict(kind="diagnostic_only",pool=pool["openings_sha256"],
         families=16,games=32,budget_ms=60000,selection="前16个，不按成绩筛选",
         openings_sha256=sha(out/"openings.json"),profiles_sha256=sha(out/"profiles.json"),
         profiles=engine_profiles(out/"profiles.json",["challenge","rapfi","value-inc-frozen","value-full-reference"])))
    print(out)


def audit(out,depths,nodes):
    frozen=read(OLD/"plan.json")
    if sha(MODEL)!=SEED1: raise ValueError("模型指纹不符")
    exe=BUILD/"value_root_audit.exe"
    out.mkdir(exist_ok=False)
    save(out/"plan.json",dict(source=sha(OLD/"plan.json"),exe=sha(exe),model=SEED1,depths=depths,
                              nodes_per_search=nodes,share=100,wall_guard_ms=60000))
    for i,branches in ((22,[(9,7),(11,7)]),(33,[(4,8),(6,6)])):
        case=frozen["cases"][i-1]
        seed,origin=before_move(SOURCE,case["game"],case["ply"])
        if origin["receipt_sha256"]!=case["receipt_sha256"]: raise ValueError("局面指纹改变")
        moves=" ".join(str(v) for pair in seed["moves"] for v in pair)
        for d in depths:
            for x,y in [(-1,-1),*branches]:
                results={}
                for mode in ("off","incremental","full"):
                    result=subprocess.run([str(exe),str(MODEL),mode,str(d),str(nodes),str(x),str(y)],
                                          input=moves,text=True,capture_output=True,timeout=75,check=True)
                    results[mode]=json.loads(result.stdout)
                save(out/f"p{i}-d{d}-{x}-{y}.json",results)
                if results["incremental"]!=results["full"]: raise ValueError("同预算整盘与增量搜索结果不同")
        print(f"p{i} 完成",flush=True)


def baseline(out):
    from arena.gate import grade
    plan=read(out/"plan.json")
    config=out/"profiles.json"
    pool=out/"openings.json"
    players=engine_profiles(config,["challenge","rapfi"])
    if (plan["openings_sha256"]!=sha(pool) or plan["profiles_sha256"]!=sha(config) or
        any(spec!=plan["profiles"][name] for name,spec in players.items()) or
        len(read(pool))!=16 or len({r["family"] for r in read(pool)})!=16):
        raise ValueError("与准备时的棋谱、双方配置或二进制不符")
    tag=datetime.now().strftime("classic-vs-rapfi-dev-%Y%m%d-%H%M%S")
    print(f"runs/{tag}",flush=True)
    subprocess.run([sys.executable,"-B","-m","arena.runner","--black-first","challenge","--opponent","rapfi",
                    "--budget-ms","60000","--config",str(config.resolve()),"--openings",str(pool.resolve()),
                    "--run-id",tag],cwd=ROOT,check=True)
    folder=ROOT/"runs"/tag
    manifest=read(folder/"manifest.json")
    if manifest["profiles"]!=players or manifest["openings_sha256"]!=plan["openings_sha256"]:
        raise ValueError("赛程启动时指纹漂移")
    report=grade(folder)
    if report["pairs"]!=16 or report["status"]!="diagnostic_only": raise ValueError("不是完整开发赛")
    save(folder/"baseline-grade.json",report)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("mode",choices=["prepare","audit","baseline"])
    p.add_argument("--out",type=Path,required=True)
    p.add_argument("--depths",nargs="+",type=int,default=[3,5,7])
    p.add_argument("--nodes",type=int,default=250000)
    a=p.parse_args()
    if a.mode=="prepare": prepare(a.out)
    elif a.mode=="baseline": baseline(a.out)
    else: audit(a.out,a.depths,a.nodes)
