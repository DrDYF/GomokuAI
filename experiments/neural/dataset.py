"""从开发赛和明确指定的开发开局获取 KataGomo 原始策略；完成回执最后写入。"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import time

from arena.audit import audit
from arena.endgame import fixture
from arena.pool import canonical, family_key, read_pool
from arena.protocol import ProtocolError, Wire
from arena.rules import Position, SIZE, openings
from arena.runner import ROOT, save, sha
from arena.teacher import GTP, RULES, vertex
from .shadow import prediction


def read(path):
    return json.loads(path.read_bytes())


class Forbidden:
    def __init__(self):
        self.families=set()
        self.boards=set()
        self.sources={}

    def add(self,moves):
        if len(moves)>=3:
            self.families.add(family_key(moves))
            self.boards.add(canonical(moves))

    def check(self,moves):
        if family_key(moves) in self.families or canonical(moves) in self.boards:
            raise ValueError("输入与正式留出、显式排除集或功能局重合；不要重新取名使用")


def exclusions(root,extra):
    ban=Forbidden()
    for f in [root/"arena/openings/smoke.json",root/"arena/openings/challenger-probes.json",*extra]:
        for row in openings(f): ban.add(row["moves"])
        ban.sources[str(f.resolve())]=sha(f)
    for row in fixture(): ban.add(row["moves"])
    for d in sorted((root/"runs").glob("*")):
        if not d.is_dir(): continue
        manifest=d/"manifest.json"
        pool=d/"pool-manifest.json"
        gated=manifest.exists() and "gate_contract_sha256" in read(manifest)
        if gated or (d/"gate-contract.json").exists() or (pool.exists() and read(pool)["kind"]=="holdout"):
            if manifest.exists():
                for row in read(manifest)["schedule"]: ban.add(row["moves"])
                ban.sources[str(manifest.resolve())]=sha(manifest)
                # 冻结赛的实际分支不能改换前三手顺序后再次导入。
                for rec in sorted(d.glob("game-*/receipt.json")):
                    history=read(rec)["history"]
                    for n in range(3,len(history)+1): ban.add(history[:n])
            else:
                _,rows=read_pool(d,"holdout")
                for row in rows: ban.add(row["moves"])
                ban.sources[str(pool.resolve())]=sha(pool)
    return ban


def development_openings(path):
    path=path.resolve()
    if not path.is_file() or (path.parent/"gate-contract.json").exists():
        raise ValueError("不接受冻结赛目录或缺失的开发开局")
    if (path.parent/"pool-manifest.json").is_file():
        if path.name!="openings.json": raise ValueError("归档池只接受原始 openings.json")
        _,seeds=read_pool(path.parent,("screen","training"))
    else:
        seeds=openings(path)
    return seeds


def select(runs,dev_files,plies,exclude,root=ROOT):
    if not runs and not dev_files: raise ValueError("至少一个开发赛或显式开发开局")
    if (not plies and runs) or any(type(n) is not int or not 4<=n<=225 for n in plies):
        raise ValueError("实战手数必须介于 4 与 225 之间")
    ban=exclusions(root,exclude)
    selected=[]
    seen=set()
    rejected=Counter()
    sources=[]

    def add(history,origin):
        position=Position(history)
        if len(history)<3 or position.result: raise ValueError("只允许未终局且至少三手的局面")
        family=family_key(history)
        ban.check(history)
        shape=canonical(history)
        if shape in seen:
            rejected["duplicate_board"]+=1
            return
        seen.add(shape)
        selected.append(dict(history=history,family=family,side=("black","white")[len(history)%2],origin=origin))

    for p in dev_files:
        rows=development_openings(p)
        sources.append(dict(kind="explicit-development",path=str(p.resolve()),sha256=sha(p)))
        for s in rows: add(s["moves"],dict(source=len(sources)-1,id=s["id"]))
    for d in runs:
        plan=read(d/"manifest.json")
        if ("gate_contract_sha256" in plan or (d/"gate-contract.json").exists() or
                (d/"pool-manifest.json").exists() or plan["openings_source"]=="builtin:endgame"):
            raise ValueError("拒绝正式赛或残局功能赛作为训练数据")
        source=Path(plan["openings_source"])
        rows=development_openings(source)
        if sha(source)!=plan["openings_sha256"]: raise ValueError("比赛的原始开局文件指纹不符")
        if not (source.parent/"pool-manifest.json").exists() and source.resolve()!=(root/"arena/openings/development.json").resolve():
            raise ValueError("实战数据只接受可验证的筛选池或仓内 development.json")
        if not audit(d)["all_played"]: raise ValueError("比赛不完整或含故障，拒绝标注")
        orig={s["id"]:s for s in rows}
        if set(orig)!={s["id"] for s in plan["schedule"]}: raise ValueError("赛程与源开局不一致")
        sources.append(dict(kind="audited-development-run",path=str(d.resolve()),sha256=sha(d/"manifest.json"),
                            openings_sha256=plan["openings_sha256"]))
        for i,s in enumerate(plan["schedule"],1):
            if s["moves"]!=orig[s["id"]]["moves"]: raise ValueError("赛程开局与原文件不符")
            rec=d/f"game-{i:04}"/"receipt.json"
            hist=read(rec)["history"]
            rec_hash=sha(rec)
            for n in sorted(set(plies)):
                if n<=len(s["moves"]) or n>len(hist):
                    rejected["not_played"]+=1
                    continue
                add(hist[:n-1],dict(source=len(sources)-1,game=i,ply=n,receipt_sha256=rec_hash))
    if not selected: raise ValueError("没有合格的开发样本")
    return selected,dict(sources=sources,skipped=dict(rejected),exclude_sha256=ban.sources,
                         exclusions_scope="本机 runs 中的冻结池/冻结赛、已知功能局和显式 --exclude；"
                                          "未知外部留出集不能自动识别")


def query(gtp,row):
    def ask(cmd): return gtp.ask(cmd,time.monotonic_ns()+30_000_000_000)
    history=row["history"]
    ask("clear_board")
    for i,p in enumerate(history): ask(f"play {'BW'[i%2]} {vertex(p)}")
    # 逐手发送成功不足以检出双方颜色约定相反；对齐行动方后才读相对策略。
    side=("black","white")[len(history)%2]
    info=ask("showboard").splitlines()
    if side!=row["side"] or [s.split(":",1)[1].strip().lower() for s in info if s.startswith("Next player:")]!=[side]:
        raise ProtocolError("教师回读行动方与棋谱不符")
    value,policy=prediction(ask("kata-raw-nn 0"),history)
    total=math.fsum(policy.values())
    probs=[policy.get((x,y),0.)/total for y in range(SIZE) for x in range(SIZE)]
    return dict(**row,policy=probs,teacher_white_value=value)


def write_rows(out,selected,provider):
    with (out/"samples.jsonl").open("x",encoding="utf-8",newline="\n") as f:
        for row in selected:
            f.write(json.dumps(provider(row),separators=(",",":"),ensure_ascii=False,allow_nan=False)+"\n")


def build(runs,dev_files,plies,exclude,out):
    out=out.resolve()
    if out.exists(): raise FileExistsError(out)
    selected,info=select(runs,dev_files,plies,exclude)
    lock=ROOT/"references/katagomo/lock.json"
    spec=read(lock)
    cwd=ROOT/".local/references/katagomo/runtime"/spec["runtime_dirname"]
    hashes={k:sha(cwd/k) for k in spec["primary_files"]}
    if hashes!=spec["primary_files"]: raise ValueError("教师权重、程序或配置指纹不符")
    out.mkdir(parents=True,exist_ok=False)
    args=[str(cwd/"engine/gom15x_trt.exe"),"gtp","-model",str(cwd/"weights/zhizi_renju28b_s1600.bin.gz"),
          "-config",str(cwd/"engine.cfg"),"-override-config",
          f"numSearchThreads=1,nnMaxBatchSize=32,ponderingEnabled=false,homeDataDir=cache,logDir={(out/'gtp_logs').as_posix()}"]
    w=Wire(dict(command=args,cwd=cwd,protocol="gtp"),out,"katagomo")
    try:
        g=GTP(w)
        end=time.monotonic_ns()+600_000_000_000
        if g.ask("protocol_version",end)!="2": raise ProtocolError("需要 GTP 2")
        g.ask("boardsize 15",end)
        g.ask("kata-set-rules "+json.dumps(RULES,separators=(",",":")),end)
        if json.loads(g.ask("kata-get-rules",end))!=RULES: raise ProtocolError("教师自由规则回读失败")
        write_rows(out,selected,lambda row:query(g,row))
    finally:
        w.close()
    sides=Counter(r["side"] for r in selected)
    meta=dict(schema=1,kind="katagomo-policy-dataset",count=len(selected),sides=dict(sides),
              families=len({r["family"] for r in selected}),samples_sha256=sha(out/"samples.jsonl"),
              wire_sha256=sha(out/"katagomo.wire.jsonl"),rules=RULES,teacher_files=hashes,
              teacher_lock_sha256=sha(lock),teacher_revision=spec["tag_commit"],args=args,
              dataset_tool_sha256=sha(Path(__file__)),symmetry=0,plies=sorted(set(plies)),**info)
    save(out/"dataset.json",meta)
    return meta


def export_exclusion(data,out):
    meta=read(data/"dataset.json")
    path=data/"samples.jsonl"
    if (meta.get("kind")!="katagomo-policy-dataset" or meta.get("schema")!=1
            or meta.get("samples_sha256")!=sha(path)):
        raise ValueError("数据集未完成或标签指纹不符")
    banned=[]
    with path.open(encoding="utf-8") as f:
        for i,line in enumerate(f,1):
            row=json.loads(line)
            moves=row["history"]
            if row["family"]!=family_key(moves) or Position(moves).result:
                raise ValueError("样本家族或局面与声明不符")
            banned.append(dict(id=f"training-{i}",family=row["family"],moves=moves))
    if not banned or len(banned)!=meta["count"]: raise ValueError("样本数量不符")
    save(out,banned)
    return len(banned)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--run",type=Path,action="append",default=[])
    p.add_argument("--dev-openings",type=Path,action="append",default=[],help="仅显式开发用途，不得导入留出局面")
    p.add_argument("--exclude",type=Path,action="append",default=[],help="额外禁止的开局 JSON，可重复")
    p.add_argument("--export-exclusion",type=Path,help="从完成的数据集导出 arena.pool --exclude 用的 JSON，不启动 GPU")
    p.add_argument("--plies",type=int,nargs="+",default=[6,7,14,15])
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    try:
        if a.export_exclusion:
            if a.run or a.dev_openings or a.exclude: p.error("导出模式不接收采样来源")
            n=export_exclusion(a.export_exclusion,a.out)
            print(f"导出 {n} 个已见局面：{a.out}")
        else:
            m=build(a.run,a.dev_openings,a.plies,a.exclude,a.out)
            print(f"生成 {m['count']} 个样本，{m['families']} 个家族：{a.out}")
    except (ValueError,OSError,KeyError,TypeError,ProtocolError) as e: p.exit(1,f"dataset: {e}\n")
