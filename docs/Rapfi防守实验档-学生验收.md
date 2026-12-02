# Rapfi 防守实验档：学生验收

只在开发仓验收 `--profile rapfi-defense`，不改源码、权重或正式仓。该档针对防活四、双四、冲四活三保护候选，主搜每条线最多给唯一成五应手延伸一次，静止搜索不扣除唯一成五应手的冲四层数。没有移植 Rapfi 的 NNUE 或完整搜索。

## 构建与回归

只用新目录，避开原基线使用的 `.local/build` 和冻结的神经实验目录。机器有其他 60 秒对局时，先做准备，等它结束再构建与测试。无须安装新依赖。

```powershell
$build = '.local/build-rapfi-defense-01'
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGOMOKU_GUI=OFF `
  -DGOMOKU_CHALLENGER=ON -DGOMOKU_NEURAL=OFF -DBUILD_TESTING=ON
cmake --build $build
ctest --test-dir $build --output-on-failure
```

交构建指纹、测试结果与失败日志；有失败先报告，不更改用例或调参。关注 `movegen`、`search` 和 `challenger_position` 中的新回归。

## 同局面诊断

从同一新 `gomoku_challenger.exe` 冻结 `challenge` 和 `rapfi-defense` 两个档位，只改 `--profile`，线程、时限和其他参数保持一致。用单独的配置文件，不改 `arena/profiles.json`。先看已归档的 `g01` 第 19 手、`g07` 第 13 手和现有非反例；依照 `arena.probe` 用同等 60 秒记录选着、完成深度、根候选分及分数界、逐手墙钟，以及新档的 `forced_ext`、`qvcf_replies`。两臂均可加 `--root-audit 1` 作诊断，但不要把根上界当作精确评分。旧局面只做回归；走成与 Rapfi 一样不算通过。

配置里两臂都用 `protocol: gomocup`、`cwd: .local/build-rapfi-defense-01`、`exe: gomoku_challenger.exe`、`threads: 1`、`info: ["rule 0", "thread_num 1"]`；`args` 分别为 `["--profile", "challenge", "--root-audit", "1"]` 和 `["--profile", "rapfi-defense", "--root-audit", "1"]`。从仓根执行，`$config` 指向新配置，`$id1`、`$id2` 为两个未使用的运行编号：

```powershell
$baseline = 'runs/classic-vs-rapfi-dev-20261201-174543'
python -B -m arena.probe --from-run $baseline --game 1 --ply 19 --config $config `
  --engines challenge rapfi-defense --budget-ms 60000 --run-id $id1
python -B -m arena.probe --from-run $baseline --game 7 --ply 13 --config $config `
  --engines challenge rapfi-defense --budget-ms 60000 --run-id $id2
```

回归正常，再请负责人确认新旧两档的开发换色赛。每手墙钟 60 秒、一个线程、同盘换色，全程关网。棋谱须独立重放；有超时、非法着、错误结果或明显新漏防则保留现场，不补局、不换题。即使新档有增益，也不据此改默认或宣布追平 Rapfi。
