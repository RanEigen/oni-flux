# 首帧真实输入采集

## 范围

现有表采集在第二张表后结束，没有完整网格或帧。本模式延长同一个 GDB 会话，保存六份原始载荷及调用顺序：

| 文件 | 对应输入 |
|---|---|
| elements.bin / diseases.bin | 元素与病菌表 |
| cells.bin | SimData_InitializeFromCells 的完整缓冲 |
| start.bin | Start；本机实际调用为零长度消息，保存为空文件，仅记录调用序号 |
| frame.bin | 首次 NewGameFrame |
| visibility.bin | 首次 PrepareGameData 的可见性输入 |

只导出这六类已知消息缓冲；网格与帧按已核对的记录布局读取，两张表仍保留为不透明原始载荷，不声称所有嵌套内容均已解析。其他调用仅记录 ID 和顺序，不盲目导出未知内存；重复表也会标记为未支持。缺失、乱序、重新初始化或不支持的批量参数不能冒充完整的已知流程。默认两张表模式保持可用。

**没有采集原库返回数据，也没有执行离线物理回放。** GDB 在第一次 PrepareGameData 入口导出输入后脱离，游戏正常继续；所有报告仍为 `captured-unvalidated`，物理验证步数固定为 0。

## 使用

先按 README 构建并运行日常测试。沿用[初始化表采集](setup-capture.md)中的正常 Steam 会话、采集 shell 和私有可执行副本，不改安装文件或系统配置。需要在新进程中新建世界触发初始化，不要加载未明确选择的私人存档，也不要在采集期间修改语言/模组并重启。

在原有采集命令追加以下参数，并选择全新输出目录：

```sh
-DCAPTURE_SCOPE=first-frame \
"-DFRAME_VALIDATOR=$PWD/build/oni-validate-frame-inputs" \
-DOUTPUT_DIR=local/first-frame-capture-001
```

保留原来的 `PROGRAM`、`LIBRARY`、已确认 `EXPECTED_SHA256`、`BUILD_LABEL` 等参数。工具先核对目标库哈希，再启动 GDB。失败时保留私有日志；发生明确的序列拒绝会脱离并恢复游戏，不强制关闭它。超时仍可能终止本次被调试进程，因此不要在其中进行需要保存的游玩。

## 输入检查

`oni-validate-frame-inputs DIRECTORY NEW_REPORT.json` 是纯文件检查程序，不加载 SimDLL。捕获完成后自动调用，也可单独检查。

它按当前 x86_64 U60 已核对的 14 字节头、16/12/12 字节网格记录、28 字节区域记录检查尺寸与长度；本机 Start 为零长度消息，保存空文件并以轨迹中的序号确认；可见性必须为每个内区网格一字节。保留原缓冲中的容量尾部并记录其长度，当前仅容许不超过 64 字节，不修剪或补齐输入。每份载荷最多 64 MiB。

报告记录六份载荷和轨迹的 SHA-256、网格尺寸、区域数、未支持调用数、非有限值及表外索引计数。表外索引可能涉及尚未确认的合法哨兵，只提示进一步核对，不能据此判定原版错误。NaN 位型、原缓冲和顺序保持原样，不做数值归一化。

`known_inputs_complete=true` 仅说明已知六类输入齐全且顺序匹配，没有未支持调用或上述警示，并有正时间、单区域及相符边界。它不证明其他 C 导出没有影响，不证明 ABI/库来源已核验，更不证明物理正确。字段为 false 时应先研究明确缺项；结构错误则不生成采集 manifest，禁止截断、补零或跳过消息来凑通过。

## 验收现状

新增合成测试覆盖完整候选、未知调用、截断网格、可见性长度不符、零时间、缺失/乱序、重新初始化、非有限值及失败自动脱离。默认测试无需游戏、GPU 或私人文件。

2026-12-22 在已登录 Steam 会话取得完整真实首帧输入，保存在忽略目录 `local/first-frame-capture-004/`。报告为 `known_inputs_complete=true`、未支持调用数 0；游戏 build、ABI 元数据指纹和原库映射另记在私有 `audit.json`。真实 Start 为零长度消息，旧采集器曾错误要求 4 字节；现已修复，并由合成测试覆盖空文件及顺序。首帧采集仍不含原库返回数据：GDB 在首次 PrepareGameData 入口脱离，manifest 状态为 `captured-unvalidated`，物理验证步数为 0。接下来需安全运行同输入的离线回放，并另外取得原版发布字段和事件基线。

