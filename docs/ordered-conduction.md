# 单区域有序导热对照

本实验与双精度调和平均模型分开。外部参考固定为 [oni-sim-vanilla 的物理实现](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/physics.h) 和[对应说明](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/docs/PHYSICS.md)，已核对 [MPL-2.0](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/LICENSE)。仓库独立实现单格计算，未引入外部源文件、游戏头或数据。

## 计算边界

输入为一个稠密矩形区域，y 向上递增。调用者提供有限非负的 float 温度、热容量以及右侧和上方界面的最终热导。零容量代表不参与交换。每条边只有一个系数，边界无通量。外部参考对无绝热材料采用对数形式的几何平均，还涉及两侧相态修正及绝热分支。基础单格函数直接接收已算好的界面值，不能把调和平均或未校准的元素表数值当成这套规则。

外部实现逐行访问每格右边和上边。对单个输出格，等价的贡献顺序是下、左、右、上。每次以旧快照计算温变并在当前累计值上限温。CUDA 每线程独占一格输出，不需要原子加法。两个缓冲常驻，正确性测试每步回读。多区域导热见下文。相变、事件和完整帧调度尚未覆盖。

温差小于 1 K 时跳过。采用提升到 double 的 0.2f 作为子步时长，传热量受两侧较小热容量和四分之一温差限制，并检查平衡温度。每条边的目标温度先舍入到 float，再求温变并累加。有效容量且达到温差阈值时即使热导为零也执行 1 至 10000 K 限温。限温可改变总能量，守恒测试只用不触发该限制的封闭输入。

## 可复核实验

在临时编译单元中使用固定提交的 StepConduction、ExchangeTemperatures 和 HeatCapacity 原函数。最小适配器将区域设为整个矩形，首区域复制全部温度，绝热字节设为 255，质量取容量，比热为 1，每格独立索引。查询表直接返回左格的 right 或下格的 above。只替代存储、快照、系数查询和统计接口，未构建整个外部库。GCC 14.2，C++23，-O2 -ffp-contract=off。逐步逐格对照 float 温度位型。

tests/heat_compare.cpp 的 ordered_region 固定种子 20261223，单独生成 31×17 输入。外部结果按行序仅拼接小端 float 温度，在第 1、2、10、10000 步计算 SHA-256。宿主每次重算四个检查点，无须外部库。另以 2×2 案例检查先限温后交换，调换下和左两边会使第一步 (1,1) 从 25.875 K 变为 25.375 K。

按 README 构建后执行：

```sh
ctest --test-dir build -R '^heat-(step|cell-host)$' -V
ctest --test-dir build-heat -R '^heat-cuda-' -V
```

设备必须显示 backend=cuda，严格和绝对容差测试均通过且各有 ordered_region steps=10000 external_checkpoints=4。每步与 CPU 比较，逐位模式区分正负零，容差模式沿用命令行绝对阈值，不加相对或 ULP 宽限，拒绝非有限值及负温度。此 float 案例单独要求封闭能量相对漂移不超过 1e-6，不能据此放宽双精度实验阈值。设备跳过、宿主对照和外部检查点均不能证明原版或设备实测通过。

## 从首帧构建界面

`--ordered-frame` 将初始主格视作一个封闭矩形，执行一次有序导热。它不使用帧中的活动区域、时间累积、背墙或事件，也不启动 SimDLL。即使输入来自真实采集，仍不能据此认定实际物理步进通过。此前的随机网格回归继续使用固定界面值。

在[首帧材料配置](first-frame-inputs.md)的基础上，确认同一 build 的私有头包含 state 和 float 类型的 gasSurfaceAreaMultiplier、liquidSurfaceAreaMultiplier、solidSurfaceAreaMultiplier。state 低两位依次约定 0 为默认、1 为气体、2 为液体、3 为固体。字段名、含义、单位及布局均需独立核验。保留比热和导热成员配置，在原配置命令上追加 `-DONI_ORDERED_MATERIALS=ON`。未配置时拒绝该模式。

```sh
cmake --build build-material --target heat-cell-test heat-cuda-test
build-material/heat-cell-test --ordered-frame "$FRAME" "$CHECK" "$ABI_SHA"
build-material/heat-cuda-test --ordered-frame "$FRAME" "$CHECK" "$ABI_SHA"
build-material/heat-cuda-test --ordered-frame "$FRAME" "$CHECK" "$ABI_SHA" 1e-6
```

