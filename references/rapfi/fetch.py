"""准备离线可复核的 Rapfi 250615 参考程序；不安装依赖。"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
CACHE = ROOT / ".local/references/rapfi"


def check(path, expected):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != expected:
        raise ValueError(f"SHA-256 mismatch: {path} (got {digest}, expected {expected})")


def materialize(path, expected, writer):
    if path.exists():
        check(path, expected)
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    # 校验前不占用正式文件名；中断后不会留下看似可用的模型。
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        stage = Path(temp.name)
    try:
        with stage.open("wb") as output:
            writer(output)
        check(stage, expected)
        stage.replace(path)
    finally:
        stage.unlink(missing_ok=True)


def download(url, output):
    req = urllib.request.Request(url, headers={"User-Agent": "GomokuAI-reference-fetch"})
    with urllib.request.urlopen(req, timeout=90) as source:
        shutil.copyfileobj(source, output)


def prepare(offline):
    lock = json.loads((HERE / "lock.json").read_text(encoding="utf-8"))
    downloads = CACHE / "downloads"
    for name, (url, expected) in lock["downloads"].items():
        path = downloads / name
        if offline and not path.is_file():
            raise FileNotFoundError(f"offline archive missing: {path}")
        materialize(path, expected, lambda output: download(url, output))
    with tarfile.open(downloads / "rapfi-source.tar.gz", "r:gz") as archive:
        for name, expected in lock["source_docs"].items():
            member = "rapfi-" + lock["revision"] + "/" + name
            def source_doc(output):
                with archive.extractfile(member) as source:
                    shutil.copyfileobj(source, output)
            materialize(CACHE / "docs" / name, expected, source_doc)
    runtime = CACHE / "runtime"
    for name, expected in lock["runtime"].items():
        # 按白名单取单个成员；无需将整套其他规则权重和执行文件写入运行目录。
        materialize(runtime / name, expected, lambda output: subprocess.run(
            ["tar", "-xOf", str(downloads / "Rapfi-engine.7z"), name], stdout=output, check=True))
    return runtime


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline", action="store_true", help="只读本机已有的下载缓存，不访问网络")
    try:
        print(prepare(parser.parse_args().offline))
    except (OSError, ValueError, subprocess.SubprocessError, tarfile.TarError) as exc:
        parser.exit(1, f"{exc}\n")
