# 对局与裁判

当前主目标请用 `gomokuai-top`，不是旧无库 `gomokuai`。开局建池、赛前冻结、换色计分和败局按手还原的完整命令见[挑战者与学生任务书](../docs/挑战者与学生任务书.md)。

`profiles.json` 中 `local` 直接调用与 GUI 相同的 C++ 棋盘和 `AIEngine`。`local-threat` 使用相同二进制，显式开启仓内已有的 `ThreatSearch`、最多六个进攻回合；它用本方主搜收尾，**不是**旧教学仓的 Rapfi 融合后端。它是比较对象，不是默认升级。`rapfi` 和 `gomokuai` 是独立的 CPU 对手。KataGomo 无 CPU 赛程入口。

```powershell
# 以下编号必须是 runs/ 中不存在的新名字；同一开局必换色。
python -B -m arena.runner --opponent rapfi --openings arena/openings/smoke.json --run-id my-rapfi-check
python -B -m arena.audit runs/my-rapfi-check
python -B -m arena.runner --opponent gomokuai --endgame --run-id my-eight-spaces
python -B -m arena.runner --opponent local-threat --openings arena/openings/development.json --run-id threat-screen
python -B -m arena.probe --openings arena/openings/development.json --id axis-dev --run-id same-position
python -B -m arena.teacher --openings arena/openings/development.json --run-id teacher-positions
```

- CPU 比赛默认每手墙钟 `60000 ms`；自定义如 `--budget-ms 30000`。启动/握手单独记录。每局每色新开一个进程，局内复用；每手计时从发送局面前到完整响应，双方同样预留 `min(750 ms, 预算/10)` 给协议及首手延迟加载的开销。归档区分裁判上限和引擎请求，不把对手内部的提前停搜当成超时。当前 CPU 赛道固定单线程、串行比赛。
- `arena/local/pbrain.cpp` 提供 `START 15`、`BEGIN`、按双方实际着手顺序发送的 `BOARD…DONE`、`RESTART`、`INFO`、`END`；不宣称实现全部 Gomocup 命令。Rapfi 的 `1` 表示当前行动方。外部 GomokuAI 的 JSON 坐标是行、列，裁判转换为 `(x列,y行)` 后再检查线性索引与合法性。
- `rules.py` 按末手沿四个方向计连续棋子；`audit.py` **不用此判胜函数**，独立枚举所有跨越末手的五格窗口。重放核对开局、换色、每手输入盘面和相对执色、原始应答、墙钟、终局与文件 SHA。正式结果保留双方执色以及超时、非法着、进程/协议错误；异常换色对不进正常完赛得分。`summary.json` 不是显著性检验。
- 每次生成 `runs/<id>/manifest.json`、各局的 `*.wire.jsonl` 和 `*.stderr`、`turns.jsonl`、`receipt.json` 和汇总。运行中断时保留已完成的记录，`audit` 报缺局，不静默从另一轮补局。`smoke.json` 和 `--endgame` 是功能题；`development.json` 是公开开发集，均不能作盲测胜率。
- 离线 `teacher` 接收同一格式的开局集，GTP 坐标跳过 I，`A15` 对应左上 `(0,0)`；逐盘清空，明确设置并回读自由规则，输出 `labels.jsonl`、原始协议与上游日志。`--visits 512 --seconds 5` 是单盘目标和时间上限，真正的 `Root visits` 在 `gtp_logs`；建议着不是胜证。
