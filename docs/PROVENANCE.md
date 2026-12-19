# MHGU Relink：来源与合并记录

## 0.4.2 公开源码（2026-12-19）

这份快照以 `a3905579045-alt/MHGU-Relink` 的 `f2420f0` 和本地 0.4.2 改动为基础，含本轮新增源码、测试与 SGSR 2 的许可。下文的合并、测试和版本记录来自原开发树，提交号用于追溯来源，不是本分支的父提交。原项目与各组件的署名、许可继续保留。

- 不包含游戏转储、生成的游戏代码、游戏库、APK、存档、签名材料、Hub 私有配置或本地构建目录。
- `MHGU-CraftWheel` 参考树未参与当前构建，且包含游戏提取素材，故不附带。两版 Forge 资源包只留清单与校验值，不附带 `romfs`；宿主的插件接口和用户模组加载逻辑保留。
- 不附带从第三方 APK 整理的百科数据头与 Hub 任务表。没有这些文件也能构建，详见[百科](ENCYCLOPEDIA.md)和[联机](online.md)。
- SDL3、shaderc 及其依赖和 Opus 的压缩包由已有构建脚本按需获取。Windows 的导入库由对应的运行时构建生成。Android 云存档 JAR 的校验值见 [SHA256SUMS.txt](../android/app/libs/SHA256SUMS.txt)。Gradle Wrapper 与所用发行版均为 8.12。

## 原开发树

本仓库（MHGU Relink）由 MEKCCK 创建并维护：最初把两个有历史的项目合并，并在合并后的树上继续开发 PC/Android 运行时与 Rust 联机层。

| 原项目 | 版本 | 合并角色 |
|---|---|---|
| MHGURecomp | `master` @ `d04f739`（2026-11-03，371 个提交；morerokk 上游快照，MEKCCK fork） | git 历史根；PC 构建（Makefile）、`updater/`、`tests/`、`extras/`、`third_party` 源码包 |
| gu-native | `main` @ `a62b1c6`（2026-11-02，13 个提交） | Android 主干：触摸/Android 特性、`android/`、`native/`、Android 字体与许可 |

## 合并方式

1. **运行时合并**：以 `gu-native` 为 ours、`MHGURecomp` 为共同祖先，逐文件合并，保留双方的特性：
   - Android：触摸控制、haptics、padmap、gamelib_lse、perfstats、DLC、FSR 4、低端/Toaster 模式、
     Adreno/PowerVR 处理、GPU 驱动、Wi-Fi 组播锁与逐网卡搜索。
   - PC：engine modules、hatestep、ShareUrgentCredit、SaveLocation、menu_chord、
     cheats_add/cheats_rescan、VK_EXT_depth_bias_control、romfs 大小写检查、CJK 字体合并、
     overlay_wants_text / 纹理描述符耗尽重试。
2. **配置**：`Config` 取双方字段的并集；`CONFIG_DEFAULT_VALUES` 按最终字段顺序重写；Android 与 PC 的
   `ui_request_import` 语义按平台分开（Android：金手指/模组/DLC；PC：游戏文件/游戏目录等）。
3. **联机**：`runtime/net/ldn.c` 的传输层全部改为 Rust（`mhgu-link-ffi`）：主机/加入/中继、UDP/TCP 链路、
   轮询、踢人与 NetworkInfo 广播。C 侧只保留 `nn::ldn` 的 HLE 状态、局域网扫描和 hub 列表控制协议。
4. **Crossplay**：`crates/mhgu-crossplay` 由上游 suyu/MHGURecomp 0.15 的 RyuLdn / suyu 房间 / 混合 hub
   移植为 Rust；C 侧按同一状态机接入，不再保留这些 C 模块。
5. **构建**：PC 使用根目录 `Makefile`；Android 使用 `native/build_native.sh` + `android/` Gradle 工程，
   两边的 Rust 静态库都在构建时交叉编译并链接。

## 上游 Android 主线的许可证变更

本仓库的 Android 主干来自 `gu-native` 0.1.5 的 MIT 快照（上游快照的 `LICENSE` 版权为 Rokk；本分支根 `LICENSE` 已改为 MEKCCK，原始声明保留在 `THIRD_PARTY_NOTICES`）。上游在 0.1.7 把项目改成
“All rights reserved”：禁止再分发源码或成品，禁止发布修改版，商业使用也需书面许可；0.1.6 及以前仍为 MIT。

