"""单一参考程序的原生协议冒烟；不承担裁判或赛程。"""
import argparse
import json
from pathlib import Path
import socket
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=Path(__file__).resolve().parents[2]/
                        ".local/references/gomokuai/build/gomoku_engine_15.exe")
    parser.add_argument("--quiet-ms", type=int, help="额外在同一安静盘试实际预算；计时不含启动握手")
    args = parser.parse_args()
    if args.quiet_ms is not None and not 100 <= args.quiet_ms <= 3600000:
        parser.error("--quiet-ms must be between 100 and 3600000")
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        port = reserve.getsockname()[1]
    proc = subprocess.Popen([str(args.exe.resolve()),"--host","127.0.0.1","--port",str(port)],
                            cwd=args.exe.resolve().parent, stdout=subprocess.DEVNULL)
    try:
        until = time.monotonic()+8
        while time.monotonic()<until and proc.poll() is None:
            try:
                sock = socket.create_connection(("127.0.0.1",port),timeout=.4)
                break
            except (ConnectionRefusedError,TimeoutError):
                time.sleep(.04)
        else:
            raise RuntimeError(f"engine unavailable; exit={proc.poll()}")
        sock.settimeout(3)
        with sock, sock.makefile("rwb") as wire:
            def exchange(payload):
                wire.write(json.dumps(payload).encode("ascii")+b"\n")
                wire.flush()
                return json.loads(wire.readline(65536))

            hello = exchange({"type":"hello"})
            if (hello.get("type"),hello.get("board_size"),hello.get("rules")) != ("hello",15,"free"):
                raise ValueError(f"wrong reference build: {hello}")
            reset = exchange({"type":"reset","id":11})
            if (reset.get("type"),reset.get("id")) != ("ok",11):
                raise ValueError(f"reset failed: {reset}")
            board = [[0]*15 for _ in range(15)]
            # 唯一胜点在第 9 行、第 4 列，对角线上的胜点无法检出坐标转置。
            for y,x in ((9,0),(9,1),(9,2),(9,3)):
                board[y][x] = 1
            for y,x in ((7,5),(10,6),(12,9),(6,13)):
                board[y][x] = 2
            req = dict(type="compute",id=12,board=board,player=1,rules="free",time_limit=60.0,
                       reserve_sec=.05,vcf_budget=6.0,max_depth=40,qply=16,enhanced=1,lmr=1,
                       extend=1,proof_mode=0,book=0)
            out = exchange(req)
            if (out.get("type"),out.get("id"),out.get("x"),out.get("y"),out.get("idx")) != (
                    "move",12,9,4,9*15+4):
                raise ValueError(f"unexpected non-symmetric winning move: {out}")
            result = dict(hello=hello, reset=reset, reply=out)
            if args.quiet_ms:
                if exchange({"type":"reset","id":13}) != {"type":"ok","id":13}:
                    raise ValueError("missing reset before quiet test")
                quiet_board = [[0]*15 for _ in range(15)]
                for i,(x,y) in enumerate(((7,7),(11,11),(7,6),(12,13),(9,13))):
                    quiet_board[y][x] = 1+i%2
                s = args.quiet_ms/1000
                sock.settimeout(s+3)
                start = time.perf_counter_ns()
                q = exchange(dict(req, id=14, board=quiet_board, player=2, time_limit=s,
                                  reserve_sec=min(.05,s/10), vcf_budget=s/10))
                elapsed = (time.perf_counter_ns()-start)/1e6
                row,col = q.get("x"),q.get("y")
                if (q.get("type")!="move" or q.get("id")!=14 or type(row)!=int or type(col)!=int
                        or not 0<=row<15 or not 0<=col<15 or quiet_board[row][col] or q.get("idx")!=row*15+col):
                    raise ValueError(f"invalid quiet response: {q}")
                result["quiet"] = dict(budget_ms=args.quiet_ms, wall_ms=elapsed,
                                       wall_over_budget=elapsed>args.quiet_ms, reply=q)
            print(json.dumps(result,ensure_ascii=True))
            if result.get("quiet",{}).get("wall_over_budget"):
                raise SystemExit("quiet test exceeded requested wall time")
    finally:
        if proc.poll() is None:
            proc.terminate()
        proc.wait(timeout=5)


if __name__ == "__main__":
    main()
