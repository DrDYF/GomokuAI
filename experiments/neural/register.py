"""将训练产物登记为同一二进制的神经开/关实验，不复制参赛程序。"""
import argparse
import hashlib
import json
from pathlib import Path

from arena.runner import CONFIG, ROOT, save, sha
from .model import load_weights


def register(training,build,out):
    report=json.loads((training/"training.json").read_bytes())
    model=training/"policy.bin"
    digest=sha(model)
    if digest!=report["policy_sha256"]: raise ValueError("训练报告与模型指纹不符")
    load_weights(model)
    build=build.resolve()
    if not (build/"gomoku_neural.exe").is_file(): raise ValueError("先构建神经实验程序")
    config=json.loads(CONFIG.read_bytes())
    name=f"models/{digest}.bin"
    dst=build/name
    dst.parent.mkdir(exist_ok=True)
    if not dst.exists():
        data=model.read_bytes()
        if hashlib.sha256(data).hexdigest()!=digest: raise ValueError("训练权重在登记期间改变")
        with dst.open("xb") as f: f.write(data)
    if sha(dst)!=digest: raise ValueError("同名已登记模型损坏，不覆盖")
    for mode in ("on","off"):
        config["neural-"+mode]=dict(cwd=build.relative_to(ROOT).as_posix(),exe="gomoku_neural.exe",
            args=["--profile","challenge","--nn",mode,"--model",name],protocol="gomocup",threads=1,
            info=["rule 0","thread_num 1"],files=[name])
    save(out,config)
    return digest


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--training",type=Path,required=True)
    p.add_argument("--build",type=Path,default=ROOT/".local/build-neural")
    p.add_argument("--out",type=Path,required=True)
    a=p.parse_args()
    print(register(a.training,a.build,a.out))
