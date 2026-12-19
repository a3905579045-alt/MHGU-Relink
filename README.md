# MHGU Relink

> **0.4.2 公开源码快照** · 本分支从单独的初始提交开始。原项目、版本来源和本次排除项见 [来源记录](docs/PROVENANCE.md)。
> 源码保留百科界面、Hub 与 Forge 支持，但不附带百科数据、任务文本表或 Forge 资源。默认构建中，百科会提示数据不可用，Hub 可按任务 ID 显示，Forge 使用默认设置或用户的模组资源。

我们即将重构 Relink，以 MHGURecomp 最新版本为基底，迁移 Rust 联机层（待定可能直接沿用上游原版）与服务端（Rust 重构的 hub-server 带有联邦功能百分百保留）；使用干净基线，不沿用 gu-native 触控逻辑，后续重新开发类似崛起风格的触控。

**Monster Hunter Generations Ultimate（Switch 1.4.0）的 PC / Android 原生重编译版，加上 Rust 联机与模拟器 Crossplay。**

游戏原本的 32 位 ARM 代码由本项目静态翻译成 C，再由同一份宿主运行时在 Vulkan 上执行；Switch 的系统服务、
NVN 图形 API、音频与媒体库都由运行时重新实现；PC/Android 均支持原生 HDR 输出。联机层用 Rust 重写，支持局域网、互联网 hub，以及和
Ryujinx / suyu 模拟器互通。

**本仓库不包含任何游戏代码、ROM、密钥、存档或 APK。** 游戏代码由玩家用自己的 `exefs` / `romfs` 在本机生成。

## 文档

| 文档 | 内容 |
|---|---|
| [docs/pc.md](docs/pc.md) | PC 版安装、控制、设置、模组、从源码构建 |
| [docs/android.md](docs/android.md) | Android 安装、游戏文件、存档导入导出、排错 |
| [docs/online.md](docs/online.md) | 局域网、hub 服务器、联邦、Ryujinx / suyu Crossplay、混合 hub |
| [docs/FEDERATION.md](docs/FEDERATION.md) | Hub 服务器联邦：配置、MHGF 协议、代理加入与 UDP 桥、限制 |
| [docs/CROSSPLAY-zh-CN.md](docs/CROSSPLAY-zh-CN.md) | Crossplay 选项与端口速查 |
| [docs/HDR.md](docs/HDR.md) | 原生 HDR 输出与 HDR 分析 |
| [docs/MODS-zh-CN.md](docs/MODS-zh-CN.md) | Android 模组导入格式与兼容范围 |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | 项目结构、构建、测试与开发约定 |
| [docs/ENCYCLOPEDIA.md](docs/ENCYCLOPEDIA.md) | 可选 MHGU 百科：查看器与本地数据的区别 |
| [docs/PROVENANCE.md](docs/PROVENANCE.md) | 两个原项目的合并来源与验证记录 |

## 目录

| 路径 | 内容 |
|---|---|
| `runtime/` | 共享 C 运行时：guest 内核/`svc`、HLE、NVN→Vulkan、音频、媒体库、设置菜单、`net/ldn.c` |
| `tools/` | 游戏翻译器（`gen.py`、`lifter.py`、`neon.py`、`nso.py`）、`build_game.py`（Android）、`build_game_windows.py`（Windows DLL） |
| `crates/mhgu-link*` | Rust 联机核心：协议、link 客户端、C FFI、hub 服务器；联机兼容目标为 MHGURecomp |
| `crates/mhgu-crossplay` | RyuLdn 客户端/服务器、suyu 房间客户端/服务器、混合 hub、C FFI |
| `crates/mhgu-hub` | 互联网 hub 服务器 + 无依赖 Web UI |
| `native/`、`android/` | Android CMake/NDK 构建与 Gradle 工程 |
| `deps/` | Android 依赖构建脚本（SDL3、shaderc、FFmpeg） |
| `updater/`、`packaging/` | PC 自动更新、Arch/Windows 打包与 systemd unit |
| `tests/` | 不需要游戏文件即可运行的测试 |

## 快速开始（PC）