## 离线首帧观测

按 [私有 ABI 构建说明](simdll-replay.md#abi-与构建) 构建 oni-sim-replay。仅使用已确认同一 build、来源可信的本机库和输入。在单独的进程中运行，不需要游戏或 Steam。ONI_INPUT_CHECK_SHA256 使用采集时已核验的 input-check.json 文件哈希，不能临时对待验证目录重新计算后当作可信预期。ONI_CAPTURE_DIR 指向完整首帧目录，ONI_REPORT 指向私有目录下的新文件。

```sh
ulimit -c 0
timeout 30s ./build-replay/oni-sim-replay \
  --library "$ONI_SIM_LIBRARY" --expected-sha256 "$ONI_SIM_SHA256" \
  --build "$ONI_BUILD_LABEL" --abi-sha256 "$ONI_ABI_SHA256" \
  --first-frame "$ONI_CAPTURE_DIR" --input-check-sha256 "$ONI_INPUT_CHECK_SHA256" \
  --report "$ONI_REPORT"
```

程序在加载库前从同一份内存输入重新生成检查报告，核对指纹、完整性和六次调用的序号、ID、长度及 count=1。按轨迹区分单条与批量入口。初始化后只在 Start 前读取两次快照，核对带边界尺寸、原点为零及逐字节一致性。零长度 Start 使用空指针，实际录制没有保留原始指针值。仅提交一次正时间帧和一次可见性输入，不推断同步完成，不在运行中的线程上保存。

观察成功要求退出 0、新报告 status=observed、snapshot_reads=2、prepare_game_data_calls=1、shutdown_completed=true。超时、信号、缺失报告均算失败。建议三次独立进程分别使用新报告，比较 pre_start_snapshot_sha256 和 num_frames_processed。返回计数允许为零，不能证明已执行物理子步。事件和原版输出对照仍未完成，physics_steps_verified 保持 0。仅用合成库验证过此路径；真实 ABI、快照布局和线程行为仍需本机确认。

### 启动前温度、质量与元素对照

首帧观测报告的 `initial_grid` 对比调用原生库之前保存的输入格子与 Start 前的首张 SIMSAVE v15 快照。输入按行排列，快照假定四周各有一格边界。检查内区温度、质量和元素 ID 的 32 位原始位型，区分正负零，不使用容差。字段布局参考 [oni-lab 固定版本的 v15 格式](https://github.com/RanEigen/oni-lab/blob/51515e9bfc9b11b2b316e8fa46083add39312369/oni_save.cpp)，未复制其实现。该映射仍待真实输入核验。

`changed_cells` 统计至少一个字段发生变化的格子，`temperature_changes` 和 `mass_changes` 分别统计两个字段。按内区 y、x 从零递增，同格按温度、质量、元素 ID 排序。`first_difference` 记录首差坐标、字段及输入与快照的无符号十进制位型，无差异时为 null。报告仅供私有分析。

对同一输入的三次独立运行还应核对 initial_grid 一致性。非零变化可能来自初始化处理或布局假设，保留观测结果并先查原因。零变化也不说明物理步进或事件正确。

输入中的元素是 16 位索引。调用原生库前，程序按本次采集的元素表将索引转换为 32 位 ID，再与快照对应格子的 element_hash 比较。element_changes 记录元素变化格数，first_element_difference 独立记录首处元素差异，即使更早的温度或质量已有变化。两者均按 ID 位型比较，不推断发生了相变。若同一格多个字段变化，changed_cells 只计一次。合成测试包含高位为 1 的 ID、仅元素变化及多个字段同时变化。真实库的元素映射仍待验证。

`initial_grid.mass_balance` 只统计内区主格，排除边界和背墙。按行用 long double 累加输入和快照质量（input、snapshot）。逐格以快照减输入，正差之和为 gain，负差绝对值之和为 loss，带符号差之和为 net。净值为零仍可能出现局部变化，正负零只在位型比较中有区别。

negative_input 和 negative_snapshot 分别统计有限负质量格数。输入非有限值会阻止回放。若 nonfinite_snapshot 非零，snapshot、gain、loss 和 net 均为 null，避免把部分和当成总量。这是 Start 前的初始化诊断，未核算源汇，也不能证明物理子步守恒。

### 同一首帧网格的离线热交换对照

在 README 的默认测试构建或 CUDA 测试构建后，令 FRAME 指向私有采集目录，CHECK 为已经独立核验的输入检查报告的小写 SHA-256。只读取输入，不加载 SimDLL，输出保留在私有环境。

```sh
build/heat-cell-test --first-frame "$FRAME" "$CHECK"
build-heat/heat-cuda-test --first-frame "$FRAME" "$CHECK"
build-heat/heat-cuda-test --first-frame "$FRAME" "$CHECK" 1e-9
```

程序重验完整调用和报告哈希，从初始主格逐行取温度与质量，忽略背墙和尾部容量。统一假设比热为 1 J/(kg K)、面热导 G 为 1 W/K，零质量格绝热。负温度、负质量、非有限输入或无正容量时拒绝。取最小正热容量除以 8G 作为步长，每格邻居权重之和至多 1/2。仅执行一次封闭全网格热交换，未采用原版区域时间、材料参数、相变或源汇。极小质量可能导致步长很小。

检查输入哈希、dt_s 和网格尺寸一致。first_step_changed 和 max_change_K 描述 CPU 相对初态的变化，零变化不能证明发生有效热交换。host-cell 只对照宿主公式。设备验收要求 backend=cuda，两次退出 0，严格模式 bit_equal=1，绝对容差模式 max_error_K 不超过 1e-9，能量相对漂移不超过 1e-12（初始零能量使用绝对值）。77 表示跳过。即使使用真实输入，仍是独立模型实验，physics_steps_verified 保持 0。

### 可选的元素比热模式

仅在已核验同一 build 的私有 ABI 头、元素表和比热字段语义后使用。MEMBER 是该头中 oni_sim::Element 的比热成员名，ABI_SHA 是该头已核验的小写 SHA-256。字段必须是 float。不得把测试头中的字段名或偏移套到真实输入。头文件指纹和编译检查只能核对布局，不能判定一个 float 的物理含义。

在 CUDA 开发环境中运行以下命令。仅做宿主对照时可去掉 CUDA 配置、设备目标及最后两行。

```sh
cmake -S . -B build-material -G Ninja -DBUILD_TESTING=ON \
  "-DONI_SIM_ABI_HEADER=$ONI_ABI_HEADER" "-DONI_SPECIFIC_HEAT_MEMBER=$MEMBER" \
  -DONI_CUDA_HEAT=ON -DCMAKE_CUDA_ARCHITECTURES=89
cmake --build build-material --target heat-cell-test heat-cuda-test
build-material/heat-cell-test --material-frame "$FRAME" "$CHECK" "$ABI_SHA"
build-material/heat-cuda-test --material-frame "$FRAME" "$CHECK" "$ABI_SHA"
build-material/heat-cuda-test --material-frame "$FRAME" "$CHECK" "$ABI_SHA" 1e-9
```

按每格的元素索引查表，以质量乘比热作为热容量。零质量格绝热，正质量格的比热必须有限且大于零，否则拒绝。默认面热导统一取 1，model_dt 为最小正热容量除以 8 的模型步长，未换算成游戏秒。沿用上方逐位、绝对误差和能量验收条件，并核对 model=material-capacity、ABI 指纹、比热偏移和 model_dt 一致。结果只验证给定材料容量下的独立热模型，尚未校准原版传热规律。

### 可选的异质材料界面

同一版本的私有头中若已核验导热字段，可在上方配置命令追加 `"-DONI_CONDUCTIVITY_MEMBER=$K_MEMBER"`。该成员必须为 float，且与比热偏移不同。重新构建后沿用 --material-frame 命令。核对两端输出的 conductivity_offset、interface=harmonic 和 model_dt。取消配置时显式清空该缓存变量。

正质量格读取非负有限导热数值，在此模型中用作相对系数。基础热导取 1，界面乘以两侧系数的调和平均，任一侧为零则绝热。取最小正容量除以 8 倍最大系数作为模型步长；全零系数时按最大值 1 选步长，温度不变。该规则只用于等宽单元串联热阻的独立实验，未核验原版的导热单位、接触修正或更新顺序。
