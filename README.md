# ONI-Flux

*A GPU-accelerated physics simulation engine for Oxygen Not Included.*

ONI-Flux 是一个面向《缺氧》（Oxygen Not Included）的高性能物理计算引擎研究项目，旨在通过 CUDA 实现物理模拟的 GPU 并行化，在控制数值误差、保持游戏物理行为的前提下，提高大规模网格模拟的计算效率。

目前处于研究与早期开发阶段，尚不是可以直接替换原版 SimDLL 的完整引擎。

## Objectives | 项目目标

- 实现独立于游戏引擎的物理模拟计算。
- 将单星球内部的物理计算迁移至 GPU。
- 保持原版物理行为，研究数值误差及长期稳定性。
- 建立统一的 CPU/GPU 正确性与性能验证体系。
- 实现可复现的离线模拟实验。
- 最终接入《缺氧》，提供兼容的 CUDA 加速模拟后端。

## Architecture | 项目架构

```text
           Haskell
    Experiment & Validation
               │
               ▼
      C++ Simulation Core
          ┌────┴────┐
          ▼         ▼
     CPU Backend  CUDA Backend
          │         │
          └────┬────┘
               ▼
      Game Compatibility Layer
               │
               ▼
      Oxygen Not Included
```

## Technology Stack | 技术栈

| Technology | Responsibility |
|---|---|
| C++23 | 核心数据结构、CPU 求解器、原生接口 |
| CUDA C++ | GPU 数值计算、并行算法、显存管理 |
| Haskell | 数学参考模型、性质测试、实验编排 |
| Shake | 实验任务及构建依赖管理 |
| CMake | C++ / CUDA 编译与链接 |
| Nix Flake | 可复现开发环境 |

CUDA 设备代码采用实际工具链支持的语言标准。

Rust 仅作为外部参考实现的语言，不作为本项目的主要开发语言。

## Research | 研究内容

### Numerical Methods

- 热传导与能量交换
- 气体压力及物质输运
- 液体流动
- 元素置换与相变
- 病菌增长与扩散
- 辐射传播
- 离散系统数值稳定性

### GPU Computing

- Structure of Arrays
- Stencil Computing
- Gather / Scatter
- Parallel Scan
- Wavefront Scheduling
- Memory Coalescing
- CPU/GPU Heterogeneous Computing
- Floating-point Reproducibility

### Verification

- CPU/GPU Differential Testing
- Bitwise Comparison
- Floating-point Error Analysis
- Conservation Laws
- Property-based Testing
- Long-term Error Propagation
- Performance Benchmarking

## Project Structure | 目录结构

```text
oni-flux/
├── flake.nix
├── CMakeLists.txt
├── Shakefile.hs
├── include/
├── src/
│   ├── core/
│   ├── cpu/
│   └── cuda/
├── research/
├── tests/
├── benchmarks/
├── fixtures/
└── docs/
```

目录结构为目标设计，随实际开发逐步建立，不预先创建无实际用途的模块。

## Roadmap | 开发路线

### Phase 0 — Research & Foundation

- [ ] 研究原版 SimDLL 的计算行为及接口。
- [ ] 审计现有开源模拟实现。
- [ ] 复用 oni-lab 中必要的存档与离线验证工具。
- [ ] 建立 C++、CUDA、Haskell 开发环境。

### Phase 1 — Headless Simulation

- [ ] 建立独立的模拟数据模型。
- [ ] 实现可复现的模拟输入。
- [ ] 建立原版模拟库离线测试基线。
- [ ] 建立正确性及性能测试接口。

### Phase 2 — CPU Reference Engine

- [ ] 实现必要的 CPU 参考计算模块。
- [ ] 验证热传导及物质输运行为。
- [ ] 建立数学性质测试。
- [ ] 分析实际计算瓶颈和数据依赖。

### Phase 3 — CUDA Engine

- [ ] 实现首个 CUDA 热传导模块。
- [ ] 实现 GPU 病菌及辐射计算。
- [ ] 研究气液模拟的并行算法。
- [ ] 建立 CPU/GPU 混合计算机制。
- [ ] 实现网格数据显存常驻。

### Phase 4 — Optimization

- [ ] 优化 GPU 访存与计算调度。
- [ ] 减少 CPU/GPU 数据传输。
- [ ] 验证长期数值稳定性。
- [ ] 测量真实模拟性能。

### Phase 5 — Game Integration

- [ ] 实现 SimDLL 兼容接口。
- [ ] 接入原版游戏。
- [ ] 验证真实游戏场景。
- [ ] 发布可用的 GPU 模拟后端。

## Design Principles | 设计原则

1. Correctness before performance.
2. Measure before optimizing.
3. Prefer reproducible experiments.
4. Keep the architecture minimal.
5. Separate simulation from the game engine.

不为使用某种语言而引入额外复杂性，不重复实现已经成熟的工具，不在缺乏测试证据时宣称兼容性或性能提升。

## References | 参考项目

- [ONI-SimDLL_Rust](https://github.com/KeringFa/ONI-SimDLL_Rust)
- [ONI-Moono](https://github.com/tigin-backwards/oni-moono)
- [oni-sim-vanilla](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla)
- [oni-sim-replacement](https://github.com/Salacious-Oni-Dev/oni-sim-replacement)
- [oni-lab](https://github.com/RanEigen/oni-lab)

第三方项目作为研究和兼容性参考，代码复用须遵守各自许可证。

## Disclaimer

ONI-Flux is an independent research project and is not affiliated with Klei Entertainment.

本项目不分发游戏本体、原版游戏二进制文件或受版权保护的游戏资源。
