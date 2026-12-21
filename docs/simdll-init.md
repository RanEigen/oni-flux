# 原版 SimDLL 离线初始化

## 已实现的边界

`oni-sim-init` 是 x86_64 Linux 上的独立 C++23 程序，不启动游戏、不替换游戏文件。调用顺序仅为：

1. 检查输入是 little-endian ELF64/x86_64 动态库，用 OpenSSL 验证调用者指定的 SHA-256。
2. 以 `RTLD_NOW | RTLD_LOCAL` 加载，确认六个 C 导出来自所选库本身，而不是依赖库。
3. 调用 `SIM_Initialize`，注册只统计次数、不读取未知载荷的回调。
4. 通过 `SIM_HandleMessages` 提交一次 `AllocateCells`：内区 4×4，两个标志均为零。仅检查返回指针非空，不猜测或解引用 `GameDataUpdate` 布局。
5. 在 RAII 生命周期末调用 `SIM_Shutdown`；验证没有回调及库文件变化后，新建 JSON 报告。已有报告不覆盖。

**这不是物理步进、快照比较或兼容性验收。** `SIM_HandleMessage`、`SIM_BeginSave` 和 `SIM_EndSave` 当前只解析地址，不调用。报告明确包含 `snapshot_verified=false`、`prepare_game_data_calls=0` 和 `physics_steps_verified=0`。

## 构建与日常测试

```sh
nix develop path:. --no-update-lock-file --command cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
nix develop path:. --no-update-lock-file --command cmake --build build
nix develop path:. --no-update-lock-file --command ctest --test-dir build --output-on-failure
```

加载器的 8 项测试只加载本项目编译的合成 ABI fixture，不依赖游戏或 GPU。它们检查生命周期顺序、10 字节分配消息、错误输入、缺失符号、回调、空返回值和文件覆盖保护。另有 7 项 GDB 采集入口测试，默认 CTest 合计 15 项。fixture 绝不代表原版物理行为。

## 私有原版库验证

使用自己合法安装、已核实来源的 Linux 库。关闭游戏及 Steam 更新；首次指纹应由可信安装确认，不要仅因某文件能加载就称其为原版。程序限制库文件为 128 MiB 以内，不支持 Windows PE 或其他 CPU 架构。

```sh
export ONI_SIM_LIBRARY='<可信安装中的 libSimDLL.so 绝对路径>'
export ONI_SIM_SHA256='<已确认的 64 位 SHA-256>'
export ONI_BUILD_LABEL='<例如 steam:Steam构建号>'
mkdir -p local/sim-init
ulimit -c 0
nix develop path:. --no-update-lock-file --command timeout 15s \
  ./build/oni-sim-init --library "$ONI_SIM_LIBRARY" \
  --expected-sha256 "$ONI_SIM_SHA256" --build "$ONI_BUILD_LABEL" \
  --report local/sim-init/run-1.json > local/sim-init/native-1.log 2>&1
```

三个独立进程应使用不同报告文件名。退出码 0 只表示初始化验收成功，2 表示参数、指纹、ABI、加载或初始化错误；`timeout` 的 124、信号或崩溃均是失败，不是跳过。必须保留超时限制，原生代码错误无法由 C++ 异常可靠拦截。日志可能含本机信息，仅存私有目录。

`--build` 是调用者提供的标签，程序不会从符号表推断游戏内部版本。Steam build ID 与 ONI 内部 build 不等价。哈希校验固定输入文件身份，不证明来源或整个 ABI 正确；前后复核也不能为不可信目录提供并发写入安全保证。报告不含绝对库路径，记录库及分配输入哈希、编译器、ABI profile 与 loader 版本。实验文件不提交。

## 本机结果与未完成项

本次对 Steam 构建标签 `steam:27244950` 的本机 Linux 库运行三个独立进程，初始化、分配、关闭均成功；报告保存在忽略的 `local/sim-init/`。未替换或修改安装文件。

对缺少真实元素/病菌表的空网格作隔离探测时：

- `Start` 返回非空指针，但随后 `PrepareGameData` 在原库 `UpdateLiquidPropertyTexture` / `CopySimDataToGame` 路径崩溃。
- `SIM_BeginSave` 在原库 `CellWrite` 路径崩溃。

这些观察不证明原版有缺陷，反映初始化上下文不完整，不能继续用这个输入作步进或快照验收。探测代码与诊断仅留在忽略的 `.cache/sim-probe/`，默认加载器不包含这些调用。

首次初始化验证时用户尚无录制资料。后续经授权的一次性采集已取得真实 `Elements_CreateTable`、`Disease_CreateTable` 及其先后顺序，并确认本机 build 和结构布局；仍缺完整真实初始网格和帧输入。不能手造物性表后将合成测试作为真实物理通过，也不能仅凭返回指针声称内部 `UpdateData` 已执行。

采集入口、实际结果及私有探索性快照/发布验证见 [初始化表采集](setup-capture.md)。正式加载器默认行为保持不变，仍不回放表、读取快照或调用 PrepareGameData；这些能力尚待接入可维护的原生入口。

## 参考及复用审计

- [oni-lab 固定提交的初始化工具](https://github.com/RanEigen/oni-lab/blob/51515e9bfc9b11b2b316e8fa46083add39312369/oni_reference_init.cpp)、[空网格验证说明](https://github.com/RanEigen/oni-lab/blob/51515e9bfc9b11b2b316e8fa46083add39312369/env01/README.md)：审查了接口及限制；根目录未见复用许可，本轮没有复制源码。其 Rust reference profile 的假设不能直接视为本机原版 ABI 已完整验证。
- [oni-sim-vanilla 接口文档](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/docs/INTERFACE.md)、[离线驱动说明](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/driver/src/simhost.h)：MPL-2.0，作为协议资料阅读，未复制实现；上游也是要求真实录制表，而非手造物性表。

当前只独立实现这个必要的加载入口。oni-lab 的存档解析、差分格式仍为后续优先复用对象，不重复开发其完整工具链；代码引入仍须确认授权。
