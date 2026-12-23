# ONI-Flux

面向《缺氧》（Oxygen Not Included）的 CUDA GPU 物理计算引擎研究项目。目标是在 GPU 上执行**单星球内部**的大规模物理模拟，尽可能保持原版行为，研究浮点误差、长期传播和离散事件分歧，最终提供可替代原版 SimDLL 的兼容接口。

当前已有 C++23/CMake 原版 SimDLL 离线初始化和受限回放入口；真实表已采集，合成真空网格上的静态快照与零时间数据发布已通过验证。**尚无完整真实网格/帧回放、真实物理步进、Shakefile 或物理测试套件**，阶段 2 尚未完成。数学正确、行为兼容、逐位相等、容差一致和长期稳定必须分别验证。

## 技术栈与目录

| 技术 | 职责 |
|---|---|
| C++23 | 核心、CPU 参考后端、原生接口、数据解析和性能测试 |
| CUDA C++ | Kernel、显存管理与并行计算；设备标准按实际工具链选择 |
| Haskell | 数学参考、QuickCheck 性质测试、实验描述与 Shake 编排 |
| CMake / Ninja | 原生编译、链接与后续 CTest 集成 |
| Nix Flake | CPU 默认环境及独立启用的 CUDA 工具链 |

Rust/Python 仅复用外部参考项目或历史工具，不新增独立子系统。Shake 调用 CMake，不重写编译依赖管理。`src/sim_init.cpp` 是初始化入口，`src/sim_replay.cpp` 是受限回放入口；`tests/` 包含合成 ABI/采集/回放测试和 CUDA 冒烟；`docs/` 记录调用边界与私有验证。其他目录按实际需求建立。

## NixOS 开发环境

Flake 固定初始化时系统 registry 的 nixpkgs 提交 `278fc0985ac9e8660f513971a9192699f0b63dd1`，使用公开 GitHub 地址以避免持久化机器专属 store 路径；没有另引 nixpkgs 分支或 flake-utils。仅声明已检查的 `x86_64-linux`。CPU shell 不评估或拉取 CUDA，CUDA shell 仅允许所需 NVIDIA 工具链包的非自由许可。

```sh
nix develop path:.                     # CPU；path: 也包含尚未 git add 的 Flake
nix develop path:. --command c++ --version
nix develop path:. --command ghc-pkg latest shake
nix develop path:. --command ghc-pkg latest QuickCheck
nix develop path:.#cuda --command nvcc --version
```

文件纳入 Git 后可使用 `nix develop` / `nix develop .#cuda`。`flake.lock` 已锁定同一公开 nixpkgs 提交及源码 narHash，应与 `flake.nix` 一起提交。日常验证可加 `--no-update-lock-file`，防止意外更新依赖；升级时显式检查锁文件 diff。已验证本机使用锁文件进入两个 shell，尚未进行第二台机器的复现验收。

若沙箱不允许写默认 Nix cache，可给命令加 `XDG_CACHE_HOME=/tmp/oni-flux-cache`。初始化另使用 `--override-input nixpkgs path:<系统 registry 对应的 store 源码路径> --no-write-lock-file`，复用本机**相同提交**，不把该路径写入项目配置。

环境冒烟示例（临时目录自行选择，不是物理正确性测试）：

```sh
nix develop path:. --command bash -c \
  'printf "#include <expected>\nint main(){return std::expected<int,int>{0}.value();}\n" | c++ -std=c++23 -x c++ - -o /tmp/oni-flux-smoke-cpp && /tmp/oni-flux-smoke-cpp'
nix develop path:. --command ghc -e \
  'Test.QuickCheck.quickCheck (\(x :: Integer) -> x + 0 == x)' -XScopedTypeVariables -package QuickCheck
```

### 离线加载器与日常测试

```sh
nix develop path:. --no-update-lock-file --command cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
nix develop path:. --no-update-lock-file --command cmake --build build
nix develop path:. --no-update-lock-file --command ctest --test-dir build --output-on-failure
```

默认 CMake 工程仅启用 C++23，不依赖 CUDA 或游戏。OpenSSL libcrypto 用于成熟 SHA-256 实现。原有 41 项合成测试验证加载器、失败路径、GDB 采集和受限回放，另有独立的热交换数学测试，均不验证原版物理；Nix shell 提供 GDB。真实库通过命令行显式提供路径、预期哈希、build 标签及新报告文件名；见 [离线初始化说明](docs/simdll-init.md)。

