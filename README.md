## 实验题目：五子棋AI

## 比赛运行

双击 `gobang.exe` 时，AI 每手默认使用 60 秒搜索预算。赛制要求其他时限时，可在 PowerShell 中运行 `./gobang.exe --think-seconds 30`，参数为正整数秒。棋谱的 `budget_ms` 记录实际配置。达到深度上限或提前确定着法时，AI 可以早于预算出手。

## GUI
- [raylib](https://github.com/raysan5/raylib)
- [EasyX](https://easyx.cn/)
- [SFML](https://www.sfml-dev.org/)


## AI算法参考

- [五子棋AI算法](https://blog.csdn.net/lihongxun945/category_6089493.html)
- [蒙特卡洛树搜索 MCTS 入门](http://nooverfit.com/wp/%E8%92%99%E7%89%B9%E5%8D%A1%E6%B4%9B%E6%A0%91%E6%90%9C%E7%B4%A2-mcts-%E5%85%A5%E9%97%A8/)
- [面向初学者的蒙特卡洛树搜索MCTS详解及其实现](https://www.daimajiaoliu.com/daima/4795138e3900404)