我们不认同、并明确谴责这种做法：项目在 MIT 下接收社区协作、被下游合并之后，单方面把后续版本锁成禁止分发的
专有许可，会破坏开源协作的可预期性，也让下游无法继续基于新版本工作。许可条款可以改，但不该把已经形成的协作
当成单向通道。

因此本项目的立场是：

- 只基于 0.1.5/0.1.6 的 MIT 快照合并，不采用 0.1.7 及以后的代码；
- 本仓库自己的新增代码继续使用 MIT；
- 不接受把 0.1.7+ 代码搬进来的提交，也不接受去掉来源/署名的搬运；
- 欢迎基于证据的来源讨论，但不接受人身攻击或无证据的指控。

## 上游同步（0.20.1，协议 v4）

- 基线：`ce7f8e9`（0.17.6 开发中的 `Update README.md`，即本仓库上次同步点）→ `330f968`（0.20.1），共 130 个提交。
- 协议：链路协议 4（与 3 互通）——`HUBS4`、`FIND`、`PRESENCE`/`FRIENDS`、集会所代码、链接池；Rust 侧落在
  `crates/mhgu-protocol`、`mhgu-hub`、`mhgu-link`、`mhgu-link-ffi`，C 侧落在 `runtime/net/ldn.c` 与设置菜单。
- 修复：按上游补丁逐文件三方合并（base `0.17.5`），新增上游的 `partsync.c`、`shellstep.c`、`plcarry.c`、
  `equipcheck.c`、`emturn.c`；`tools/gen.py` 增加对应 patch 入口，需重新 `make gen`。
- 未采用：JIT（`fe2d11a`/`6b048fa`）、Android 双屏、存档备份、窗口位置/更新器、韩语字体等纯新功能；
  各向异性过滤选项（本仓库没有该设置，纹理沿用游戏自身的 maxAniso）。

## 上游同步（0.20.2–0.20.5 增量，2026-11-28）

- 基线：`330f968`（0.20.1）→ `871f161`（0.20.5 开发线），共 36 个提交。早先手工同步过的 HP 预设、贯通弹年龄、双屏、二名、退出码、RADV、未知武器红 X 等保持原实现。
- 新增移植：纹理槽位丢失修复（`4ebb274`）、HDR 直出窗口（`db64bda`）、HDR 管线预构建（`ed23c2a`）、Windows 混合显卡（`18642ba`）、安卓音频/摇杆延迟（`871f161`）、鼠标/触屏修复（`aa88f6d`）、安卓无障碍焦点（`732c4b9`）、Android HDR 默认关闭 UnclampedScene（`e204ec2`）、高帧率怪物攻击判定（`fb4ce81`/`0c3be75`）、行走瞄准鼠标控制（`036cf6c`/`ea7c736`）、Windows SDL3 + libusb（`f3517a9`）、HP 范围（`125f6e3`）与设置测试（`fd62284`）。
- 当时暂缓：SGSR 2 上采样器（`9dfd566` 系列）及其 Android 构建链，已在 Relink 0.4.2 补入。上游 `server/` Go README、被回退的双屏提交和纯注释改动不适用。

## 上游功能移植（0.22.2）

