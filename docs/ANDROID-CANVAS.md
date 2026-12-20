# Harmony of Despair Android 0.43-gl.8

## 安装与存档

应用名为 Harmony of Despair，包名为 `net.dojutsu.harmony.smooth`，版本号 57。ARM64，Android 10 及以上，要求 Vulkan。使用同一签名可通过 `adb install -r Harmony-ReX.apk` 更新流畅版。应用名和自适应图标来自 0.43 中文版。

旧版 `net.dojutsu.harmony` 和本版可以共存。Android 按包名隔离应用数据。迁移前退出游戏，分别备份两个包的 `Android/data/<包名>/files/user/`，保留玩家目录和对应的 Headers。将想保留的存档数据及配套头文件一起复制到目标玩家目录。确认章节、分数和装备可读后再考虑卸载旧版。请勿覆盖已有进度。游戏数据优先读取本应用外部 files/HoD 目录，其次为原有的共享 HoD 目录。

## 实现范围

- 保留原游戏逻辑、菜单及中文资源加载方式。Android 显示时钟驱动 60 Hz 节拍，优先请求 120 Hz 屏幕。事件中断时使用定时器。触控短按保留至下一次有效读取。
- ReX 的间接调用使用线程本地两路缓存，函数映射改变或模块卸载时失效。内存权限查询改为固定缓冲读取。零超时轮询不进入休眠。
- ARM64 原生函数处理二维包围盒和点位判断，非常规输入回退到生成的原函数。实机差分测试包含 20 万组包围盒和 20 万次点位判断。
- 游戏的场景和 UI 仍由 ReX Xenos/Vulkan 生成。构建时从 [hod-port 固定版本](https://github.com/TrombeCryB/hod-port/tree/61f5c75f29ab6b7c8db1a64c3f93138f1c03773f) 提取 Canvas，经 SurfaceTexture 和 GLES 3 呈现，不走 CPU 回读。场景层 Renderer::paint 未移植。可在本应用外部 files 目录创建空文件 `direct-vulkan` 后重启，切换到 Vulkan 直出做对照。删除该文件后重启恢复默认显示路径。
- GLES 库的许可证见 [LICENSE-hod-port.txt](../tools/android/rex/LICENSE-hod-port.txt)。本目录不保存签名、旧 APK、游戏资源或个人数据。

## 实机测量

联想 TB323FU，第十章普通难度，0.43-gl.7。0.43-gl.8 的全部 124 个原生库和 classes.dex 与本次测量版本逐字节一致，只更新应用标识资源和版本。帧数按游戏成功提交的刷新请求计算。

| 场景 | 时间 | 平均 FPS | 最低两秒平均 FPS | 超过 25 ms |
|---|---:|---:|---:|---:|
| 入口至城堡，含停留 | 120.54 秒 | 59.88 | 58.51 | 14 / 7218 |
| 城堡内连续操作 | 48.27 秒 | 58.96 | 56.53 | 50 / 2846 |
| 热机连续操作 | 44.20 秒 | 58.16 | 56.03 | 81 / 2571 |

后两段各记录 66 次通过 ADB 注入的按键。从 Android 触控事件到游戏首次读到按键，中位数分别为 8.35 和 10.56 毫秒，P95 为 19.29 和 19.76 毫秒。结果未包含硬件触摸采样、游戏响应和屏幕扫描。热机仍有长帧，尚未验证全部章节及联机。启动前临时设置 `debug.hod.stats=1` 可在 logcat 查看 HoDFrames、HoDBatch 和 HoDInput，测试后恢复原值并结束进程。

## Windows 构建

从当前仓库根目录使用 PowerShell，准备 Git、Python 3、JDK 21、CMake 4.1、Ninja、NDK r28c、Android 35 的 android.jar 和 Android Build Tools。将可执行文件加入 PATH。使用独立目录准备依赖。

~~~powershell
git clone --branch rexglue-sdk/android-port --single-branch https://github.com/Dojutsu/Harmony-of-Despair.git ../rex-android
git -C ../rex-android checkout --detach 6214e23ef1fc88d31f499eafeff76df7e01a244f
git -C ../rex-android submodule update --init --recursive
git -C ../rex-android apply (Resolve-Path ./thirdparty/patches/rexglue-android-canvas.patch).Path
git clone https://github.com/TrombeCryB/hod-port.git ../hod-port
$env:HOD_PORT = (Resolve-Path ../hod-port).Path
~~~

以 [Android 0.43 中文版发布包](https://github.com/TrombeCryB/Harmony-of-Despair/releases/tag/android-0.43-zh.1) 为基础。构建脚本校验 SHA-256，复用兼容的 SDL、模块库、预热库和图标。将 dexlib2-2.5.2.jar、guava-27.1-android.jar 和 jsr305-3.0.2.jar 放入独立构建目录。签名目录单独存放本人的 release.p12 与 release.pass。以下变量填入对应路径。

~~~powershell
./tools/android/rex/build.ps1 -SdkRoot ../rex-android -NdkRoot $ndk -OriginalApk $original -BuildTools $bt -AndroidJar $jar -Keys $keys -BuildDir $build
~~~

输出为构建目录下的 Harmony-ReX.apk。历史 0.43 打包脚本不包含新 JNI 和 GLES 库，请使用上面的脚本。

## 检查

将 NDK 的 LLVM bin 目录加入 PATH。运行以下检查。check_bounds.py 在 Windows 构建可在 ARM64 Android 上运行的独立几何检查程序，需在设备上运行该程序才能完成差分验证。

~~~powershell
python tools/android/rex/verify_apk.py $original "$build/Harmony-ReX.apk" "$build/prebuilt-43/lib/arm64-v8a" $ndk $build
python tools/android/rex/check_bounds.py "$build/entry"
~~~

ReX 补丁还包含 tests/hod_clock_test.cpp。用 C++20 编译运行该文件可检查时钟、按键及命令批次边界。