在宿主端计算容量及每格的右、上界面，两侧共用同一 float 系数。两侧绝热字节均为 255 时按单精度对数和指数计算几何平均，否则分别按字节平方乘以预先舍入的 1/65025 缩放导热值，再取较小值。最后乘以双方按对方相态选取的表面系数之积。默认相态的系数为 1。零容量不参与，质量或材料参数为负、非有限值及系数溢出均拒绝。材料、相态或绝热改变后应重建界面。

验收需核对两端输入和 ABI 指纹、model=ordered-full-grid、steps=1。设备需显示 backend=cuda，逐位与绝对误差模式均退出 0。容差示例只允许 1e-6 K 绝对误差。max_change_K 是 CPU 相对初始温度的最大变化，energy_delta 是当前后端的末态与初态容量加权温度总和之差，含舍入和限温影响。只报告该差值，不套用无截断网格的守恒门槛。

临时外部差分使用上文固定提交中的相态选择、非绝热与绝热界面函数，元素表用两种合成材料代替。两侧导热值分别为 1.23f、7.89f，气液固表面系数分别为 (2,3,5)、(7,11,13)。遍历 4×4 相态和 256×256 绝热字节组合，GCC 14.2、-O2 -ffp-contract=off 下 1,048,576 个系数逐位相等。该结果只覆盖上述参数和宿主数学库。

## 按首帧区域顺序执行

沿用上节的私有 ABI 与材料设置，将入口改为：

```sh
build-material/heat-cell-test --region-frame "$FRAME" "$CHECK" "$ABI_SHA"
build-material/heat-cuda-test --region-frame "$FRAME" "$CHECK" "$ABI_SHA"
```

该模式读取同一帧消息内的 28 字节记录，每个模型子步按原顺序逐个执行导热。多记录仅接受单条消息入口，仍核对调用轨迹、文件指纹和原有结构条件。检查报告的 known_inputs_complete 仍表示旧的单记录回放条件，多记录为 false。多记录不进入 SimDLL 或全网格模式。

按固定参考的 [SetActiveRegions](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/world.h) 将半开矩形与未填充网格求交。使用记录给出的上界，不额外排除顶行。区外格保持位型，跨边界不传热，空交集不更新。每个区域读取前一区域完成后的温度，重叠格可能更新多次。CUDA 依次在默认流发射，每次保留整个网格的双缓冲，正确性测试逐区域下载。输出的 regions 包含空交集，max_change_K 比较最终与最初温度。设备首差中的 region 从 1 开始。未推断实际子步数，未执行各区域导热之间的其他物理阶段。

额外回归复用原有 31×17 网格与种子，按 tests/heat_compare.cpp 中四个矩形循环，共 10,000 次区域更新。检查 region_cycle=4 及第 1、2、10、10000 次的四个外部温度哈希。外部对照直接传入矩形，适配器每次刷新全网格快照，未验证原库的局部快照优化。另有 3×2 合成输入验证交换区域次序会改变结果。

### 区域导热的时间调度

固定参考的 [StepPhysics](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/simdll.cpp) 在调度前单独处理启动跳帧和暂停。[SubstepsForFrame](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/physics.h) 只处理运行帧。时钟属于整个模拟，每帧只推进一次，不能给每个区域独立累加。

- 启动跳帧和非正时长均返回零步，保留余量。调用者显式指定启动跳帧。
- 运行帧以 float 累加时长，除以 0.2f 后截断取步数。不足一步时仍执行一步并清零余量。其他情况减去已消耗时长，乘法和减法分别舍入。小负余量也保留。非有限时长和超出参考有符号整数范围的步数会被拒绝。
- 单次 `--region-frame` 以零余量和运行帧为实验假设，取第一条区域记录的时长。输入检查仍要求正时长。输出 frame_mode、carry_in 和 carry_out_bits，steps 是整轮区域扫描的次数。两区域 A、B 在 0.4 秒内执行 A、B、A、B。后续记录的时长不叠加。单次命令不跨进程保留余量，实际首帧是否跳过仍需原版证据。

