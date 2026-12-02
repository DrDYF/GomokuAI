# Rapfi 第一阶段：经典基线与增量估值复测

只在 `GomokuAI` 开发仓根目录执行。先测经典版对固定 Rapfi 的距离，再测新后端有没有在多数局面带来可用的覆盖和深度。两项串行；不动正式仓，不改参赛配置，不重训、不发布、不消耗留出池。资料均为开发诊断。

## 第一项：32 局整盘基线

导师已生成 `.local/neural-lab/rapfi-step-inc1/`。其中 `plan.json` 固定参赛程序和权重指纹，`openings.json` 是已有紧凑开发池按原顺序取的前 16 个不同家族；开局文件 SHA-256 为 `6e3ccf9680c9731d583f6f19ee08b6a916cebb7a665b33a0804e409ecec341c4`。本机直接执行：

```powershell
python -B -m experiments.neural.rapfi_step baseline --out .local/neural-lab/rapfi-step-inc1
```

该命令校验准备材料，使用原参赛二进制 `challenge` 对 `rapfi`（`250615`、自由规则 mix9svq），每手 60 秒、单线程、每个开局换色，各方执黑 16 局。保持机器空闲，不与复盘、编译或训练并跑。赛程与逐手原始记录写入新的 `runs/classic-vs-rapfi-dev-<时间>/`。全部成功后自动独立重放并生成 `baseline-grade.json`；失败只报告故障及已完成对数，不补局算赢、不覆盖旧目录。耗时由整盘手数决定，不将其当成两小时项目。

报告给出黑白各自胜/和/负、家族等权分、区间、最大墙钟和故障。败局按不同家族选代表例，注明最早能复核的分歧局面、候选着和依据；不能从终局倒推是哪手必败。无论分数多高，此批不判持平。

## 第二项：冻结的 64 个局面

先做预检；成功后运行第二行。与上午完全相同的局面，使用同一份新二进制、同一份 seed 1，串行对比 `OFF`、`full`、`incremental`。两个开启臂均为 `scale=3000`、`share=30`。每个局面三次独立思考，顺序轮换；总计 192 次，每次墙钟最多 60 秒，另加启动、审计时间。

```powershell
python -B -m experiments.neural.value_probe64 --config .local/neural-lab/rapfi-step-inc1/profiles.json --compare-backends
if ($LASTEXITCODE -ne 0) { throw '预检未通过' }
python -B -m experiments.neural.value_probe64 --config .local/neural-lab/rapfi-step-inc1/profiles.json --compare-backends --run
```

第 24、64 个局面出快照。超时、模型/程序指纹漂移、调用失败或原有停止判据触发时保留现场。报告以本次三臂对照为主，不直接拿上午的每次调用时间作分母。对三臂均完成主搜的位置另报相同分母的逐对深度差、持平/提高/降低数；其余战术提前返回单列。耗时用 `Σvalue_us/Σvalue_calls`，覆盖用 `(Σcalls+Σhits)/(Σcalls+Σhits+Σskips)`。报告 `p22` 和 `p33` 的两候选及结果，但不得据此删除反例、调模型或报胜率。

若增量能提高覆盖、主搜深度不比整盘后端差且零故障，交导师审定后才安排 `ON/OFF` 换色整盘；若无收益，保留现状。即便通过，也不直接打正式留出赛。正式闸门现支持 `value-inc-frozen`：必须核验估值文件指纹、实际后端、非零调用和逐手计数。正式比赛仍需另行预声明并准备足量独立家族，门槛未改。

## 导师已完成

- `GMVAL001` 训练权重、融合分、时间份额均未改变。全盘和增量对同一份 seed 1 的 10,199 个教师盘面输出最大绝对差为 0；另测了撤子、跨棋盘复用、边角、视角和同盘不同末手。此为等价验证，不是第二次训练。
- `runs/inc1-p22-60s-01/` 是已完成的三臂单盘探针。整盘、增量、关闭分别完成 11、11、12 层，选点依次 `(11,7)`、`(9,7)`、`(9,7)`。两开启臂按逐手计数计算，每次新推理约 44.44 / 12.62 微秒；含缓存覆盖 3.25% / 11.37%。这个局面提高的是覆盖率，并未收回一层。它是已知反例，不能当盲测。
- `.local/neural-lab/rapfi-root-inc1/` 是独立冷启动的 `p22/p33` 审计。只审主搜，关掉软停止和按时间跳过估值（份额 100%），每次最多 250,000 节点，60 秒仅作保险。`-1--1` 文件是常规根候选，其他文件各自只允许指定根着，分数来自该次独立搜索；根列表最后一列 `true` 表示上界。整盘/增量在每个审计臂的节点、选点、边界和分数均一致。
- `p22` 的 `(9,7)` 与 `(11,7)` 在常规根列表中均出现；目标第 7 层的常规搜索两臂都只完成第 6 层，不记成 7。分别固定单一根着时均完成 7 层：关网 `8100 / 7000`、开网 `8455 / 6880`，顺序都是 `(9,7)` 在前。因此浅层候选遗漏不是本次复现的原因；尚未定位历史 11 层分歧的唯一原因。`p33` 在分别固定根着的第 7 层也有反例：关网更偏 `(6,6)`，全覆盖开网更偏 `(4,8)`，不要据单个历史选点给网络定性。

需要重建实验环境时，用独立目录 `.local/build-value-inc1`，勿覆盖原参赛程序。准备命令只写新输出目录；下列复算命令均不启动正式对局：

```powershell
cmake -S . -B .local/build-value-inc1 -G Ninja -DCMAKE_BUILD_TYPE=Release -DGOMOKU_GUI=OFF -DGOMOKU_NEURAL=ON -DBUILD_TESTING=ON
cmake --build .local/build-value-inc1 --parallel
ctest --test-dir .local/build-value-inc1 --output-on-failure
.local/build-value-inc1/neural_value_tests.exe --parity .local/neural-lab/night-20261201-074500-value-s1/value.bin .local/neural-lab/night-20261201-074500-teacher
python -B -m experiments.neural.rapfi_step prepare --out .local/neural-lab/rapfi-step-recheck
python -B -m experiments.neural.rapfi_step audit --out .local/neural-lab/rapfi-root-recheck
```
