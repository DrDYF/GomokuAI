# GomokuAI：五子棋开发仓

⚠️鄙人的Vibe Coding项目⚠️

15×15 自由规则，黑先，五连及长连获胜。产品由正式仓 `课程设计/` 的工作区源码起步，GUI 默认每手 60 秒，可设 `--think-seconds 30`。这里的 `local` 是本项目；外部对手 `gomokuai` 是另一套程序。

`challenge` 已按负责人设定的 20 局至少 16 胜标准完成经典档开发验收；见[经典档验收与神经实验](docs/经典档验收与神经实验.md)。这是固定对手的 60 秒换色筛选赛，不是盲测或正式发布。[挑战者与学生任务书](docs/挑战者与学生任务书.md)保留赛制、历史路线和复现命令。

| 目录 | 负责什么 |
| --- | --- |
| `src/core`、`src/ai`、`src/ui`、`assets` | 棋盘与棋谱、我方搜索、人机界面、运行所需字体 |
| [engines/challenger/](engines/challenger/NOTICE.md) | 独立挑战版策略、上游来源与许可，不是正式产品的默认策略 |
| [arena/](arena/README.md) | 我方无界面引擎入口、外部协议、CPU 对局、计时、独立重放、离线导师查询 |
| [references/](references/README.md) | 三个外部引擎的固定来源、版本校验、构建和验证说明 |
| `tests/engine`、`arena/tests` | 产品回归、裁判和协议回归 |
| `third_party`、`tools` | 产品构建依赖 raylib；从正式仓继承的棋谱/诊断/历史辅助工具。正式对照统一使用 `arena` |
| `.local/build`、`.local/references` | 可重建的本地程序、第三方源档和模型，不进 Git |
| `runs`、[docs/](docs/路线与验收.md) | 每次实验的不可覆盖原始记录；开发路线和已验证的基线 |

从本仓根目录运行（Windows x64，Python 3.11+、CMake、Ninja、MinGW）：

```powershell
cmake -S . -B .local/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build .local/build --parallel 4
ctest --test-dir .local/build --output-on-failure
& .\.local\build\gobang.exe --think-seconds 60
```

只构建无界面版本可在首次配置时加 `-DGOMOKU_GUI=OFF`。对战示例见[竞技场使用说明](arena/README.md)；[重建基线记录](docs/重建基线.md)说明本次究竟验证了哪些事。
