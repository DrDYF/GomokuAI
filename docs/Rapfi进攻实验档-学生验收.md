# Rapfi 进攻实验档：学生验收

目标：判断 `--profile rapfi-attack` 在不提高 VCF 预算的情况下，能否更早证成冲四。只在开发仓测试，不改源码、权重、默认档或正式仓。本档不开 `rapfi-defense`，不接主搜 QVCF。

## 构建与正确性

用尚未存在的构建目录，不覆盖其他实验的可执行文件。没有其他 60 秒对局或高负载后再构建与复测。

```powershell
$build = '.local/build-rapfi-attack-01'
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGOMOKU_GUI=OFF `
  -DGOMOKU_CHALLENGER=ON -DGOMOKU_NEURAL=OFF -DBUILD_TESTING=ON
cmake --build $build
ctest --test-dir $build --output-on-failure
```

交 `ctest` 原始日志与构建指纹。重点看 `vcf`（实落核对候选、攻杀顺序、反杀、取消、预算）和 `challenger_position`（两实验档独立、原预算一致）。有失败先报告，不调参数也不改断言。

## 对照：先测算杀，不开整盘赛

从同一个新 `gomoku_challenger.exe` 冻结 `challenge` 与 `rapfi-attack` 两臂。两臂都为 15 路自由规则、单线程、每手墙钟上限 60 秒。保留原 VCF 各项上限。诊断配置两臂都加 `--root-audit 1 --threat-ms 0`：只在诊断中屏蔽先于 VCF 的额外威胁阶段，避免先被 `ThreatProof` 截走；勿据此评价默认整盘行为。真正考察整盘前移除两臂的这组诊断参数。

先冻住题单：归档 `runs/classic-vs-rapfi-dev-20261201-174543` 的第 1 局第 20 手、第 7 局第 14 手是待解释的进攻点，不当成已证 VCF。另加已有证书的冲四局、唯一堵点可守的反例和可反杀的局面。原始题和续着均标为开发诊断，不作盲测。用 `arena.probe` 对齐两臂，运行编号和配置文件均新建：

```powershell
$baseline = 'runs/classic-vs-rapfi-dev-20261201-174543'
python -B -m arena.probe --from-run $baseline --game 1 --ply 20 --config $config `
  --engines challenge rapfi-attack --budget-ms 60000 --run-id $id1
python -B -m arena.probe --from-run $baseline --game 7 --ply 14 --config $config `
  --engines challenge rapfi-attack --budget-ms 60000 --run-id $id2
```

逐题报告 `vcf_state`、`vcf_us`、`vcf_work`、`vcf_attacks`、`vcf_nodes`、选着、整手墙钟。`skipped` 表示 VCF 没有执行，单列；`aborted` 表示预算内没搜完，不作“没有杀棋”。同一工作量上限不等同于同样 CPU 用时，必须并报墙钟。`proven` 是引擎结果，不能拿参考引擎报杀或分数替代独立反杀检查；新增或丢失的胜证逐题交回。仅证明率或成本有改善、且无错误胜证，才提议下一步接入叶端或做整盘换色。
