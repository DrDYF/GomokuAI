# 外部参考台账

| 名称 | 锁定对象 | 本仓用途 |
| --- | --- | --- |
| [Rapfi](rapfi/README.md) | `250615` / `1be1551`，官方 Win64 SSE、自由规则 NNUE | Gomocup 协议的固定 CPU 压力对手 |
| [外部 GomokuAI](gomokuai/README.md) | `iamlinxuhan/GomokuAI` `v4.5.1` / `0ed160b`，Win64 Free15 源码构建 | 日常单线程 CPU 对手，使用原生 TCP/JSON |
| [KataGomo](katagomo/README.md) | `Gomoku_20250206` / `9cb3546`，RTX50 兼容 TensorRT 与该包权重 | GPU 离线评析，GTP 回读 15 路自由规则后才接收结果 |

每个子目录有 `lock.json`；获取脚本将大件写入 `.local/references/<名称>/`。不依赖被删除的教学仓，也不把第三方代码当成我方实现。不要用不同哈希的二进制或模型冒充历史对手。离线缓存不等于第三方再分发授权。

```powershell
python -B references/rapfi/fetch.py
python -B references/gomokuai/fetch.py
python -B references/katagomo/fetch.py
```

已有缓存时各脚本支持 `--offline`。KataGomo 发布件较大，首次在特定显卡编译 TensorRT 计划可能需要数分钟，预热不计作落子时间。
