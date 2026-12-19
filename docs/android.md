# MHGU Relink：Android 版

Monster Hunter Generations Ultimate（Switch 1.4.0）的 Android 原生重编译版。与 PC 版共用 `runtime/`，
支持触屏、手柄、局域网 / 互联网联机，以及 Ryujinx / suyu Crossplay。

**默认 APK 不包含游戏代码。** 游戏代码由玩家用自己的 `exefs` / `romfs` 在 PC 上生成。

## 需要什么

- Android 9 或更新（9 为实验性），64 位 ARM，Vulkan 1.2；近几年中高端设备即可
- 设备上约 13 GB 空闲空间
- 一台 Windows / Linux PC 用于生成游戏代码
- 自己拥有且已更新到 1.4.0 的游戏文件

低端设备可在设置里打开 **低端模式**：3D 分辨率 40%、30 FPS，再按需调整。

## 第一步：准备游戏文件

需要 `exefs/` 和 `romfs/`，且已包含 1.4.0 更新。放在同一个文件夹：

```text
MHGU/
├─ exefs/
│  ├─ main
│  ├─ main.npdm
│  ├─ rtld
│  ├─ sdk
│  └─ subsdk0
└─ romfs/
   ├─ nativeNX/
   └─ ...（约 35,531 个文件）
```

如果游戏在 Ryujinx 里：确认已应用 1.4.0 更新，右键游戏 → **Extract Data**，分别导出 **ExeFS** 和
**RomFS** 到同一个空文件夹。本项目不提供游戏文件、密钥，也不说明如何从主机 dump。

## 第二步：生成游戏代码

```sh
python3 tools/build_game.py /path/to/MHGU
```

脚本会读取你自己的文件，把 `exefs` 翻译并编译成 ARM64 的 `libmhgugame.so` 和 `libmhgugame.id`，放回同一
文件夹。默认 APK 不内置这两个文件，首次启动时会从你选择的游戏文件夹加载。首次运行会下载 Android NDK r27（约 1.8 GB，缓存在 `~/.mhgu-tool`）；可用 `--ndk <路径>` 指定已有 NDK。
生成过程约几分钟，完成后不要分享这两个文件。

### 可选：本地自用 APK 内置游戏库

先按项目流程编好 Android 运行库。在仓库外建一个专用目录，仅放 `arm64-v8a/libmhgugame.so` 和根目录下的 `libmhgugame.id`，不要放入原始游戏数据或签名文件。进入 `android/`，执行：

```sh
./gradlew -PlocalGameCode=/absolute/path/to/local-lib :app:assembleRelease
```

Windows 使用 `gradlew.bat`。ID 必须与 `app/src/main/assets/gamelib_id.txt` 一致。此选项仅用于 arm64-v8a 真机版；省略时仍按默认方式打包。内置游戏库优先于旧安装保留的库，不要分发内置版 APK。

## 第三步：安装 APK

1. 把整个 `MHGU/` 文件夹复制到手机（数据线、SD 卡均可），**不要**放进 `Android/data`。
2. 安装 APK。首次需要允许浏览器/文件管理器安装应用。
3. 打开 **MHGU Relink**，点 **Give permission and choose folder**，允许文件访问。
4. 选择直接包含 `exefs/` 和 `romfs/` 的父目录（例如 `data/`），点 **Use this folder**。默认版还需同目录下的 `libmhgugame.so` 和 `libmhgugame.id`；内置版不需要。
5. 校验通过后游戏启动。

游戏只读取该文件夹；存档、设置、日志默认在 `Android/data/com.mhgu.relink/files`。换游戏文件夹：
齿轮 → **Menu Options** → **Game folder**。

## 应用文件文件夹

`Android/data` 在 Android 11 及以后无法用手机上的文件管理器打开，所以应用可以把**自己的文件**（设置
`mhgurecomp.ini`、存档、模组、金手指、截图、`log.txt`）放到你选择的文件夹里：

