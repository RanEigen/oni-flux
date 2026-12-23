# 单区域有序导热对照

本实验与双精度调和平均模型分开。外部参考固定为 [oni-sim-vanilla 的物理实现](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/sim/physics.h) 和[对应说明](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/docs/PHYSICS.md)，已核对 [MPL-2.0](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/LICENSE)。仓库独立实现单格计算，未引入外部源文件、游戏头或数据。

## 计算边界

输入为一个稠密矩形区域，y 向上递增。调用者提供有限非负的 float 温度、热容量以及右侧和上方界面的最终热导。零容量代表不参与交换。每条边只有一个系数，边界无通量。外部参考对无绝热材料采用对数形式的几何平均，还涉及两侧相态修正及绝热分支。这里直接接收已算好的界面值，不能把调和平均或未校准的元素表数值当成这套规则。

外部实现逐行访问每格右边和上边。对单个输出格，等价的贡献顺序是下、左、右、上。每次以旧快照计算温变并在当前累计值上限温。CUDA 每线程独占一格输出，不需要原子加法。两个缓冲常驻，正确性测试每步回读。多区域、重叠区、相变、事件和帧调度尚未覆盖。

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