对比 `morerokk/MHGURecomp` 上次记录的 `871f161` 与 [0.22.2](https://github.com/morerokk/MHGURecomp/releases/tag/0.22.2)
（2026-12-11，`7f9fcd6`，MIT）。这是按功能移植，不是替换运行时或合并整个分支。前四项是 `0.22.2` 发布公告的全部变更；其余是此前版本的选取项。

| 功能与来源 | Relink 实现与接线 |
|---|---|
| 摇杆镜头平滑 `7f9fcd6` | `runtime/hle/mousecam.c` 对狩猎镜头的摇杆增量处理；`camera_controls.h` 提供角度运算。`[Controls] StickCameraSmoothing` 默认开启，保存即生效。 |
| Android 交换上下屏 `f71921a` | `DualScreen.java` 管窗口和触控，`second_display_swap_android.c` 管第二块游戏渲染 surface 的引用，Vulkan 设备只在选 surface 时接入。`[Dual Screen] SwapScreens` 默认关闭，需要开启第二屏幕。先预览 15 秒，确认才写入 INI；超时由窗口线程回退，不依赖画面能否继续绘制。 |
| 村任务资格 `6392e0f` | `runtime/hle/villagehub.c` 按任务原属柜台判断资格并尊重解锁、分类生成和异步加载；不改联机协议。 |
| FSR 结算背景 `c4bf226` | `runtime/nvn/vulkan/fsr.c` 不再覆盖游戏自己的结算截图，去掉只服务该覆盖的纹理标记。 |
| 控制 `56a3b60` / `1eb0692` / `78fb362` | `stick_filter.h` 只处理实体手柄，各摇杆默认 39%；镜头键通过现有 `actions.c` / `input_view.c` 接入，默认未绑定；猎猫修正在 `input_view_weapon_held`，只对 R 动作和冲刺分绑时生效。 |
| PC 下屏窗口 `3876307` | `runtime/nvn/vulkan/second_display_desktop.c` 复用下屏面板，单显示器也能用，窗口缩放保持比例。`[Dual Screen] BottomWindowed` 默认关闭，需要开启第二屏幕。不保存窗口位置。 |
| Vulkan 兼容/FSR `eba0be8` / `d397eab` / `4447799` / `55db2e9` | `runtime/nvn/vulkan/compat.h` 选择已有 Vulkan 回退路径；FSR 3.1 精度和透明层归渲染层。默认不开兼容模式，保留 Relink 自有 FSR 4 路径。 |
| 震动/截图/驱动保护 `4520018` / `77c0cb3` / `82722fd` / `e8fb443` | `rumble_timeout.h` 处理震动超时；截图提示由 PNG 写入线程通知现有覆盖层；Android 驱动试用只计 120 个成功提交显示的游戏帧，不计加载屏。 |

新选项复用 `config.c`、`config_store.c` 和 `settings_panel.cpp`。撤掉某项时，解除对应运行时调用和设置项即可，不需改其他功能的状态或存档格式。保留已有的 MHXX 风格双屏、Android 触控和自定义 GPU 驱动、Rust Hub/Link/联邦、按代码搜索置顶、好友列表、Forge、云存档和存档目录；没有恢复旧道具轮盘。

在 0.22.2 这次移植中暂缓、后续由 Relink 0.4.1 补入的功能：**输入**的每窗口手柄选择、独立/冲刺收刀和 `R+X+A`；**联机**的自动导航入厅、好友邀请/勿扰/隐身及实验性自动踢人；Discord 怪物/地图名称，以及其他高帧率动作和着色器缓存改动。联机功能需单独适配现有 Rust 链路与联邦；不能用上游 Go 服务端覆盖 Relink。

本轮验证：Windows x64 和 Android arm64-v8a 运行时已构建，Android Java 编译和 20 个 JVM 回归用例通过。Windows 用隔离存档进入任务 101，验证镜头键、关闭摇杆平滑、下屏窗口缩放、Vulkan 兼容模式下 FSR 3.1 FP32 实际升频及截图写入；另在任务 206 的报酬页确认原版结算背景显示。最终 Windows 构建重复跑通任务 101 和 206；较早的一次隐藏窗口回归曾遇到 Vulkan 交换链过期，最终两次没有复现，未给出根因。换屏配置的保留、撤销和超时回退，以及猎猫瞄准计时走了宿主回归。任务资格通过 GU 1.4.0 代码核对和 hook 桩测，尚未做两端联机复测；Android 换屏、热拔插、后台恢复和自定义驱动未做真机验收。

## 旧版 MOD 兼容补齐（0.21.0–0.21.8）

参考 [MHGURecomp 发布记录](https://github.com/morerokk/MHGURecomp/releases) 和 MIT 源码，分别接入 Relink 现有的模组、存档、输入和渲染路径，不替换整块运行时。

| 功能与上游提交 | Relink 模块 |
| --- | --- |
| 分组 Partial ARC 与避免重复载入插件 `c0b3079` | `romfs_partial.*`；和现有旧布局合并共用 ARC 写入器。 |
| 记住旧布局 ARC 分类 `7920f93` | `arc_check_cache.*`；合并产物另以 `arc_file_key.h` 检查源文件，关掉分类缓存也能在源文件变化后重建。 |
| Forge 设置存档 `RenameFile` `931a691` | `services/save_rename.h`；保留原有存档日志，发布新名成功后才删除旧名。 |
| Forge 菜单改键 `c65aefe` | `forge_menu_key.h`；复用 INI 和设置草稿，保存后生效。 |
| 解释态 Hook 路由 `f8d96a1` / `9feec74` | `interp_hooks.h`；解释器及两套 JIT emitter，保留 Relink 现有村任务异步防护。 |
| 金手指覆盖提示 `c797afe` / `b7bdb71` | `cheat_overlap.h`；只告警，不动执行顺序。 |
| NVN 命令缓冲额外内存 `1b3f414` | `nvn/cmd_overflow.*`；游戏回调优先，额外内存有限，Vulkan 回放共用命令地址解析。 |

各模块的 Make/CMake 开关和兼容范围见 [模组文档](MODS-zh-CN.md#开发者独立关闭模块)。本轮通过合成 ARC、存档 IPC、x64 解释器/JIT、金手指、NVN 录制及 Forge 设置面板回归。Windows x64 用隔离目录启动，确认改键后的实际 Forge 菜单能开关；Android arm64-v8a 默认版和七项全关闭版均链接通过。未验证 Android 真机或第三方整包。

## Relink 0.4.1 上游同步（2026-12-18）

对照 `morerokk/MHGURecomp` 从 `7f9fcd6`（0.22.2）到 `2ba0a5a`（0.23.0 之后）的 42 个提交，按功能适配。保留 Relink 的触控、双屏、FSR、旧 MOD、语音和存档逻辑；不引入上游服务端或替换默认服务器。

- 运行时：`dispatch.c` 和 `interp_jit.h` 的索引与缓存、NEON 指令、Forge 内存提示、键盘及电影解码。ARC 继续使用本地文件变更标记；Android 通过现有 Volk 加载 Vulkan 入口。
- 操作及显示：手柄选择、收刀与组合键、平滑 VSync、最小化恢复、GPU 故障日志和着色器缓存校验。高帧率攻击、碰撞和怪物动作修正落在 `runtime/hle/`，弩炮与甩尾修正需要用当前 `tools/gen.py` 重新生成游戏代码。
- 联机：自动入厅、好友状态与邀请、Discord 名称、可选踢人及 `modlist` 接入现有 C HLE 和 Rust Link/Hub。协议 v5 兼容范围和联邦限制见 [联机说明](online.md)。
- Android：`tools/build_game.py` 和运行时使用同一 GameLib ID。默认构建不含游戏库；[本地打包](android.md)仅用于玩家自己的副本。

## Relink 0.4.2 上游同步（2026-12-19）

对照 `morerokk/MHGURecomp` 标签 `0.23.1`（`ac914fc`），补齐 0.4.1 核对表中的差异。按功能移植，并非替换整个上游仓库。

- 输入与诊断：`ac914fc` 的盾斧输入窗口和 `990f176` / `45caebe` 的返回检查需要重新生成游戏代码；另接入解释器退出轨迹、限帧与音频优化、连续入箱和菜单改键自动启用。
- 渲染：接入 `9dfd566` 系列的 SGSR 2，使用 Relink 现有的运动向量和 HUD 分离路径，保留 FSR 3.1 / FSR 4。Qualcomm 着色器和许可在 `third_party/sgsr2/`。补入 4K HUD、RADV、shaderInt64 和 Steam Deck（`b102145`）适配。
- 平台：Linux 和 Android 共用 `runtime/platform/linux_guest.inc`，Android 默认使用 mprotect，避免在不支持的系统上直接调用 userfaultfd。桌面另有 Steam Input 和 x86-64-v2 / -O2 调整。
- 联机：日志补入毫秒时间戳与断线诊断。发送缓冲及联邦名称列表适配到原 Rust Link 和 Hub，未引入上游 Go 服务端。旧 Hub 兼容行为见 [联机说明](online.md)。
- Relink 本地修正：Android 选目录和原生启动时预检 `exefs/sdk`。检查文件头及分段范围，不替代实际加载，也不提供游戏数据。

## 验证

合并后通过：

- `make test-settings`、`make test-settings-locale`
- `cargo test --workspace`（协议、link、hub、crossplay、RyuLdn/房间服务器）
- PC 构建与启动、Android arm64 交叉编译
- Crossplay：RyuLdn 客户端/服务器、suyu 房间双进程、混合 hub 端到端测试

## 版本与命名

自 **0.2.0** 起，本项目使用自己的版本序列（`VERSION`、Android `versionName`/`versionCode`、
Arch `pkgver`），不再跟随 MHGURecomp 或 gu-native 的 0.1.x 编号。产品标识同时统一为仓库名：

- Android：`com.mhgu.relink`（旧安装 `com.mhgu.recomp` 不能覆盖升级）；
- PC：可执行文件/Arch 包/启动器 `mhgu-relink`、更新器 `mhgu-relink-updater`；
- 兼容保留：数据目录 `MHGURecomp` 与设置文件 `mhgurecomp.ini` 不改名，已有存档和设置继续有效。