- 首次启动（以及重装后，重装会忘记这个选择）会询问文件放在哪里；也可以稍后在
  齿轮 → **Menu Options** → **Files folder** 里选择。重装后再次选择以前用过的文件夹即可继续使用其中的文件。
- 选择后应用会把文件复制过去（已存在的文件保留；如果那里的文件比应用里的旧，例如在另一个文件夹玩过之后
  切回来，会先询问是否替换，被替换的文件保留为 `.bak`），在 `files-folder.txt`（应用自己的文件夹中）记下
  路径，然后关闭；重新打开即可。游戏文件（`data/`）不会被复制，仍在原位置使用；着色器缓存会重新生成。
- 应用需要 Android 的“所有文件访问权限”才能读写该文件夹；选择时系统会请求它。此功能需要 Android 11
  或更新；Android 10 及更早仍使用应用自己的文件夹。
- **Use the app's folder** 把文件复制回应用自己的文件夹，并关闭应用；所选文件夹中的文件保持原样。
- 如果所选文件夹在启动时不可用（权限关闭、文件夹被移动或删除、U 盘/SD 卡不在），启动时会说明，并让你
  重新选择或本次使用应用自己的文件夹；如果它已永久消失，可在同一设置页忘记它。
- `log.txt` 会写在该文件夹里；**Share log** 也从那里读取。

## 存档

### 导入

1. 找到存档文件 `system`（Ryujinx：右键游戏 → Open User Save Directory；yuzu：Open Save Data Location）。
2. 复制到手机（如下载目录）。
3. 游戏内：齿轮 → **Menu Options** → **Import save**，选择该文件。游戏会重启；旧存档备份在
   `Android/data/com.mhgu.relink/files/MHGURecomp/save_backups`（如果选了应用文件文件夹，则在其中的
   `MHGURecomp/save_backups`）。

### 导出

1. 游戏内存档后，齿轮 → **Menu Options** → **Export save**，选择目标文件夹。
2. 生成 `MHGU_save_.../`，包含 `system` 与 `system_backup`。
3. 把这几个文件复制到 Ryujinx / yuzu 的用户存档目录。

## 联机

- **局域网 / hub**：游戏内本地通信创建/搜索房间；与 PC 版同一套协议。
- **Crossplay**：齿轮 → **Network**，自动按已填地址启用：
  - 填 `RyuServers` 连 RyuLdn 服务器
  - 填 `RoomServer` 连 suyu 房间
  - 两者都填时自动共用同一集会所，不需要选择模式
- 公共测试服务器：RyuLdn `114.66.25.224:30456`，suyu 房间 `114.66.25.224:24872`，hub `114.66.25.224:39510`。
- 所有人游戏版本必须是 1.4.0；密码短语/房间密码要一致。

详见 [online.md](online.md)。

## 手柄与触屏

触屏提供移动、镜头、锁怪、道具、攻击、闪避等布局；设置里可改透明度、大小、震动和自定义布局。
蓝牙/USB 手柄通常直接可用，多手柄时按一下想用的那个。三星设备可用 adb 安装以获得 Game Booster：

```sh
adb install -r -i com.mhgu.relink MHGU-0.2.0.apk
```

手柄的左右摇杆死区和「摇杆镜头平滑」都在 **操作 → 手柄**。死区不改变触屏摇杆的输入；镜头平滑开关按游戏镜头生效，回正仍保留缓动。

`[Performance] VSync`：`On` 为低延迟，`Smooth` 按顺序显示每帧，在帧率与刷新率相同时更平稳，但可能增加一帧延迟。`Off` 可降低延迟，但可能撕裂。

## 时序升频

升频默认关闭。若要试用 SGSR 2，先在图形设置中开启 **FSR**，再将 **升频器** 从 **FSR 3.1** 改为 **SGSR 2**，保存并重启。启用 HDR 或低端模式时此选项不可用。

