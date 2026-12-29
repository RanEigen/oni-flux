# 游戏病菌计数合并

范围仅限同一目标格内的游戏计数和类型选择。参考 [oni-sim-vanilla 的 MergeDiseaseCounts](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/disease.h)，固定提交 70db4091616cc013360c5450a77c42cb711246d7，LICENSE 为 MPL-2.0。本仓库独立实现非负计数子集，未引入外部源码或资源。尚未接入完整帧、邻格扩散、温度更新或事件回调。

输入为按目标格稳定分组的只读事件数组。调用者保证 offsets 从零开始、单调、末项为事件数，各数组容量正确且不重叠。每格一个线程，串行处理该格原始顺序。相同类型相加，255 表示空类型。不同有效类型的比较使用 binary32，平局保留原格，差值向零截断后才决定类型。合并不保证数量守恒。权重为 1 和 2 的类型 0 和 1 分别写入 2 和 5，空格顺序接收得到类型 0 计数 2，反序得到类型 1 计数 23。不能用无序原子加法代替。

负计数、同类求和溢出、需要查表时索引越界、非法比较值、除零或不能安全取绝对值的转换均拒绝。失败格保留初始状态，返回首个失败事件在分组数组中的一基位置，成功为零。此回滚策略是本实验的保护措施，未验证原版异常语义。

## 离线验证

固定合成权重 1、2、0.5，遍历九种类型组合及 1 至 127、1 至 63 的计数对。临时适配器直接调用固定提交的外部函数，仅替换查表容器。在 GCC 14.2、C++23、-O2、-ffp-contract=off 下逐项比对 72009 组类型和计数，结果一致。测试保留滚动校验值和 11 个顺序及边界案例。全为离散字段，不放宽容差。

默认构建后运行 `ctest --test-dir build -R '^germ-merge-host$' -V`。设备对照可独立启用：

```sh
nix develop .#cuda --no-update-lock-file --command bash -c '
  cmake -S . -B build-germ -G Ninja -DONI_CUDA_GERM=ON -DCMAKE_CUDA_ARCHITECTURES=89 &&
  cmake --build build-germ --target germ-cuda-test &&
  ctest --test-dir build-germ -R "^germ-merge-cuda$" -V'
```

设备必须实际 Passed 并输出 backend=cuda exact_cells=72020。退出 77 跳过不算通过。统一内存只用于正确性对照，未测性能。外部函数对照不代表原版验收。

## 从离线首帧读取计数

initial_germs 把已检查的首帧主格病菌数组按原格号转换成合并内核使用的 GermCount。保留有类型的零计数。当前实验拒绝负计数和空类型 255 携带的非零计数。此限制只作用于本入口。未解释其余字段，也未假设初始网格包含后续合并事件或权重。

仅在同一 build 的私有元数据已核实后设置 HEADER 和 COUNT_MEMBER。要求 DiseaseCell 长 12 字节，diseaseIdx 位于首字节，计数为独立的 int32_t 成员。合成测试的 fixtureCount 不代表真实布局。CHECK 为现有首帧检查报告的 SHA-256，ABI_SHA 为头文件的 SHA-256。输入和输出均留在私有目录。

```sh
cmake -S . -B build-germ -G Ninja -DONI_SIM_ABI_HEADER="$HEADER" -DONI_GERM_COUNT_MEMBER="$COUNT_MEMBER"
cmake --build build-germ --target oni-germ-frame
build-germ/oni-germ-frame "$FRAME" "$CHECK" "$ABI_SHA"
```

相同输入重复运行应得到相同 cells、total 和 counters_sha256。摘要依次包含宽高（各 4 字节小端）、每格类型（1 字节）及计数（4 字节小端），不包含结构填充。此入口只读初态，physics_steps_verified 必须为 0。默认构建的 germ-frame 测试使用独立合成输入，无须游戏或私有头。

## 分步事件顺序

apply_germ_events 接受 initial_germs 生成的网格、单步已定量的事件和权重。只适用于写入量已确定、互不读取其他格更新结果的事件。需要实时读取邻格的扩散不能直接用此分组。每步先检查全部目标格，再按目标计数、前缀和、原序填充，时间和临时空间均为 O(格数 + 事件数)。禁止跨步合并。

越界目标拒绝整步。格内算术错误只回滚该格当步的全部写入。返回值按格排列，零表示成功，其余为该格首次失败在当步原始事件流中的一基序号。取最小非零值可定位全步首次失败。CUDA 沿用分组位置并在回读后用宿主映射还原事件号。空步保留网格并清零错误。

四步合成回归从测试布局的六格初态开始，覆盖交错写入、空步、两格回滚及继续写入。第 3 步格 5 和格 0 分别报告事件 4 和 5。另以种子 20261230 连续运行 10000 步，每步 67 个合成事件，逐格对比未分组串行调度的结果和故障位置。两条宿主路径共用单次合并公式，只验证调度一致性。未从真实首帧推断事件。

设备验收沿用上面的命令，另需 backend=cuda exact_cells=6 steps=4。网格分配跨步复用，逐步同步检查，不用 CPU 结果重置设备状态。此测试不计时，不能据此认定数据物理常驻显存。
