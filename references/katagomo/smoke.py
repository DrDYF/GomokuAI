"""只做一次固定 GTP 局面验收，不参与对局调度。"""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

from fetch import BASE, LOCK


RULES = {"basicrule": "FREESTYLE", "vcnrule": "NOVC", "firstpasswin": False, "maxmoves": 0}
PROFILE = ("numSearchThreads=8,nnMaxBatchSize=32,maxVisits=512,maxTime=5,ponderingEnabled=false,"
           "homeDataDir=cache,logSearchInfo=true,logAllGTPCommunication=true,logToStderr=false")


def main():
    cwd = BASE / "runtime" / LOCK["runtime_dirname"]
    work = BASE / "smoke"
    work.mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="gtp-", dir=work))
    log_dir = out / "engine-logs"
    local_log_dir = Path(os.path.relpath(log_dir, cwd)).as_posix()
    cmd = [str(cwd / "engine/gom15x_trt.exe"), "gtp", "-model", "weights/zhizi_renju28b_s1600.bin.gz",
           "-config", "engine.cfg", "-override-config", f"{PROFILE},logDir={local_log_dir}"]
    requests = ["protocol_version", "name", "version", "boardsize 15", "clear_board",
                "kata-set-rules " + json.dumps(RULES, separators=(",", ":")), "kata-get-rules",
                "play B H8", "play W J8", "play B H9", "genmove W", "quit"]
    stdin = "".join(f"{n} {line}\n" for n, line in enumerate(requests, 1))
    (out / "requests.gtp").write_text(stdin, encoding="utf-8")
    before = time.perf_counter()
    # 首次构建 TensorRT 的时间只影响就绪等待，不能当作这手棋的思考时间。
    with (out / "stdout.txt").open("wb") as stdout, (out / "stderr.txt").open("wb") as stderr:
        proc = subprocess.run(cmd, input=stdin.encode(), stdout=stdout, stderr=stderr, cwd=cwd, timeout=3600)
    raw = (out / "stdout.txt").read_text(encoding="utf-8", errors="replace")
    replies = {}
    for block in raw.strip().split("\n\n"):
        match = re.fullmatch(r"=(\d+)(?:[ \t]+(.*))?", block.strip(), re.DOTALL)
        if not match or int(match[1]) in replies:
            raise ValueError(f"invalid GTP response, see {out}")
        replies[int(match[1])] = (match[2] or "").strip()
    if (proc.returncode or set(replies) != set(range(1, len(requests) + 1))
            or replies[1] != "2" or json.loads(replies[7]) != RULES
            or not re.fullmatch(r"[A-HJ-P](?:[1-9]|1[0-5])", replies[11], re.IGNORECASE)
            or replies[11].upper() in {"H8", "J8", "H9"}):
        raise ValueError(f"engine, rules or move rejected, see {out}")
    wall = round(time.perf_counter() - before, 3)
    log_file, = log_dir.glob("*.log")
    log = log_file.read_text(encoding="utf-8", errors="replace")
    visits = re.search(r"(?m)^Root visits:\s*(\d+)\s*$", log)
    elapsed = re.search(r"(?m)^Time taken:\s*([0-9.]+)\s*$", log)
    gpu = re.search(r"TensorRT backend thread 0: Found GPU (.+?) memory ", log)
    if not (visits and elapsed and gpu):
        raise ValueError(f"missing GPU search evidence in {log_file}")
    evidence = {"argv": cmd, "cwd": str(cwd), "rules": json.loads(replies[7]), "position": requests[7:10],
                "white_move": replies[11], "version": replies[3], "target_visits": 512, "max_time_s": 5,
                "actual_root_visits": int(visits[1]), "search_seconds": float(elapsed[1]), "gpu": gpu[1],
                "engine_log": log_file.relative_to(out).as_posix(), "process_seconds_including_startup": wall}
    (out / "outcome.json").write_text(json.dumps(evidence, indent=2) + "\n", encoding="utf-8")
    print(out / "outcome.json")


if __name__ == "__main__":
    main()
