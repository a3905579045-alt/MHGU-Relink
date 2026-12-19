# 模组导入与兼容范围

在游戏设置中选择“模组 → 添加模组”，导入后在模组列表调整顺序和启用状态，再保存并重启游戏。模组会覆盖游戏读取到的资源，不会改写原游戏目录。

可以选择包含 `romfs`、`exefs` 或 `nativeNX` 的模组文件夹或 ZIP/RAR 压缩包。导入器识别最多 8 层包装目录；压缩包里有多套完整模组时，先选择其中一套，避免混装互斥版本。中文名称会保留，长名称按运行时的 UTF-8 长度限制缩短并附加摘要。复制或解包失败时保留原先已安装的同名模组。

也可以直接选择单个文件：

| 文件 | 安装位置 |
| --- | --- |
| `.nro` | `romfs/nativeNX/plugins/` |
| `.ips`、`.ips32`、`.pchtxt` | `exefs/` |

IPS/IPS32 的文件名必须以目标模块的 Build ID 开头，PCHTXT 使用其版本标签；不匹配的补丁不会强行应用。损坏的 IPS/IPS32 记录在完整检查通过前不会应用。运行时最多列出并处理 256 个模组；插件还受模块数量和插件内存区域限制。

## 给模组作者

以 MHGU 1.4.0、Forge 2.0.0 为目标，并在模拟器和 Relink 上分别验证。使用 `forge_mem_getMainTextAddr()` 加相对偏移，不要依赖某个版本的固定加载地址。可选扩展接口先检查再调用；检查 `log.txt` 中的 Forge 警告，单个插件占用超过 10 MB 时会提示。参考 [上游模组制作指南](https://github.com/morerokk/MHGURecomp/blob/2ba0a5a/modmaker-guidance.md)。

## 旧版模组兼容

旧的普通 `romfs` 覆盖、原路径缺项 ARC 合并、`exefs` 补丁、`subsdk` 和 Forge NRO 加载仍然保留。新的分组 Partial ARC 放在：

```text
mods/<模组>/romfs/nativeNX/partial/<组名>/<相对于 nativeNX 的原路径>.arc
```

相同模组内先载入普通覆盖，再按组名排序逐组应用 Partial ARC；不同模组仍按模组列表排序。只对原版已有的 ARC 合并；找不到原版目标或合并失败时忽略该组文件，不覆盖现有资源。新增的 ARC 仍直接放在普通 `nativeNX/` 下。Relink 原生接管分组合并时会跳过名为 `Partial Archives` 的 Forge 插件，避免重复处理；确实要交给该插件时，可用 `MHGU_FORGE_PARTIAL=1` 启动，让分组目录按普通文件载入。

《历代 MOD 集合》的旧版核心使用固定的客体地址。匹配到 `001-mhgu002-core.nro` 和 `000-mg001-shen.nro` 的对应字节特征时，只把后者安排到 `0x03200000`；保留其他 NRO 的相对顺序和模组的同名覆盖规则。不需要改动模组文件。

Forge 菜单可在 **设置 → 按键映射** 或 **游戏操作 → 按键** 里改键，保存即生效。默认是 `Insert`，关闭 Num Lock 时小键盘 `0` 也可以。手动改 `mhgurecomp.ini` 的 `[Controls] ForgeMenuKey` 也行；留空只关闭快捷键，**模组 → 打开 Forge 菜单**仍可用。此前在 Forge 自己的 `config.ini` 里的 `[menu] key` 如需保留，请在新位置重设。

### 开发者：独立关闭模块

下表各项默认开启。禁用某项会回到该项的原有行为，不需要关掉其他模块，也不会卸载玩家的模组：

| 禁用名 | 独立实现 | 行为 |
| --- | --- | --- |
| `PARTIAL_ARC` | [`romfs_partial.c`](../runtime/romfs_partial.c) | 新分组布局；禁用后仍可加载旧布局，也不会跳过 `Partial Archives` 插件。 |
| `ARC_CHECK_CACHE` | [`arc_check_cache.c`](../runtime/arc_check_cache.c) | 跨启动记住旧布局 ARC 的分类结果；禁用后重新分类，不影响实际合并。 |
| `SAVE_RENAME` | [`save_rename.h`](../runtime/services/save_rename.h) | 存档挂载内 `RenameFile` 的暂存文件等到 `Commit` 才发布；先发布新名再删旧名。新名发布失败时保留原文件；待提交的旧名不能提前复用。SD 和目录改名不变。 |
| `FORGE_MENU_KEY` | [`forge_menu_key.h`](../runtime/forge_menu_key.h) | Forge 菜单改键；禁用后沿用旧的 Forge 配置，模组页入口还在。 |
| `INTERP_HOOK_ROUTING` | [`interp_hooks.h`](../runtime/interp_hooks.h) | 解释器和 JIT 的跨函数跳转尊重 Forge Hook，从原函数跳板进入时不重复进 Hook。 |
| `LEGACY_NRO_BASE` | [`forge_legacy_nro.h`](../runtime/forge_legacy_nro.h) | 为匹配的旧版 NRO 保留其核心硬编码的地址；禁用后使用原有发现顺序。 |
| `CHEAT_OVERLAP` | [`cheat_overlap.h`](../runtime/cheat_overlap.h) | 两条金手指写入同一代码字节且值不同时记录警告，每对每次扫描最多一次；不改变覆盖和撤销。 |
| `NVNCMD_OVERFLOW` | [`cmd_overflow.c`](../runtime/nvn/cmd_overflow.c) | 游戏回调不能提供更多命令内存时，按需为每个命令缓冲补最多 8 MiB，整个进程最多 8 槽；仍不足时沿用原先的失败处理。 |

例如只禁用两项：

```sh
make O=obj-no-arc-options B=build-no-arc-options MOD_COMPAT_OFF="PARTIAL_ARC ARC_CHECK_CACHE"
MOD_COMPAT_OFF="PARTIAL_ARC;ARC_CHECK_CACHE" bash native/build_native.sh arm64-v8a Release
```

PC 切换选项时使用不同的 `O` 和 `B`，避免复用旧对象或覆盖常规构建。Android/CMake 用分号分隔，也可直接传给 CMake `-DMOD_COMPAT_OFF="PARTIAL_ARC;ARC_CHECK_CACHE"`。要删除模块源码，先关掉对应模块，再移除该模块的调用、构建入口和测试。

`romfs.bin` 不是已发布的上游加载能力；目前仍需解包的 RomFS 文件夹。兼容层不附带第三方模组。

## 模板范围

| 样本 | 结构 |
| --- | --- |
| MHGU 见切居合登龙，改 R 键 | 两套独立变体，各含 `subsdk9`、两个 Forge NRO 和资源；导入时二选一 |
| 怪物：巨戟龙 & 大轰龙 | 单包装目录，含 `subsdk2`、敌人/地图/装备资源、任务和音频 |
| MHGU 崛起喝药 | 顶层 `romfs/nativeNX/plugins/` 下的单个 NRO |
| MHGU 15 合一强化 10.25 | RAR5，单包装目录，含 `subsdk9`、Forge NRO 和大量 ARC 资源 |

目录和字节完整性验证只证明文件能正确导入。Forge API、Hook 指令、主程序固定地址、游戏版本和不同模组之间的冲突仍会影响实际运行。当前不支持 Thumb Hook，无法承诺所有未来模组都能运行。多个模组修改相同资源时，请查看模组页面的冲突提示并调整加载顺序；不应同时启用互斥版本。

## 本地验证

原生目录搜索回归：`python tests/mods/run_mod_search.py`。

生产补丁解析和 ARC 合并边界回归：`python tests/mods/run.py`。

兼容与独立关闭回归：`make test-mod-compat test-settings-panel`。包括新旧 ARC 布局及冷/热缓存、旧版 NRO 固定地址、存档 IPC 改名、解释器与 JIT、金手指日志及撤销、NVN 命令录制和 Forge 菜单改键。宿主用例不需游戏、第三方模组或玩家存档。

Java 导入器回归见 `tests/java/ModFilesTest.java`，使用 UTF-8 编码编译并提供实际样本路径。解包库随 Android 构建固定版本，许可证随 APK 提供。

重新构建使用项目原有入口：`native/build_native.sh arm64-v8a Release`，随后 `android/gradlew.bat -p android :app:assembleRelease`。构建和主机回归通过不代表已完成手机上的插件或游戏行为验收。
