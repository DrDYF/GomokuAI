# GomokuAI：固定 CPU 基准

本目录指 **iamlinxuhan/GomokuAI**，不是本项目的同名工作目录。下载的源码、程序和记录在 `.local/references/gomokuai/`，不编进我方产品。

| 项目 | 固定值 |
| --- | --- |
| 上游 | https://github.com/iamlinxuhan/GomokuAI |
| 版本 | `v4.5.1`，`0ed160bd0ad3dea06e84ccbeb0dabff34c8b0cae` |
| 来源与校验 | [lock.json](lock.json)；固定提交源码归档的 SHA-256，不依赖移动标签或最新发行版 |
| 许可 | 上游第三方声明明确写 `GPL-3.0-or-later`。上游 `LICENSE`、`THIRD_PARTY_NOTICES.md`、含开局表的 C++ 源码均保存在缓存；不重新标记为本项目代码 |
| 版本维护位置 | 固定提交内 `cpp/CMakeLists.txt`、`cpp/src/tcp_server.cpp`、`cpp/src/search.cpp`、`engine.py` |
| 使用的上游目标 | `gomoku_engine_15`，无禁手、五连或长连获胜。经典搜索，无模型下载；参考配置关闭开局书和独立 DFPN 证明线程 |

## 获取与验证

从本仓根目录在 Windows 开发机执行。需要已安装的 Python 3.9+、CMake、Ninja 和 Win64 MinGW GCC；脚本不会安装依赖。

```powershell
python -B references/gomokuai/fetch.py
python -B references/gomokuai/smoke.py
& .\.local\references\gomokuai\build\gomoku_engine_15.exe --selftest
```

首次获取会从上游下载固定源码归档并验证摘要再编译；缓存归档已有时 `fetch.py --offline` 可离线重建。只选原始 `cpp/`、许可与来源说明参与缓存，不改搜索算法。采用 `Release` 单配置、`-static` 链接 MinGW 运行库；编译器、CMake 版本、实际生成程序 SHA-256 见 `.local/references/gomokuai/build-receipt.json`。实际构建的 PE 导入 `KERNEL32.dll`、`msvcrt.dll`、`WS2_32.dll`。不要以程序自报的通用 `1.0.0` 代替取证时的源码提交和实际 EXE 指纹。

## 对局接口

使用上游原生 TCP **换行 JSON**，不是 stdin 的 Gomocup/Piskvork 协议。启动命令是 `gomoku_engine_15.exe --host 127.0.0.1 --port <本场专用端口>`，工作目录可取 EXE 所在目录。上游的后接入客户端会顶掉旧连接；每个并行实例均需独立进程、端口和连接。不要复用普通玩家开着的引擎，也不要将端口开放给外网。

- `{"type":"hello"}` 必须返回 `type=hello,board_size=15,rules=free`。`{"type":"reset","id":11}` 必须回 `ok` 和对应 id；新局清表，同局可保留置换表。
- `compute` 请求发送 `id`、`board[row][col]`（空=0、黑=1、白=2）、`player`、`rules="free"` 和搜索参数。**上游返回 `x=row,y=col`，必须转换为我方 `(列,行)`，并核验 `idx=row*15+col`、在界内且未占用。** 非对称冒烟盘的唯一成五映射为上游 `(9,4)`、我方 `(4,9)`。
- 我方固定比赛档源自上游 `engine.py` 的 Gomocup 长考参数，并**明确改变**时限与余量：`s=比赛预算毫秒/1000`，`time_limit=s`、`reserve_sec=min(0.05,s/10)`、`vcf_budget=s/10`、`max_depth=40`、`qply=16`、`enhanced=lmr=extend=1`、`proof_mode=book=0`。60 秒时允许主搜在手内截止前最多用约 59.95 秒，VCF 最多 6 秒，与主搜共用总时限。上游出厂时限为 300 秒，不能直接照搬。此固定档仅支持单搜索线程。正式公平运行要求记录每手外部墙钟，不以预留 50 ms 推断必然不超时。
- `move.actual_depth` 与 `move.depth` 含义不同，胜证长度和主搜完成深度不能混称。原始回执保留 `reason,nodes,time_ms,vcf_state,vcf_dist` 等字段。取消请求无独立着法回执；超时或断线不得把旧 `id` 的应答算给下一手。`shutdown` 会回 `ok` 并尝试退出，故障兜底只收回该实例 PID。

快速冒烟只证明真实引擎的协议和确定性战术落点。安静盘用 `python -B references/gomokuai/smoke.py --quiet-ms 60000` 额外检验自定义预算（实测墙钟含请求/回包，不含首次进程启动）。它不构成棋力评估。
