"""还原固定版本的 KataGomo 离线参考档案，不触碰产品资源或系统运行库。"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
BASE = HERE.parents[1] / ".local" / "references" / "katagomo"
LOCK = json.loads((HERE / "lock.json").read_text(encoding="utf-8"))


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def check_download(path, item):
    if path.stat().st_size != item["size"] or sha256(path) != item["sha256"]:
        raise ValueError(f"archive differs from lock: {path}")


def archive(item, offline):
    downloads = BASE / "downloads"
    downloads.mkdir(parents=True, exist_ok=True)
    final = downloads / item["name"]
    if final.is_file():
        check_download(final, item)
        return final
    partial = final.with_suffix(final.suffix + ".part")
    if not partial.is_file() or partial.stat().st_size != item["size"]:
        if offline:
            raise ValueError(f"missing complete local archive: {final}")
        subprocess.run(["curl.exe", "--fail", "--location", "--retry", "2", "--continue-at", "-",
                        "--output", str(partial), item["url"]], check=True)
    check_download(partial, item)
    partial.rename(final)
    return final


def check_runtime(root):
    hashes = {}
    files = [*(root / "engine").glob("*.dll"), *(root / name for name in LOCK["primary_files"])]
    total = 0
    for path in files:
        total += path.stat().st_size
        hashes[path.relative_to(root).as_posix()] = sha256(path)
    raw = "".join(f"{hashes[name]}  {name}\n" for name in sorted(hashes)).encode("ascii")
    if (len(files) != LOCK["runtime_files"] or total != LOCK["runtime_bytes"]
            or hashlib.sha256(raw).hexdigest() != LOCK["runtime_manifest_sha256"]
            or any(hashes.get(n) != v for n, v in LOCK["primary_files"].items())):
        raise ValueError(f"runtime differs from lock: {root}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline", action="store_true", help="只读取已下载且哈希一致的压缩包")
    args = parser.parse_args()
    source, binary = (archive(item, args.offline) for item in LOCK["downloads"])
    src_name = "KataGomo-" + LOCK["tag_commit"]
    if not (BASE / src_name).exists():
        stage = Path(tempfile.mkdtemp(prefix="source-", dir=BASE))
        subprocess.run(["tar.exe", "-xf", str(source), "-C", str(stage)], check=True)
        (stage / src_name).rename(BASE / src_name)
        stage.rmdir()
    parent = BASE / "runtime"
    parent.mkdir(exist_ok=True)
    folder = LOCK["runtime_dirname"]
    runtime = parent / folder
    if not runtime.exists():
        # 只有全部指纹吻合才交给对局程序；中断时残留独立目录，不覆盖已就绪的模型。
        stage = Path(tempfile.mkdtemp(prefix="extract-", dir=parent))
        members = [f"{folder}/{n}" for n in [*LOCK["primary_files"], "engine/*.dll"]]
        subprocess.run(["tar.exe", "-xf", str(binary), "-C", str(stage), *members], check=True)
        check_runtime(stage / folder)
        (stage / folder).rename(runtime)
        stage.rmdir()
    else:
        check_runtime(runtime)
    print(f"verified runtime: {runtime}")
    print(f"source archive checked: {source}; unpacked source: {BASE / src_name}")


if __name__ == "__main__":
    main()
