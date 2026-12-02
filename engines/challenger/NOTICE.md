# 上游与改动

`upstream/constants.h` 原样取自 `iamlinxuhan/GomokuAI` 的 `cpp/src/constants.h`，提交 `0ed160bd0ad3dea06e84ccbeb0dabff34c8b0cae`，`v4.5.1`。文件 SHA-256 为 `c56fd66430cb3f368675fd1ef854a96c1f46d829214d2912a5d9950c6750ecfd`。上游发布声明为 GPL-3.0-or-later；原文见 [COPYING](upstream/COPYING)，完整源码来源见 [固定参考](../../references/gomokuai/lock.json)。

2026-11-30：`Policy.cpp` 移植自该版本 `cpp/src/search.cpp` 的下一层成本预测、软停止和晚着减深公式，继续使用其许可。适配到我方微秒时钟、已有 PVS 和棋型接口；仅候选目标链接该策略。我方改为：根不减深、只在非主变零窗口削减；首四着、攻守三四、杀手、置换表着和已知紧急防守受保护；减深最多两层，浅层越界或杀分按正常深度复搜。并未引入对方整盘引擎、训练模型或开局库到本方引擎。

`gomoku_challenger`、`gobang_challenger` 为带上述 GPL 代码的独立候选构建，不按仓根 MIT 单独标记其整体；原 `gomoku_pbrain`、`gobang` 不链接此模块。正式交付前由负责人核对赛规和对应源码义务。

`rapfi-defense` 实验档参考 [Rapfi 250615 固定源码](../../references/rapfi/README.md) 中 `Rapfi/game/movegen.cpp` 的 `DEFEND_B4F3`、`Rapfi/search/movepick.cpp` 的威胁分层和 `Rapfi/search/ab/search.cpp` 的唯一应手延伸、`vcfdefend`。使用本仓的棋形、候选和搜索接口重写，不导入上游代码文件、模型或开局库；实验档不改变经典 `challenge` 的默认行为。

`rapfi-attack` 参考同一版本 `Rapfi/search/movepick.cpp` 的 `QVCF_MOVES`：先生成冲四候选，再按威胁优先级排序。这里用本仓的五格位掩码和棋型接口重写，作用域限于独立 VCF 的进攻分支；未移植上游整盘搜索、置换表或模型，不和防守实验档叠加。