```sh
# 1) Rust 库
cargo build --release -p mhgu-link-ffi -p mhgu-crossplay

# 2) 游戏代码 + 运行时（GEN=翻译产物，GAME=含 exefs/ 与 romfs/ 的目录）
make gen GAME=<dump>
make -j12 GEN=<gen> GAME=<dump> FFMPEG=system
# 产物：build/mhgugame.so（Windows：build/mhgugame.dll）、obj/gamelib.id

# 3) 把游戏库放到程序旁边，然后运行
cp build/mhgugame.so build/        # Windows：复制 build/mhgugame.dll
cd build && ./mhgu-relink <游戏目录>
```

生成游戏代码、`.so` / `.dll` / `.id` 的区别与 Windows 单独编译工具见 [docs/pc.md](docs/pc.md#生成游戏代码so--dll--id)。
Windows 首次构建会下载并编译 SDL 3.4.18（需要 MSYS2 的 `cmake` 与 `libusb`），产出随包附带的 `SDL3.dll`
（含 libusb，Switch 2 手柄可用）和 `libusb-1.0.dll`。

## 快速开始（Android）

```sh
python3 tools/build_game.py <含 exefs/ 与 romfs/ 的目录>
# 输出 <目录>/libmhgugame.so + <目录>/libmhgugame.id（arm64-v8a）
bash native/build_native.sh arm64-v8a
cd android && JAVA_HOME=/usr/lib/jvm/java-17-openjdk ./gradlew assembleRelease
```

默认 APK 需要在游戏目录中提供同版本的 `libmhgugame.so` 和 `libmhgugame.id`。本地自用构建可选择内置游戏库，手机仍需 `exefs/` 和 `romfs/`。详见 [Android 说明](docs/android.md)。

## 联机

- **局域网 / 互联网 hub**：游戏内创建或搜索本地通信房间；hub 服务器用 `target/release/mhgu-hub`。
  联机兼容目标只有 **MHGURecomp**（链路协议 v3/v4/v5）；gu-native 未跟进协议更新，不在支持列表。
  只服务 Recomp 时建议 hub 加 `-min-proto 3`。
- **模拟器 Crossplay**：无需模式开关；填 `RyuServers`/`RyuHost` 启用 Ryujinx，填 `RoomServer`/`RoomHost` 启用 suyu 房间，
  两者都填时自动共用同一集会所。详见 [docs/online.md](docs/online.md#crossplayryujinx--suyu)。
- 公共测试服务器：`114.66.25.224`（RyuLdn `30456/tcp`，suyu 房间 `24872/udp`，hub `39510/tcp+udp`）。

## 测试

```sh
make test-settings
make test-settings-locale
cargo test --workspace
```

## 许可

MIT，见 `LICENSE`；本仓库由 MEKCCK 创建并维护。项目最初合并了两个 MIT 项目：MHGURecomp（Rokk，
Copyright (c) 2026 Rokk）与 gu-native；两项目的原始版权与许可声明保留在 `THIRD_PARTY_NOTICES` 的
“MHGURecomp / gu-native (upstream)” 致谢章节。第三方组件许可见 `THIRD_PARTY_NOTICES`。运行时的内核、
IPC、NVN 对象与 Maxwell 着色器翻译派生自 LAS Recomp（MIT）；Android 另含 volk、libadrenotools、bcdec 等，
各自保留许可。`xxgu-gateway/` 为独立的 GPL 项目，见[网关说明](xxgu-gateway/README.md)。

### 上游 Android 主线的许可证

本项目的 Android 主干基于 `gu-native` 0.1.5 的 MIT 快照。上游从 0.1.7 起把项目改为
**All rights reserved**：禁止再分发源码或成品，禁止发布修改版，商业使用也需书面许可。

我们明确谴责这种在 MIT 下接收社区协作、被下游合并之后，又把后续版本锁成禁止分发的专有许可的做法。
它破坏了开源协作的可预期性，也让下游无法继续基于新版本工作。因此本项目只基于 0.1.5/0.1.6 的 MIT
快照，不采用 0.1.7 及以后的代码；本仓库新增代码继续使用 MIT。详细来源记录见
[docs/PROVENANCE.md](docs/PROVENANCE.md)。