临时对照使用上文固定参考的时间函数，GCC 14.2、-O2 -ffp-contract=off。从 uint32 种子 20261224 开始，每次先按 1664525 × 状态 + 1013904223 模 2³² 更新，再取 (状态 % 10000 + 1) / 10000.f 秒。连续 1,000,000 帧的步数与余量位型均一致。另按 0.3、0.3、0、0.05、0.2 秒循环 500 次，暂停时绕过时间函数。共 2,500 帧、2,500 个模型子步，四区域的 10,000 次更新复现上述四个温度检查点。这些是外部参考与合成输入的正确性实验。

## 导热后的相变候选

在已核验有序材料的配置中追加 `-DONI_TRANSITION_PROBE=ON`，重新构建后沿用上节的 `--region-frame` 命令。仅当私有 Element 元数据中的 lowTemp、highTemp 为 float，lowTempTransitionIdx、highTempTransitionIdx 为 uint16_t，且已核对字段语义时启用。缺少有效目标的方向使用 0xffff。正质量格的有效阈值必须有限。

每个区域完成导热后，按 y 再 x 检查当前区域。温度严格大于高温阈值加 3 K 时优先考虑升温分支，否则在低于低温阈值减 3 K 时考虑降温分支。无质量、目标缺失或目标超出元素表均不产生对应候选。比较使用 float，恰好等于边界时不触发。分支编号 0、1、2 分别表示无候选、升温和降温。

宿主模式记录首个候选的子步、区域、格子、分支、目标索引和温度位型。设备模式在每次回读后对两份温度执行同一宿主判定，分支或目标不一致时报告 transition_mismatch 并失败，即使温差低于绝对容差。transition_candidates 统计每次扫描命中次数，重叠区域或多子步可能重复计入同一格。transitions_applied=0 表明只读观察。没有改变材料、质量或温度，也没有生成矿物、熔化、下落等事件。首次候选之后的轨迹仍为纯导热实验。

固定参考见上文链接中的 TransitionCell。临时差分仅编译质量检查至目标索引校验的判定片段，使用合成元素表，未运行后续状态变更。对 100,000 组规则分别取两个边界及各自上下相邻的 float，共 600,000 次分支和目标比较，全部一致。另在宿主测试副本中将 301.66666 K 附近的温度降低一个 float 刻度，约 0.00003052 K，0.001 K 容差下仍定位到第 1 步、第 1 区、格子 (0,0) 的离散差异。没有使用真实游戏数据或设备输出。

## 无事件相变 CPU 子步

在区域导热写回后，可独立调用 `phase_step`。输入热容量必须等于 float 质量乘以比热。调用者须按方向核实无需副产物、掉落或其他事件，才可置位 `local_heating` 或 `local_cooling`。每格最多转换一次，升温分支减 1.5 K，降温分支加 1.5 K。质量和格子绝热值不变。若有转换，按新元素重算热容量并重建全网格接触系数，覆盖区域外邻格持有的边。命中未支持的分支、升温需要熔化通知或重建失败时，本次相变不写回，保留导热后的状态。尚未接入帧命令或 CUDA，ONI_TRANSITION_PROBE 仍只读。

以 C 表示热容量、T 表示温度，分别累计 (C'−C)T 和 C'(T'−T)，两项之和用于核对 C'T'−CT。此处没有潜热模型，账目吻合不能证明总能量守恒。

构建后执行 `ctest --test-dir build -R '^heat-step$' -V`。三格回归覆盖导热触发、双向相变、质量、能量分项、跨区接触和下一次导热，另检查事件与非法热导的失败路径。

云端另用临时适配器编译上文固定版本的完整 TransitionCell 函数，使用合成世界和元素表，无矿物、可见性或事件输出。对 i 从 0 到 99999，取元素 i%2，质量 float(i%99)/8.f，温度 250.f+float(i%2001)/20.f。元素 0 仅升温转 1，元素 1 仅降温转 0，阈值均为 300 K，比热分别为 2 和 4。GCC C++23、-O2、-ffp-contract=off 下共转换 46,498 次，转换标志、元素、温度位型与质量全部匹配。该差分不含原版 SimDLL、真实存档或设备测量。