## 双屏掌机

1. 接好能被 Android 识别的第二屏，在 **画面与音频 → 窗口与画面** 启用「第二屏幕」。
2. 如果附加屏位于上方，再开启「交换上下屏」并保存：游戏画面移到第二屏，设备主屏显示下屏面板，触控跟随画面。15 秒内点「保留换屏」才写入设置；点「恢复原布局」或不确认就会自动恢复。普通双屏布局保持关闭即可。

遇到 Vulkan 设备丢失时，可先试 **画面与音频 → 粒子特效 → Vulkan 兼容模式**，保存并重启。与自定义驱动的组合需按设备实际测试。

## 超宽屏 / 带鱼屏

设置 → 图形与音频 → **画面比例**：

- **自动**：跟随手机实际屏幕比例，推荐给 21:9、21:10 等带鱼屏
- 也可选 21:9、64:27、43:18 等预设；选错会按该比例显示，可能留黑边
- **HUD 位置**：中央 16:9、21:9、32:9 或 **Edges**；带鱼屏通常选 **Edges** 让 HUD 贴近两侧
- 保存后重启游戏生效

Android 的屏幕比例由系统报告，部分机型会把状态栏/挖孔区域算进可用尺寸；如果比例和预设不完全一致，优先用 **自动**，再用 **HUD 位置** 调整。

## 排错

| 问题 | 处理 |
|---|---|
| `python` 找不到 | 重装 Python 并勾选 Add to PATH，重开终端 |
| `there is no exefs/main` | 路径必须是直接包含 `exefs/`、`romfs/` 的文件夹 |
| `exefs/sdk` 缺失、无法读取或不完整 | 内置游戏代码仍需 `exefs/sdk`。检查手机存储权限，重新复制 1.4.0 更新中的 `sdk`（无扩展名），再选择 `exefs` 和 `romfs` 的父目录。 |
| `exefs is not version 1.4.0` | 使用已合并 1.4.0 更新的 exefs |
| `romfs is incomplete` | romfs 必须有 35,531 个文件；重新完整复制 |
| `libmhgugame.so is missing` | 先在 PC 执行第二步，再把生成的 `.so` 与 `.id` 复制到手机文件夹 |
| `libmhgugame.so is from another version` | 用当前版本仓库重新生成（`.id` 必须与 APK 一致） |
| 游戏自己关闭 | 关闭后台应用、降低 3D 分辨率；通常是内存不足 |
| 只有触屏没有画面 | romfs 复制不完整，重新复制并确认约 12.3 GB |
| 弱机卡顿 | 低端模式、关阴影、3D 分辨率 33% / 25% |

仍然失败时，用齿轮 → **Menu Options** → **Share log** 导出日志，并附上设备型号；不要上传游戏文件。

## 更新

直接覆盖安装新 APK，游戏文件、存档和设置保留。**不要先卸载**：卸载会删除整个 `files` 目录。

## 法律

本项目不包含游戏代码、ROM、密钥或存档。请使用自己拥有的游戏副本；不要分发 `libmhgugame.so` / `.id`。


## 游戏内语音

设置 → 图形与音频 → **语音聊天**：`Off / Always / Push to talk`。首次开启会请求麦克风权限；Opus 48 kHz
单声道，10 ms 一帧，24 kbps。局域网/互联网 hub 走 `F_AUX`，Crossplay 走虚拟 UDP `47319`。

只有同样运行本项目（或同一语音协议）的玩家能听到；原版 Switch 不支持该语音协议。Push to talk 目前需要
键盘 `V` 或手柄 MISC1；Android 触屏暂无独立语音键。

Android 会以 AAudio 的 `VOICE_COMMUNICATION` 输入预设打开麦克风，让系统回声消除器拿到扬声器参考；外放时仍建议戴耳机，尤其是双方都外放的情况。
