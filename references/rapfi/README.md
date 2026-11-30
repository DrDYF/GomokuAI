# Rapfi：固定 CPU 压力对手

取自官方 [250615 发行页](https://github.com/dotb1ue/rapfi/releases/tag/250615)，锁定修订 `1be1551ced57e38d53ed58f6d74bf6f8b4bdc230`。这里复现的是上游发行包的 **Windows x64 SSE + Mix9SVQ 自由规则 NNUE**，不是我方引擎组件，也不是先前教学仓自行编译的二进制。权重只供参考对局；不接入我方产品。

从新仓根目录运行（Windows 11，Python 3.11+，Windows 自带的 `tar.exe`）：

```powershell
python -B references/rapfi/fetch.py
python -B references/rapfi/fetch.py --offline
```

前者下载固定发行原包、完整固定源码归档及模型许可证。后者从原包校验或补齐运行文件，不访问网络。两者都拒绝使用指纹不符的已有文件。生成物只在 `.local/references/rapfi/`；`runtime/` 是引擎工作目录，程序名 `pbrain-rapfi-windows-sse.exe`。`lock.json` 提供下载 URL 和所有落地文件的 SHA-256。`config.toml` 使用发行包原件，不用其他版本或本机调过的配置。

协议为 Gomocup/Piskvork。15 路自由规则：`START 15` 等 `OK`，`INFO RULE 0`，`INFO STRENGTH 100`，`INFO PONDERING 0`，`INFO MAX_DEPTH 99`，显式指定 `INFO THREAD_NUM N` 和 `INFO TIMEOUT_TURN <毫秒>`。`BOARD` 的 `1` 是本次轮走方、`2` 是对手，零基 `x,y`，`DONE` 后返回坐标。已实测在 60000 ms、1 线程下程序报告 `mix9svq nnue: load weight from mix9svqfreestyle_bsmix.bin.lz4`，在唯一成五点的局面返回 `(8,7)`；这是接线验证，不是棋力测量。重放时与每手预算一起保存线程数和 exe/配置/权重指纹。

源码的作者清单位于缓存 `runtime/AUTHORS`，GPLv3 文本在 `docs/Copying.txt`。它的网络子模块固定为 [rapfi-networks 的 918b757](https://github.com/dotb1ue/rapfi-networks/tree/918b757a129258e9e765f77fe17d507c2bb1a60b)，该仓许可证为 CC0 1.0，副本在 `downloads/networks-LICENSE.txt`。已核对发行包中两种 `.bin`/`.lz4` 文件分别与该子模块中 `classical/model210901.bin`、`mix9svq/mix9svqfreestyle_bsmix.bin.lz4` 的 Git blob 一致。保留来源和授权，不将第三方文件称为自研。
