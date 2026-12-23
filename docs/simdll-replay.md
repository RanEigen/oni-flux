# 受限离线回放与数据发布

## 已实现的范围

`oni-sim-replay` 将上轮私有探针的流程接入 C++23/CMake。下文介绍默认模式的固定案例：真实元素/病菌表、4×4 合成真空网格、种子 12345、零时间和空活动区域。另有[首帧离线观测模式](first-frame-inputs.md#离线首帧观测)，仅接受通过完整性与指纹检查的六条已知调用。

调用顺序：Initialize → 两张表 → InitializeFromCells → 两次 BeginSave/EndSave → Start → 一个空 NewGameFrame → 两次 PrepareGameData → Shutdown。原有 `oni-sim-init` 仍只初始化、分配并关闭。

只在 Start **之前**读取快照，避免与运行中的原生线程并发保存。两份快照必须逐字节一致；否则报告首个变化字节的偏移并失败。检查 SIMSAVE v15、6×6 含边界尺寸、原点及固定长度；PrepareGameData 仅读取已核实的 `numFramesProcessed` 前缀，要求观察值为 `[1,0]`。

## ABI 与构建

默认构建不需要游戏头文件，测试只使用自有合成 ABI。真实目标必须显式提供从同 build 程序集生成、已核对来源的**私有**元数据头：

```sh
export ONI_ABI_HEADER="$PWD/local/setup-capture-real-008/sim_abi.h"
nix develop path:. --no-update-lock-file --command cmake -S . -B build-replay -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=OFF "-DONI_SIM_ABI_HEADER=$ONI_ABI_HEADER"
nix develop path:. --no-update-lock-file --command cmake --build build-replay
```

`abi_check.cpp` 编译校验所用结构尺寸、字段偏移及六个消息 ID；布局不匹配时不能生成目标。CMake 将头文件 SHA-256 编入程序，头文件变化会触发重新配置。头文件、构建缓存及二进制都不提交；源码没有导入完整游戏 ABI 定义。

此检查验证本案例使用的 wire profile，不证明全部原生函数签名、回调载荷或游戏接口都兼容。请勿把 `sim-replay-test` 的合成 ABI 当作真实元数据证据。

## 运行

从已核对的采集 manifest/audit 取得库、表和 ABI 的预期哈希，设置 `ONI_SIM_LIBRARY`、`ONI_SIM_SHA256`、`ONI_ELEMENTS_SHA256`、`ONI_DISEASES_SHA256`、`ONI_ABI_SHA256`，以及对应的 `ONI_BUILD_LABEL`。表目录与 ABI 必须属于同一已核实 build；Steam ID 不等于内部游戏 build。

```sh
export ONI_CAPTURE_DIR="$PWD/local/setup-capture-real-008"
mkdir -p local/replay
ulimit -c 0
nix develop path:. --no-update-lock-file --command timeout 15s ./build-replay/oni-sim-replay \
  --library "$ONI_SIM_LIBRARY" --expected-sha256 "$ONI_SIM_SHA256" \
  --elements "$ONI_CAPTURE_DIR/elements.bin" --elements-sha256 "$ONI_ELEMENTS_SHA256" \
  --diseases "$ONI_CAPTURE_DIR/diseases.bin" --diseases-sha256 "$ONI_DISEASES_SHA256" \
  --abi-sha256 "$ONI_ABI_SHA256" --build "$ONI_BUILD_LABEL" \
  --report local/replay/run-1.json > local/replay/native-1.log 2>&1
```

参数、指纹、表计数和真空元素检查在加载库前完成；库还须符合 ELF ABI，所用导出必须来自它自身。两份表各限制 64 MiB。表仍作为可信游戏录制输入回放，哈希不证明来源或任意恶意载荷安全。不会覆盖已有报告。

正常验证错误退出 2。**退出 0、完整 JSON 报告及 `status=publication-verified` 必须同时成立**；原库可能自行终止进程，不能只看退出码。超时、信号、缺少报告均算失败。日志仅留在私有目录，无需启动游戏或 Steam。

## 报告与验收边界

报告记录库/两张表/生成网格/帧/可见性/ABI 头/wire profile/快照的指纹，编译器、程序版本、静态快照一致性及发布计数。`build_label` 由调用者提供。默认 CTest 合计 41 项，其中受限回放 16 项，覆盖 ABI 编译拒绝、输入指纹、截断/异常表、快照错误或变化、空更新、异常计数、回调、资源关闭与报告覆盖保护。

本机对已采集的 `U60-766861-SCRPAN` 原版库运行三个独立进程，全部通过，三个完整报告一致；每个进程两份静态快照也逐字节一致。记录保存在忽略的 `local/formal-replay-001/`，没有修改安装或系统配置。

所有报告固定 `physics_steps_verified=0`、`events_verified=false`。没有比较发布数组的温度、质量等字段，也没有运行真实场景的物理时间或建立长期一致性。阶段 2 尚未完成；下一步须取得完整真实初始网格、初始化顺序和帧输入，先验证一帧真实回放，再推进 1,000 步三次重复及字段/事件首差异定位。
