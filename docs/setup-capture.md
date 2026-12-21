# 一次性初始化表采集

## 用途与当前状态

没有同 build 的真实元素/病菌表时，现有空网格不能安全步进。本入口复用 GDB 断点和 `dump binary memory`，不实现库替换器、注入插件或后台录制服务。新增的七项测试均使用合成共享库。本轮经授权启动游戏、由用户新建世界，**已采到真实表**，确认实际版本 `U60-766861-SCRPAN` 并核对目标库映射；原始数据仍标记 `captured-unvalidated`，不等于完整回放输入或物理验收通过。

这是一次性游戏侧输入采集，不是日常测试。它需要启动一个新的游戏进程并由使用者触发世界初始化。GDB 会暂停进程、影响时序；不能用此运行测量性能。不会替换游戏安装文件、附加现有进程或修改系统配置。

## 采集前

先构建并执行 README 的 CTest。项目 Nix shell 提供 GDB。使用与后续离线验证相同的可信 Linux x86_64 游戏安装，核对库哈希、Steam 构建标签和来源；内部游戏 build 尚不能由 Steam ID 推断。需要正常登录的 Steam 客户端，不绕过平台检查。

可选 `nix develop path:.#capture` 提供 patchelf、OpenGL/X11、音频、zlib 和 C++ 运行库，并保留本机已配置的 `NIX_LD_LIBRARY_PATH`，仅作用于当前 shell。默认 CPU/CUDA shell 不引入这组图形库。它仍依赖本机显示服务和 GPU 驱动，不保证其他机器可直接启动。

本机 `nix-ld` 启动链会令 GDB 无法追踪动态库。可在私有目录复制主程序，**只修改副本的 ELF 解释器**，并链接回原始资产；安装中的主程序和 SimDLL 不改动。下例在项目根目录执行，副本路径必须尚不存在：

```sh
export ONI_GAME_ROOT='<包含 OxygenNotIncluded 和 UnityPlayer.so 的安装目录>'
mkdir -p local/capture-game
nix develop path:.#capture --no-update-lock-file --command bash -c '
  set -eu
  test ! -e local/capture-game/OxygenNotIncluded
  cp "$ONI_GAME_ROOT/OxygenNotIncluded" local/capture-game/OxygenNotIncluded
  patchelf --set-interpreter "$(cat "$NIX_CC/nix-support/dynamic-linker")" local/capture-game/OxygenNotIncluded
  ln -s "$ONI_GAME_ROOT/OxygenNotIncluded_Data" local/capture-game/OxygenNotIncluded_Data
  ln -s "$ONI_GAME_ROOT/UnityPlayer.so" local/capture-game/UnityPlayer.so
'
```

```sh
export ONI_GAME_PROGRAM="$PWD/local/capture-game/OxygenNotIncluded"
export ONI_SIM_LIBRARY='<同一安装的 libSimDLL.so 绝对路径>'
export ONI_SIM_SHA256='<可信安装中确认的 SHA-256>'
export ONI_BUILD_LABEL='<例如 steam:Steam构建号>'
ulimit -c 0
SteamAppId=457140 SteamGameId=457140 nix develop path:.#capture --no-update-lock-file --command cmake \
  "-DPROGRAM=$ONI_GAME_PROGRAM" "-DLIBRARY=$ONI_SIM_LIBRARY" \
  "-DEXPECTED_SHA256=$ONI_SIM_SHA256" "-DBUILD_LABEL=$ONI_BUILD_LABEL" \
  -DOUTPUT_DIR=local/setup-capture-001 -P tools/capture_setup.cmake
```

输出目录必须全新，脚本拒绝覆盖已有采集。启动命令不经 shell 拼接；如需额外游戏参数，用单个带引号的 `-DPROGRAM_ARGUMENTS=参数1;参数2`。不要把自己的存档或安装路径提交到仓库。

GDB 将观察到的 SIGPWR、SIGXCPU、SIG34–SIG38 及 SIGSEGV 交还程序自身处理，以兼容 Unity/Mono 运行时；致命退出、缺失完成标记仍使采集失败，不会当成成功。早期失败日志保留在各自私有目录，重试不覆盖它们。

启动后进入新建世界或明确选择的存档，直到模拟初始化触发。采到两张表后 GDB 自动 detach，游戏继续运行，采集命令返回；使用者再正常退出游戏。默认最多等待 600 秒，超时会判失败并可能终止被调试的进程，请勿在这次进程里进行需要保存的游玩。