本机原版库已在三个独立进程中完成初始化/分配/关闭。缺少真实初始化表时，PrepareGameData 与快照探测会在原库内崩溃，默认程序因此不调用它们，报告物理验证步数为 0。该离线检查不启动游戏；详细报告留在忽略的 `local/`，不提交实验数据。

已完成[一次性真实表采集](docs/setup-capture.md)：经用户授权启动游戏并新建世界，GDB 导出同一会话的元素/病菌表、固定指纹并自动脱离，确认版本 `U60-766861-SCRPAN`。可选 `capture` shell 提供图形库及 patchelf，主程序副本及所有数据留在私有目录，安装文件不改动。

另有[首帧输入采集模式](docs/first-frame-inputs.md)，保存完整初始网格、Start、帧和可见性输入；`oni-validate-frame-inputs` 只读文件并核对尺寸、顺序、指纹和未支持调用。2026-12-22 已取得同一真实会话的完整首帧输入；结构检查为 `known_inputs_complete=true`，未支持调用数为 0，并单独核验库映射。原版发布输出尚未采集。新增 [首帧离线观测模式](docs/first-frame-inputs.md#离线首帧观测)，仅用合成库验证过调用顺序和输入拒绝路径，尚未验证真实场景。

该流程现已接入正式 [oni-sim-replay](docs/simdll-replay.md)：显式配置私有 ABI 头后才构建真实目标，编译校验布局并固定 ABI 指纹。真实库三个独立进程的完整报告一致，每个进程两份静态快照逐字节一致；两次 PrepareGameData 只验证发布计数。这是零时间、空区域的合成真空网格，物理验证步数仍为 0；`oni-sim-init` 保持仅初始化。

### CPU 热交换数学对照

`src/heat_step.cpp` 提供封闭二维网格的双精度显式热传导子步。它独立于原版回放，未校准原版公式、材料、相变或更新顺序。输入按行排列，容量 C = 质量 × 比热容，零容量格绝热。每条有效邻边共用热导 G，四周无通量，无源汇；每格按左、右、上、下顺序从旧温度读取，写入新缓冲：

`T'_i = T_i + Σ_j (G Δt / C_i) (T_j - T_i)`

只对正容量邻格求和。要求非负有限输入，每格有效邻居数乘 G Δt 不超过该格容量，保证精确算术下新温度为凸组合。此限制允许等号，不保证所有临界步长都会收敛。

按上方命令构建后运行 `ctest --test-dir build -R '^heat-step$' -V`。固定合成输入直接写在 tests/heat_step.cpp 中，不使用随机数。可精确表示的单步案例逐位比较；双格温差按 5/8 逐步衰减，连续 1,000 步逐格绝对误差上限 1e-10 K。4×3 非均匀容量案例逐步核对初始温度范围及封闭能量 Σ C_i T_i，10,000 步内相对漂移上限 1e-12，末步相对理论平衡温度的绝对误差上限 1e-9 K。此测试不测性能，不含事件，不能替代真实输入或 CPU/GPU 对照。

可选的异质网格传入每格导热系数 k（无量纲），各界面改用 G 乘以两侧 k 的调和平均。任一侧 k 为零时绝热。每格所有有效界面的热导之和乘 Δt 不得超过该格容量。CPU 和 CUDA 均按较小值与较大值的固定顺序计算，避免直接相乘溢出。CUDA 初始化时只上传一次系数，未传入时沿用统一热导。首帧参数及限制见[材料模式](docs/first-frame-inputs.md)。

对照程序额外运行 31×17 异质网格 10,000 步，包含零导热和零容量格。沿用下方逐位、绝对误差及能量阈值，检查 interface=harmonic 之后的输出。模型无外部源汇，质量固定，不模拟事件。

另有[单区域有序导热对照](docs/ordered-conduction.md)，用固定外部参考的合成温度检查点验证 float 累加顺序。它接收预计算的界面热导，独立于上述双精度模型。

### CUDA 热交换对照（可选）

在同一封闭网格模型上，CUDA C++20 每线程写一格，旧温度和容量只读，两个温度缓冲在显存中轮换。初始化时调用一次 CPU 子步检查输入，结果丢弃。advance 只在默认流发射 Kernel，download 回传并同步。对照程序每步下载检查，不计时。未启用 fast-math；CUDA 测试目标用 `--fmad=false` 禁止融合乘加，使运算舍入顺序与 CPU 参考相同。逐位结果仍以设备实测为准。

默认 CTest 的 heat-cell-host 只用 C++23 执行单格公式，与独立 CPU 子步对照，不能覆盖 GPU 发射、越界或同步。以下命令用于仓库已记录的 sm_89 设备：

```sh
nix develop .#cuda --no-update-lock-file --command bash -c '
  cmake -S . -B build-heat -G Ninja -DONI_CUDA_HEAT=ON -DCMAKE_CUDA_ARCHITECTURES=89 &&
  cmake --build build-heat --target heat-cuda-test &&
  ctest --test-dir build-heat -R "^heat-cuda-" -V'
```

两项设备测试分别运行同一固定输入。heat-cuda-bits 按 double 位型比较，区分正负零。heat-cuda-absolute 使用绝对误差 ≤ 1e-9 K，可用 `build-heat/heat-cuda-test 1e-10` 单独配置。容差模式也报告首次位差，正负零数值相等。不使用相对温差或 ULP 放宽判定，非有限值和负温度直接失败。两项均检查封闭能量相对漂移 ≤ 1e-12。零能量单格检查负零位型（能量残差按绝对值），单列、单行各 32 步，31×17 含真空格的非整块网格 10,000 步。必须有 backend=cuda 且两项实际 Passed 才表示两种检查均通过；无设备返回 77，跳过不计通过。此处没有模拟事件、原版输入或 GPU 性能结论。

### CUDA 环境冒烟

```sh
mkdir -p build
nix develop path:.#cuda --no-update-lock-file --command bash -c \
  'nvcc -std=c++20 -arch=sm_89 -ccbin "$CUDAHOSTCXX" tests/cuda_smoke.cu -o build/cuda-smoke && ./build/cuda-smoke'
```

`sm_89` 对应本机 GPU，其他设备需选择其支持的架构。测试上传 1,003 个整数，执行带边界检查的 Kernel，同步、回传并逐项核对 CPU 预期；检查 CUDA 调用错误。退出码 0 表示通过，77 表示没有可访问设备，1 表示错误或结果不符。沙箱隔离 GPU 时须获准在宿主机执行，不能把跳过当作通过；无须修改系统配置。这是环境测试，不验证物理行为或性能。

## 初始化检查与限制（2026-12-21）

- 本机：Nix 2.36.0、Codex CLI 0.171.0；CPU shell 提供 GCC 16.2.0、GHC 9.12.4.20261102、CMake 4.5.0、Ninja 1.13.2、Shake 0.19.9、QuickCheck 2.16.0.0。
- 驱动模块及用户态库标识 620.85.02，PCI 可见 NVIDIA `10de:28e0`；当前会话没有 `/dev/nvidia*`，`nvidia-smi` 无法连接驱动。不能据此确定可用显存、计算能力或运行兼容性。
- 本机 nixpkgs 选择 CUDA nvcc 13.5.37，host compiler 由 `cudaPackages.backendStdenv` 选择（本次评估为 GCC 16.2.0），不使用绕过编译器版本检查的参数。CUDA shell 加入 NixOS 驱动库搜索路径，不能替代设备访问与兼容性实测。
- 默认 CPU shell 已通过临时 CMake/Ninja C++23 构建、CTest 1/1、Shake 加载及 QuickCheck 1,000 例。CUDA shell 内 nvcc C++20 编译链接通过，运行返回 `no CUDA-capable device is detected`（冒烟退出码 77）；尚未执行 Kernel。
- `nix flake check path:. --no-write-lock-file --no-build` 两个 shell 评估通过；公开固定提交的 Flake 解析通过，得到与本机 registry 相同的源码 narHash。Codex 配置在隔离的临时 CODEX_HOME 下经 `codex app-server --strict-config --print-startup-config` 校验通过。这些检查不证明真实物理正确性或 GPU 性能。
- 锁文件补齐后，使用 `--no-update-lock-file` 重新验证两个 shell 评估、CPU C++23 编译运行、Shake 加载、固定种子 `20261221` 的 QuickCheck 1,000 例及 nvcc 版本。冒烟文件仅保存在忽略的 `.cache/lock-smoke/`，不构成项目物理测试套件。
- 后续 GPU 运行验收：经授权在沙箱外执行，宿主机 RTX 4060 Laptop GPU、计算能力 8.9、显存 8,229,093,376 字节、驱动 620.85.02；CUDA driver/runtime API 均为 13050。nvcc 13.5.37、GCC 16.2.0、设备 C++20、`-arch=sm_89` 编译的 `tests/cuda_smoke.cu` 连续三次通过，每次 1,003 个回传值全匹配。上面的“无设备”记录描述沙箱可见性，不代表宿主机驱动故障；GPU 环境验收现已完成。

Codex 配置使用 `high` 推理、`workspace-write` 和 `on-request`，不固定账户模型，不保存凭据或私人路径；禁用默认沙箱网络和额外临时目录写入。字段依据[官方配置参考](https://developers.openai.com/codex/config-reference/)，项目配置需先信任仓库才加载，并受上级受管策略约束。工作区内的破坏性操作仍需按 `AGENTS.md` 获得明确授权，sandbox 本身不能替代这项约束。

## 验证与性能规范

相同输入、初态、种子和事件顺序下比较 CPU/GPU，定位首次不同的模拟步、网格、字段及事件；浮点保存位型，单独处理 NaN、无穷与正负零。容差、覆盖字段及长期步数预先声明。合成例只验证工具，真实物理必须使用原版离线基线。

性能另行采样：真实步耗时、P50/P95/P99、步/秒、网格/秒、Kernel、传输与同步开销；保留硬件、编译参数、线程数、输入哈希、游戏 build 和后端版本。无实测不宣称加速。阶段门槛见 [ROADMAP.md](ROADMAP.md)。

## 参考项目审计

以下五仓库在本轮均通过 GitHub 连接可访问；提交号固定检查时版本。尚未在本机编译这些项目，兼容性仅为上游声明与静态检查。

| 项目与检查提交 | 许可、能力及复用边界 |
|---|---|
| [RanEigen/oni-lab](https://github.com/RanEigen/oni-lab/tree/51515e9bfc9b11b2b316e8fa46083add39312369) | 根目录未见 LICENSE，复用前确认授权。已有 C++23/zlib 存档解析、v14/v15 部分字段查询及 oni-grid-v1 首差异比较；STATUS 仍把真实单房间原版回放标为待验证。优先复用格式和工具，经审计后选取最小代码；不迁移自动队列与服务。 |
| [KeringFa/ONI-SimDLL_Rust](https://github.com/KeringFa/ONI-SimDLL_Rust/tree/1f222992bde3f85dc6980d55c0a0acfd67909b83) | 递归文件树未见许可证文件，授权待确认。README 目标 U60/build 764025，最新提交又提高 minimumSupportedBuild 至 764961，须核实；当前 Windows 构建，Linux 未维护。按星球并行，不能直接解决单星球 GPU 目标；逐位一致为上游声明。 |
| [Salacious-Oni-Dev/oni-sim-vanilla](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/tree/70db4091616cc013360c5450a77c42cb711246d7) | MPL-2.0。接口、物理文档、消息录制及 diff 驱动可参考；README 基线 build 744825，Windows DLL/MinGW，且记录零热容量 NaN 的主动行为差异，不等同于原版真值。 |
| [Salacious-Oni-Dev/oni-sim-replacement](https://github.com/Salacious-Oni-Dev/oni-sim-replacement/tree/5af0dea9b35121051a8abeb87c9029b5d6d57818) | MPL-2.0；Beta 1 目标 U60/build 764025、Spaced Out，含额外化学及框架行为；适合接口参考，不直接作为原版数值基线。 |
| [tigin-backwards/oni-moono](https://github.com/tigin-backwards/oni-moono/tree/30e64a0d41d2ca07cb86fc7a8581308b41a3b95f) | README 为 All rights reserved，依赖及部分文件另有许可。替代 Unity/托管运行层，仍使用游戏 DLL，当前目标 U60；不作为 SimDLL/GPU 实现迁入。 |

上述审计不构成代码复用授权或跨版本兼容证明。第三方代码引入前逐文件审查 LICENSE/NOTICE；本项目自身发布许可证尚未选定。原版库须由使用者合法安装提供。游戏 build、ABI、库及输入哈希必须匹配。

## 开发边界

保持最小化，保留已有修改；不修改系统配置，不强推远程分支。不分发游戏二进制、私人存档、实验数据或个人凭据。私有输入放在 `local/` 或 `private/`；忽略规则只是辅助，提交前仍检查 diff。本项目独立于 Klei Entertainment。
