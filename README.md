# 恶魔城：绝望的和声 · Android 中文增强版

## Android 0.43-gl.8 性能更新

[构建方法、实测数据和存档说明](docs/ANDROID-CANVAS.md) · [运行库补丁](thirdparty/patches/rexglue-android-canvas.patch)

此版本保留原版界面，优化战斗中的函数调度、二维范围计算和触控读取，采用 hod-port 的 GLES Canvas 输出画面。安装后显示为 **Harmony of Despair**，包名为 `net.dojutsu.harmony.smooth`。下方 APK 链接仍对应早期的 0.43 中文版。两个应用的存档目录独立，换包前请先备份。

## Android 0.43 中文版

[下载 Android 0.43 中文版 APK](https://github.com/TrombeCryB/Harmony-of-Despair/releases/download/android-0.43-zh.1/HarmonyRecomp-Android-0.43-zh.apk) · [发布说明与校验值](https://github.com/TrombeCryB/Harmony-of-Despair/releases/tag/android-0.43-zh.1) · [Android 源码与使用说明](https://github.com/TrombeCryB/Harmony-of-Despair/tree/android-zh#readme)

本分支基于 [Dojutsu 的 Android 0.43](https://github.com/Dojutsu/Harmony-of-Despair/commit/e26016f28e6eb28888a5118e0436c3efc3c7ffef)，适用于 ARM64 安卓设备。在联想 Y700、Android 16 上做过实机测试。**公开发布只提供启动器和工具。游戏本体、TU2 更新、DLC 和中文文本请自行准备。**

## 相比上游改了什么

| 功能 | 本版变化 | 如何生效 |
|---|---|---|
| 确认弹窗 | 解决 Y700 退出确认框中文显示为问号的问题，标题改为“提示” | APK 使用系统的 `ZUKChinese.ttf`，其他机型可能缺少此字体 |
| 着色器缓存 | 修正缓存读取起点和最后一条记录未及时写入的问题 | APK 自动处理，重启后复用已收集的记录 |
| 启动预热 | 空缓存首次启动可预建 16 个着色器涉及的 29 条 Vulkan 图形管线 | APK 自动处理，新特效仍可能首次编译 |
| DLC | 修正 STFS 的文件表跨块、父目录索引和非连续数据块读取，生成对应内容头 | 电脑端工具，验证过 6 名角色、5 个章节包和 2 个音乐包 |
| 中文文本与日语配音 | 将英文位置已有的中文文本同步到日语位置，设置 `user_language = 2` | 配套工具的 `--zh-ja` 选项，原始资源不变 |
| 图标与打包 | 自定义满版图标，打包脚本支持 macOS 的 SDK 和 NDK 路径 | 发布 APK 及构建工具 |

Android 移植、虚拟按键、手柄支持和原有视角选项来自上游。安装 APK 不会自动翻译游戏、导入 DLC 或解锁章节。启动器仍有英文按钮。

## 安装前

- 需要支持 Vulkan 的 ARM64 设备，APK 最低系统为 Android 10。包名为 `net.dojutsu.harmony`。
- **已有进度请先备份** `Android/data/net.dojutsu.harmony/files/user/`，保留玩家目录及对应的 `Headers`。同签名可覆盖安装，签名冲突时请勿直接卸载或清除数据。
- 打开启动器后按提示授予文件访问权限。已备好本体的设备可点 **Play**，标题画面按 **START**。新设备请参阅 [完整安装说明](https://github.com/TrombeCryB/Harmony-of-Despair/blob/android-zh/docs/ANDROID-ZH.md)。
- 游戏内从“单人游戏 → 更换角色”查看追加角色。主菜单“下载内容”使用原商店入口，无法列出本地 DLC。追加章节受游戏进度限制。
- 想拉近镜头，可在“视角设置”中将“不登记”的位置改成 **3x**，选择“完成”，再用右摇杆按键 **R3** 切换。

## 性能与限制

在 Y700 上，空缓存启动预建了 29 条管线，再次启动复用了全部 29 条。预建阶段实测约 0.18～0.19 秒。菜单约 60 帧，第 10 章用夏诺雅测试时仍出现每秒约 40～46 帧的时段。这是短时游戏提交帧数，不能保证全程稳定 60 帧。

## 开发与校验

- [安装、资源准备和 APK 构建](docs/ANDROID-ZH.md)
- [Android 增强工具](tools/android/zh/) · [DLC 工具](tools/dlc/) · [上游说明](README.upstream.md)

发布包使用匹配的 0.43 APK 重新打包。源码中的同级 DLC 目录发现逻辑尚未编入这个发布包。要复现实机验证过的 DLC 目录，请使用电脑端工具。
