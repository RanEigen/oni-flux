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
