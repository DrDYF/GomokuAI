"""仅启动固定命令；棋局各用自己的引擎进程与协议文件。"""
import json
import queue
import re
import socket
import subprocess
import threading
import time


class ProtocolError(RuntimeError):
    pass


class Wire:
    def __init__(self, profile, directory, label):
        self.profile = profile
        self.q = queue.Queue()
        self.trace = (directory/f"{label}.wire.jsonl").open("x", encoding="utf-8")
        self.err = (directory/f"{label}.stderr").open("xb")
        try:
            self.p = subprocess.Popen(profile["command"], cwd=profile["cwd"], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=self.err, bufsize=0,
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        except BaseException:
            self.trace.close()
            self.err.close()
            raise
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        # 读到整行时即记时，避免将裁判写日志的时间误算成引擎输出延迟。
        try:
            for line in iter(self.p.stdout.readline, b""):
                self.q.put((time.monotonic_ns(), line.decode("utf-8", errors="replace").rstrip("\r\n")))
        finally:
            self.q.put((time.monotonic_ns(), None))

    def log(self, direction, text, at):
        self.trace.write(json.dumps([direction, at, text], ensure_ascii=False)+"\n")
        self.trace.flush()

    def send(self, command):
        at = time.monotonic_ns()
        self.log("in", command, at)
        try:
            self.p.stdin.write((command+"\n").encode("ascii"))
            self.p.stdin.flush()
        except (BrokenPipeError, OSError) as exc:
            raise ProtocolError("engine input closed") from exc

    def recv(self, deadline):
        try:
            at, text = self.q.get(timeout=max(0, (deadline-time.monotonic_ns())/1e9))
        except queue.Empty as exc:
            raise TimeoutError("no complete response before deadline") from exc
        self.log("out", text, at)
        if at > deadline:
            raise TimeoutError("response after deadline")
        if text is None:
            raise ProtocolError(f"engine EOF: {self.p.poll()}")
        return at, text

    def close(self):
        try:
            if self.p.poll() is None:
                try:
                    self.send("quit" if self.profile["protocol"] == "gtp" else "END")
                    self.p.wait(timeout=1)
                except (OSError, ProtocolError, subprocess.TimeoutExpired):
                    self.p.kill()
            self.p.wait()
        finally:
            self.p.stdin.close()
            self.reader.join(timeout=1)
            self.p.stdout.close()
            self.trace.close()
            self.err.close()


class PBrain:
    def __init__(self, wire, request_ms):
        self.wire = w = wire
        end = time.monotonic_ns()+30_000_000_000
        w.send("START 15")
        while True:
            _, line = w.recv(end)
            if line.strip().upper() == "OK":
                break
            if not line.startswith(("MESSAGE", "DEBUG")):
                raise ProtocolError("unexpected START reply: "+line)
        for item in w.profile.get("info", []):
            w.send("INFO "+item.format(ms=request_ms))
        self.request_ms = request_ms

    def move(self, history, deadline):
        # BOARD 里的颜色是相对行动方，而不是黑=1。保持各自的落子顺序。
        me = len(history) % 2
        lines = [f"INFO timeout_turn {self.request_ms}"]
        if history:
            lines += ["BOARD", *(f"{x},{y},{1 if i%2==me else 2}" for i,(x,y) in enumerate(history)), "DONE"]
        else:
            lines += ["BEGIN"]
        self.wire.send("\n".join(lines))
        while True:
            at, text = self.wire.recv(deadline)
            text = text.strip()
            if text.startswith(("MESSAGE", "DEBUG")):
                continue
            m = re.fullmatch(r"(-?\d+)\s*,\s*(-?\d+)", text)
            if not m:
                raise ProtocolError("unexpected move reply: "+text[:200])
            return tuple(map(int, m.groups())), at, text


class JsonBrain:
    def __init__(self, profile, directory, label, ms):
        self.ms = ms
        self.trace = (directory/f"{label}.wire.jsonl").open("x", encoding="utf-8")
        self.raw = (directory/f"{label}.stderr").open("xb")
        self.s = self.p = None
        self.buffer = b""
        try:
            with socket.socket() as probe:
                probe.bind(("127.0.0.1",0))
                port = probe.getsockname()[1]
            self.p = subprocess.Popen([*profile["command"], "--host", "127.0.0.1", "--port", str(port)],
                                      cwd=profile["cwd"], stdin=subprocess.DEVNULL, stdout=self.raw,
                                      stderr=self.raw, creationflags=getattr(subprocess,"CREATE_NO_WINDOW",0))
            end = time.monotonic_ns()+15_000_000_000
            while self.p.poll() is None and time.monotonic_ns()<end:
                try:
                    self.s = socket.create_connection(("127.0.0.1",port), timeout=.3)
                    break
                except OSError:
                    time.sleep(.02)
            if self.s is None or self.p.poll() is not None:
                raise ProtocolError("local engine did not open its TCP port")
            h, _, _ = self.ask({"type":"hello"},end)
            if h.get("type")!="hello" or h.get("board_size")!=15 or h.get("rules")!="free":
                raise ProtocolError("expected 15x15 freestyle JSON engine: "+str(h))
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.s: self.s.close()
        if self.p and self.p.poll() is None:
            self.p.kill()
            self.p.wait()
        self.raw.close()
        self.trace.close()

    def ask(self, request, end):
        txt = json.dumps(request,separators=(",",":"))
        self.trace.write(json.dumps(["in",time.monotonic_ns(),txt])+"\n")
        self.trace.flush()
        self.s.settimeout(max(.000001,(end-time.monotonic_ns())/1e9))
        self.s.sendall((txt+"\n").encode())
        while b"\n" not in self.buffer:
            remaining = (end-time.monotonic_ns())/1e9
            if remaining<=0: raise TimeoutError("JSON response late")
            self.s.settimeout(remaining)
            block = self.s.recv(8192)
            if not block or len(self.buffer)>1024*1024: raise ProtocolError("invalid TCP frame")
            self.buffer += block
        at = time.monotonic_ns()
        line,self.buffer = self.buffer.split(b"\n",1)
        raw = line.decode("utf-8")
        self.trace.write(json.dumps(["out",at,raw])+"\n")
        self.trace.flush()
        if at>end: raise TimeoutError("JSON response late")
        data = json.loads(raw)
        if not isinstance(data,dict): raise ProtocolError("expected a JSON object")
        return data,at,raw

    def move(self, history, deadline):
        grid = [[0]*15 for _ in range(15)]
        for i,(x,y) in enumerate(history): grid[y][x] = 1+i%2
        seconds = self.ms/1000
        msg = dict(type="compute",id=len(history)+1,board=grid,player=1+len(history)%2,rules="free",
                   time_limit=seconds,reserve_sec=min(.05,seconds/10),vcf_budget=seconds*.1,
                   qply=16,max_depth=40,enhanced=1,lmr=1,extend=1,proof_mode=0,book=0)
        data,at,raw = self.ask(msg,deadline)
        if data.get("type")!="move" or data.get("id")!=msg["id"] or not all(
            type(data.get(k)) is int for k in ("x","y","idx")) or data["idx"]!=data["x"]*15+data["y"]:
            raise ProtocolError("invalid JSON engine answer: "+raw[:250])
        return (data["y"],data["x"]),at,raw


def new_player(profile, directory, label, ms):
    if profile["protocol"]=="tcp-json":
        obj=JsonBrain(profile,directory,label,ms)
        return obj,obj.close
    if profile["protocol"]!="gomocup":
        raise ValueError("offline references may not enter CPU matches")
    wire=Wire(profile,directory,label)
    try:
        return PBrain(wire,ms),wire.close
    except BaseException:
        wire.close()
        raise