采集期间不要改变语言或模组并触发游戏重启：私有副本没有部署完整的重启辅助程序，重启后的进程也不在本次断点会话内。本轮早期启动失败令游戏自身进入过模组安全模式；表指纹只描述本次实际会话，不能推广到任意模组/DLC 组合。

## 采集范围及限制

`capture_setup.gdb` 对 `SIM_Initialize`、`SIM_HandleMessage`、`SIM_HandleMessages` 设置断点，按 x86_64 SysV C 调用边界读参数。只导出以下消息的首份载荷，保持字节不变：

| 消息 | ID | 文件 |
|---|---:|---|
| Elements_CreateTable | 1108437482 | elements.bin |
| Disease_CreateTable | 825301935 | diseases.bin |

ID 按游戏使用的 SDBMLower 命名规则确定；真实运行仍须检查命中证据。单消息长度限制 4 字节至 64 MiB；批量入口仅接受单条表消息。空指针、异常长度、捕获完成前再次初始化等均不能产生成功 manifest。重复表不覆盖首份数据，其他消息只记录 id、长度和顺序，不导出任意载荷或内存。

这些长度是调用者提供的缓冲长度，可能含未使用的容量字节。此入口保持原样，不猜测记录布局、不解析指针、不恢复所有初始化调用，也不把原始表当作完整的物理回放语料。

## 检查采集结果

私有目录包含两份载荷、`capture.log`、GDB 标准输出/错误日志及 `manifest.json`。manifest 的状态只能是 `captured-unvalidated`，记录目标库和载荷 SHA-256、长度、调用者 build 标签及轨迹哈希，物理验证步数固定为零。

必须人工检查 `capture.log`：

1. 只有同一初始化会话，且有 `ONI_SETUP_COMPLETE session=1`。
2. 导出断点的 `info symbol` 结果和 `info sharedlibrary` 映射确实属于目标原版库；目标文件哈希相同并不自动证明进程加载了它。
3. 两份消息命中长度合理，build/库身份符合预期。缺失消息或 GDB 异常不算通过；错误时不生成 manifest，保留日志诊断。

脚本在成功前后复核目标库哈希并拒绝旧目录，但不用于对抗并发恶意写入。载荷与日志可能包含游戏数据或私人路径，全部留在忽略的 `local/`。取得真实文件后，再审查布局、记录内部 build，并在有超时保护的离线子进程重放；不能立即打开已知会崩溃的 PrepareGameData 路径。

## 本轮离线探索结果

采集保存在私有 `local/setup-capture-real-008/`，载荷、日志、manifest 与独立 `audit.json` 均不提交。断点日志中的库路径已解析回原安装并核对哈希；内部 build 来自本轮游戏日志，而非从 Steam ID 推断。

为核对布局，复用了 oni-sim-vanilla 固定提交的[元数据生成器](https://github.com/Salacious-Oni-Dev/oni-sim-vanilla/blob/70db4091616cc013360c5450a77c42cb711246d7/tools/gen_sim_abi.py)，只读取本机 `Assembly-CSharp.dll` 的 .NET 元数据；未引入新的 Python 子系统。外部脚本和生成头文件只保存在私有目录，没有复制进产品源码或公开 ABI 头文件。

私有 C++23 探针使用真实表，按已核实布局显式填充 4×4 真空网格：三个独立进程均读取到 SIMSAVE v15、6×6 含边界快照，完成 Start 和两次 PrepareGameData，观察到发布计数 1、0 并正常关闭。此前“表回放后仅 AllocateCells”的未填充网格仍会在 CellWrite 失败；可见表不是完整网格初始化的替代。

探针只做零时间、空区域发布，**真实物理验证步数仍为 0**，不证明真实场景正确性、长期一致性或性能。原始诊断保留在忽略的 `.cache/sim-probe/`；该流程后续已接入正式 [受限回放入口](simdll-replay.md)，并通过三个独立原版库进程验证。仍须取得完整真实初始网格及调用序列，阶段 2 未全部完成。

GDB 导出命令依据 [GNU GDB 官方说明](https://sourceware.org/gdb/current/onlinedocs/gdb.html/Dump_002fRestore-Files.html)。此实现未复制 oni-lab 源码；其代码复用许可仍待确认。

默认行为仍为两张表后停止。需要网格和首帧时，使用新增的[首帧输入模式](first-frame-inputs.md)；它延长采集窗口，但不会把输入结构检查当作原版输出比较或物理验收。
