"""固定上游源码、编译 15 路自由规则 CPU 参考引擎；不安装依赖。"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
from urllib.request import Request, urlopen

HERE = Path(__file__).resolve().parent
CACHE = HERE.parents[1] / ".local" / "references" / "gomokuai"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--offline", action="store_true", help="已有源码归档时完全离线复建")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    lock = json.loads((HERE/"lock.json").read_text(encoding="utf-8"))
    CACHE.mkdir(parents=True, exist_ok=True)
    archive = CACHE / f"source-{lock['commit'][:7]}.tar.gz"
    if not archive.exists():
        if args.offline:
            parser.error(f"offline and archive absent: {archive}")
        req = Request(lock["source"], headers={"User-Agent": "GomokuAI-reference-fetch"})
        with urlopen(req, timeout=90) as response:
            data = response.read(lock["source_bytes"]+1)
        if len(data) != lock["source_bytes"] or sha(data) != lock["source_sha256"]:
            parser.error("downloaded archive does not match lock")
        with archive.open("xb") as f:
            f.write(data)
    if sha(archive.read_bytes()) != lock["source_sha256"]:
        parser.error(f"cached archive checksum mismatch: {archive}")
    root = f"GomokuAI-{lock['commit']}"
    src = CACHE / "src"
    # 只还原未经修改的计算核心及来源通知；GUI、安装器和用户设置均不进入构建。
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar:
            parts = PurePosixPath(member.name).parts
            if not member.isfile() or len(parts) < 2 or parts[0] != root:
                continue
            if parts[1] != "cpp" and parts[1:] not in (
                    ("LICENSE",), ("THIRD_PARTY_NOTICES.md",), ("engine.py",), ("README.md",)):
                continue
            target = src.joinpath(*parts[1:]).resolve()
            if not target.is_relative_to(src.resolve()) or ".." in parts:
                raise ValueError("invalid archive member")
            body = tar.extractfile(member).read()
            if not target.exists() or target.read_bytes() != body:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(body)
    build = CACHE / "build"
    subprocess.run(["cmake", "-S", str(src/"cpp"), "-B", str(build), "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_EXE_LINKER_FLAGS=-static"], check=True)
    subprocess.run(["cmake", "--build", str(build), "--target", lock["target"],
                    "--parallel", str(args.jobs)], check=True)
    exe = build / (lock["target"] + ".exe")
    subprocess.run([str(exe), "--verify-tables"], check=True)
    cmake_cache = (build/"CMakeCache.txt").read_text(encoding="utf-8")
    compiler = next((row.split("=",1)[1] for row in cmake_cache.splitlines()
                     if row.startswith("CMAKE_CXX_COMPILER:")), shutil.which("c++"))
    receipt = {
        "commit": lock["commit"], "source_sha256":lock["source_sha256"],
        "executable":str(exe.relative_to(CACHE)), "executable_sha256":sha(exe.read_bytes()),
        "cmake":subprocess.check_output(["cmake","--version"],text=True).splitlines()[0],
        "compiler":subprocess.check_output([compiler,"--version"],text=True).splitlines()[0],
        "engine_version":subprocess.check_output([str(exe),"--version"],text=True).strip()
    }
    (CACHE/"build-receipt.json").write_text(json.dumps(receipt,indent=2)+"\n",encoding="utf-8")
    print(json.dumps(receipt,indent=2))


if __name__ == "__main__":
    main()
