# 中盘估值：一手防守后还剩什么

这是独立的 C++ 离线原型，不改变 `AIEngine`，不使用候选提名实验开关，也不拟合棋型权重。只在两色都没有立即成五和造四着的局面启用；其他局面原样返回传统估值。

对每个颜色 `c`，先取其所有合法落点中最大的现有落点评分。再让对手占一个空点 `b`，重算 `c` 剩余落点中的最大分，取所有 `b` 和不占点两种情况下的最小值，记为 `F(c)`。实验黑方分为 `传统黑方分 + F(黑) - F(白)`。同一个防点能破坏两路攻势时不会凭空给两份分；若攻势相距够远，一手通常消除不了另一处。两色分别试防，不是在搜索里允许过手，也不是胜负证明，分值沿用原引擎的内部单位。

落点评分只读以该点为中心的四条九格线。只有占据原最佳点，或落在与它共线且相距至多四格的位置，才可能让该点降分。实现据此只试可能压低最大值的防点；`--selftest` 将结果和逐格试全盘防点、逐格试全盘进攻点的版本核对，并检查换色旋转与战术局面回退。

从教学仓 `Gomuku` 目录可用现有 MinGW 单独构建，不依赖比赛档案：

```powershell
g++ -std=c++17 -O3 -Isrc tools/experiments/quiet_resilience/probe.cpp src/core/Board.cpp src/core/Zobrist.cpp src/ai/Evaluator.cpp src/ai/Pattern.cpp -o quiet_resilience.exe
.\quiet_resilience.exe --selftest
```

标准输入每行 `n id1 ... idn` 是黑先交替的非终局历史；`id=x+15*y`，坐标从零开始。输出依次是传统黑方分、实验黑方分、是否启用新估值（`0/1`）。[离线对照](../../../build-match/quiet-resilience-v1/README.md)说明谱面来源、评价单位和预定门槛；[实际结果](../../../build-match/quiet-resilience-v1/run-01/report.md)未过门槛，不作为引擎的新默认估值。
