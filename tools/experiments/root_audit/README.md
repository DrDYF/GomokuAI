# 根候选与分支审计

这个教学探针区分「某手没进根名单」与「它进了名单，但在给定搜索深度没有排在第一」。它只分析合法、尚未结束的 15 路自由五子棋盘面，不修改 AI，也不把较高的内部估分当作救着或胜证。

从教学仓的 `Gomuku` 目录运行：

```powershell
cmake -S . -B build-verify -G "MinGW Makefiles" -DBUILD_TESTING=ON
cmake --build build-verify --target gomoku_root_audit --parallel 8
ctest --test-dir build-verify -R '^root_audit_regressions$' --output-on-failure
@('pool 2 112 128', 'root 3 2 112 128', 'branch 3 96 2 112 128') | .\build-verify\gomoku_root_audit.exe
```

`112,128` 是这个合成示例的黑、白两手，`96` 是第三手待查的合法空点，不是实战测量。命令每行一条，标准输出每行一个 JSON；非法坐标、占子、已终局或行尾多余字段会返回错误并终止进程。点号 `id=x+15*y`，坐标从零开始；`n` 是落子数，黑先；`side` 为根盘将行棋的一方（`1` 黑，`2` 白）。固定深度 `d` 从 `1` 到 `60`，含根着，每次搜索请求的时间上限为 10 秒。

| 请求 | 返回含义 |
| --- | --- |
| `pool n id...` | `stock` 是默认根部有序候选，`initiative` 是实验提名器的有序候选，`phase` 是该提名器的阶段；`geometry` 是按旧策略排列、不受根名额限制的邻域候选，并非全部合法空点。`quiet=true` 表示双方都没有一步成五，并且谁都不能一手造出下一手成五点；它不排除活三或更远的威胁。 |
| `root d n id...` | 使用默认候选与主搜索迭代加深至 `d`，不走 `AIEngine` 外层的 VCF 等捷径。只有 `complete=true` 时，`move`、`score` 才代表目标层。未到目标就因短杀早停或超时时，二者为 `null`；`depth`、`last_move`、`last_score` 只记录最后完整层，尚无完整层时后两项为 `null`。 |
| `branch d move n id...` | 强行选择指定合法空点（可在名单外），然后以根着后的 `ply=1`、剩余 `d-1` 层进入默认主搜索，入口使用完整的 Alpha-Beta 窗口。`score` 是返回至**根方视角**的固定深度分数；`static_score` 只是根着落下后、任何续搜前，同一根方视角的静态分。超时时 `complete=false`、`score=null`，已有的静态分不能代替搜索分。 |

完整窗口只用于指定着的入口。内层仍使用引擎原有的候选裁剪、PVS、置换表和有界静止搜索；`complete=true` 表示这个选择性搜索完成目标深度，不表示穷尽全部合法应对或证明真实胜负。`score`、`static_score` 都是引擎内部单位，不是获胜概率。`wall_us` 为微秒；`nodes` 包含主搜和静搜，两种请求所做的工作不同。

每条 `root` 或 `branch` 查询都清空置换表和排序历史，即使共用一个探针进程也是冷表。实战引擎同局复用置换表，另有墙钟预算与外层战术入口；冷跑结果不自动重现实战，更不能用冷跑的节点数推断实战某一分支是否被展开。

## 记录正在下的棋

`gomoku_live_trace` 调用原有的 `AIEngine::think`，不另起一个冷引擎猜它刚才搜了什么。每个进程在一局内始终执同一色并复用置换表；要开新局，单独输入一行 `new`。只有这个诊断目标及其测试编译 `GOMOKU_ROOT_TRACE`，正常 GUI 不带记录钩子。

```powershell
cmake --build build-verify --target gomoku_live_trace root_trace_tests --parallel 8
ctest --test-dir build-verify -R '^live_root_trace_regressions$' --output-on-failure
@('0', '2 112 113', 'new', '0') | .\build-verify\gomoku_live_trace.exe 1500 3
```

第一个参数是请求思考的毫秒数；第二个可选参数是最大深度，省略则用引擎默认值。每行输入 `n id...`，完整列出非终局历史；示例中黑方先走中心 `112`，对方走 `113` 后再次请求。后续历史必须接在该进程上一手实际落子之后，再多一手对手应答；错局或非法历史拒绝进入热表。

每行输出一个 JSON。`last` 为最后完整层，`pending` 为因到时等未完成的下一层，二者均可为 `null`。`order` 是该层预定名单；`visits` 仅包含实际进入的着法。`first_window` 为首次窗口，`narrow` 为已返回的零窗值，`researched` 表示启动了全窗复搜，`window` 为最终尝试的窗口。`value=null` 和 `bound=unfinished` 表示没有可交付的分数；`upper`、`lower` 分别是上界和下界，不能当成精确分。一步成五、必挡或 VCF 快速返回时没有本次普通根层，不沿用上一手的记录。`search_us` 单位是微秒，不含输出 JSON 的时间。跟踪构建在固定深度可对拍，但记录本身有开销，不能保证同一墙钟预算下逐着相同。
