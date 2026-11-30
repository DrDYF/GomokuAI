# KataGomo：GPU 离线参考

本目录固定此前对照使用的 [`hzyhhzy/KataGomo` 的 Gomoku_20250206 发布](https://github.com/hzyhhzy/KataGomo/releases/tag/Gomoku_20250206)，取其中支持 RTX 50 的 `KataGomo20250206.CompatRTX50.7z`。同标签源码 `9cb3546a8107ff0547def7d9d9a367de6c997355` 单独保存；不声称用户自行编译会逐字节复现官方可执行文件。2026 年另一个版本为不同网络，未混入此基准。

用途是 GPU 离线标注与对照，不是产品依赖。仅下载、提取到本仓忽略目录 `.local/references/katagomo/`；不安装 CUDA/TensorRT、系统服务、Java 或 Python 包。需 Windows x64、自带 `curl.exe` / 可读 7z 的 `tar.exe`、Python 3.11+；实际运行需要可用的 NVIDIA GPU 和相容驱动。只下载以备查也可在无 GPU 状态使用获取脚本。程序包约 1.87 GB，选取的运行文件约 3.85 GB，另需源码与本机 plan 缓存空间。

从仓根执行：

```powershell
python -B references/katagomo/fetch.py
python -B references/katagomo/fetch.py --offline
python -B references/katagomo/smoke.py
```

`fetch.py` 核对源档和运行包 SHA-256，再核对 36 个提取文件的签名；报错不会替换已有运行目录。源码在 `.local/references/katagomo/KataGomo-9cb3546a8107ff0547def7d9d9a367de6c997355/`。所有来源、精确字节数、网络权重/引擎/原始配置 SHA 见 [lock.json](lock.json)。上游源码 [LICENSE](https://github.com/hzyhhzy/KataGomo/blob/9cb3546a8107ff0547def7d9d9a367de6c997355/LICENSE) 为 MIT 条款，源码中另列第三方例外；模型由发布页标注智子赞助训练，未在此认定权重和随包 NVIDIA/Microsoft 运行库拥有相同的再分发授权。

## 运行口径

- `cwd=.local/references/katagomo/runtime/KataGomo20250206`；引擎为 `engine/gom15x_trt.exe gtp -model weights/zhizi_renju28b_s1600.bin.gz -config engine.cfg`。配置完整覆盖项见 [smoke.py](smoke.py) 的 `PROFILE`。8 搜索线程、单 GPU、批上限 32、`ponderingEnabled=false`；64 位 Windows 官方程序允许独立进程调用。模型名含 `renju` 不代表棋局要设禁手。
- 握手 `protocol_version` 应返回 `2`。设置 `boardsize 15`、`clear_board`，显式发送 `kata-set-rules {"basicrule":"FREESTYLE","vcnrule":"NOVC","firstpasswin":false,"maxmoves":0}`，随后 `kata-get-rules` 必须回读匹配的 JSON。GTP 字母跳过 I，行号由底向上：我方零基左上坐标 `(0,0)` 对应 `A15`，`(14,14)` 为 `P1`，`H8=(7,7)`，`J8=(8,7)`。`play B H8` 等同步历史，`genmove W` 返回并执行该着。
- 离线冒烟按 `maxVisits=512,maxTime=5` 双上限，**不是**每手 60 秒的正式赛程。上游批处理会有访问数过冲，计数从 `Root visits` 读取，耗时从 `Time taken` 读取。对弈时若要改变预算，应另建配置，记录实际 `maxTime` 和 `maxVisits`；不把 `512 visits` 静默称作“用足 60 秒”。第一次 plan 构建可能耗时数分钟；`homeDataDir=cache` 令它写入运行目录内的 `cache/trtcache`，预热和每手计时要分开。
- `smoke.py` 只做一个合法三手局面的验证，不做裁判。给每次运行新建 `.local/references/katagomo/smoke/gtp-*/`，保留 `requests.gtp`、原始标准输出/错误、上游日志与 `outcome.json`；校验每个请求 ID 的成功应答、规则、合法空点和 GPU 搜索证据。

本机 RTX 5070 Ti Laptop、驱动 `616.56` 的首次实测，`B H8, W J8, B H9` 后白选 `H10`，TensorRT 日志记录 1.688 秒、519 次根访问。加载已有 plan 的另一轮同着，1.625 秒、518 次根访问。着法和数值不作为确定性测试或棋力成绩。
