# Harmony of Despair Android 0.43-gl.34

## 安装与存档

应用名为 Harmony of Despair，包名为 `net.dojutsu.harmony.smooth`，版本号 83。ARM64，Android 10 及以上，要求 Vulkan。使用同一签名可通过 `adb install -r Harmony-ReX.apk` 更新流畅版。应用名和自适应图标来自 0.43 中文版。

旧版 `net.dojutsu.harmony` 和本版可以共存。Android 按包名隔离应用数据。迁移前退出游戏，分别备份两个包的 `Android/data/<包名>/files/user/`，保留玩家目录和对应的 Headers。将想保留的存档数据及配套头文件一起复制到目标玩家目录。确认章节、分数和装备可读后再考虑卸载旧版。请勿覆盖已有进度。游戏数据优先读取本应用外部 files/HoD 目录，其次为原有的共享 HoD 目录。

## 实现范围

- 保留原游戏逻辑、菜单及中文资源加载方式。Android 显示时钟驱动 60 Hz 节拍，优先请求 120 Hz 屏幕。事件中断时使用定时器。触控短按保留至下一次有效读取。
- ReX 的间接调用使用线程本地两路缓存，函数映射改变或模块卸载时失效。内存权限查询改为固定缓冲读取。零超时轮询不进入休眠。
- ARM64 原生函数处理二维包围盒和点位判断，非常规输入回退到生成的原函数。实机差分测试包含 20 万组包围盒和 20 万次点位判断。
- 保留老 HOD 的资源、绘制顺序和逻辑。构建时从 [hod-port 固定版本](https://github.com/TrombeCryB/hod-port/tree/61f5c75f29ab6b7c8db1a64c3f93138f1c03773f) 提取 GLES 3 Canvas、着色器和顶点格式，增加齐次坐标。游戏仍发出 Xenos 指令。适配层 scene.hpp 在图形命令线程处理可识别的指令，生成不可变顶点和贴图批次，通过 eventfd 通知 Android 的 GLES 线程。绘制支持裁剪、调色板、文字、书页二次采样和最终颜色查找表。16 位地图通过 ARM NEON 转成 RGB5_A1。大字库按字形取样区域解码，留出双线性过滤边界。单通道覆盖率用 R8 存储。中文书页通过离屏纹理二次采样。战斗菜单的文字直接叠在场景上。调色板闪光使用带透明度判断的片段着色器。带索引的特定三维模型使用 1024×600 离屏颜色和深度缓冲。
- 新 HOD 的整套 Renderer::paint 依赖它自己的场景对象。本版使用老 HOD 的绘制指令生成场景，未替换整个运行时。进入连续受支持的帧后直接跳过相应 Vulkan 绘制和最终呈现。对已识别的完整场景，清除、临时目标和最终呈现由 GLES 处理。没有颜色、深度、查询及内存写入的单点命令可跳过。Vulkan 仍负责初始化、有效的查询、未知的复制操作和不支持的帧。遇到未知着色器或仍依赖 ImGui 的对话框时回退。如果本帧已有绘制被接管而后续出现未知指令，保留上次画面一帧，待原管线生成下一张完整画面。未逐帧验证所有特效。贴图缓存使用地址、格式和内容采样，调色板按帧检查，地址复用时仍存在采样遗漏的可能。
- 在应用的外部 files 目录创建空文件 `legacy-scene` 后重启可恢复 Vulkan 绘制和 GLES 合成。使用 `direct-vulkan` 可切到 Vulkan 直出。删除对应空文件后重启恢复默认路径。诊断用 `debug.hod.stats` 在启动前设为 1，启动后可清除。日志 HoDScene 记录每 120 次交换中原生提交数及保留上一帧的次数。实际显示速率需另看 SurfaceFlinger。
- 启动器和游戏固定横屏。离线切后台时释放触控、暂停游戏时钟并让游戏线程在换帧处等待，返回时重设时钟和输出窗口。联机房间保持网络时序。该机制要求应用进程仍存活，不能从系统回收、强行停止或重启后恢复未保存战斗。
- GLES 库的许可证见 [LICENSE-hod-port.txt](../tools/android/rex/LICENSE-hod-port.txt)。本目录不保存签名、旧 APK、游戏资源或个人数据。

## 0.43-gl.34 的变化

1. 缓存键忽略采样过滤状态，按上次使用顺序释放冷贴图。异步解码 BC1、BC2、BC3 时，先把需要的压缩块复制到私有缓冲，单个任务不超过 4 MiB，最多两个排队任务。大幅 16 位地图分段并行解码，读取客体内存的任务在当前绘制返回前完成。队列满时同步处理。
2. 补充非全白常量的淡入淡出着色器。常规 XamShowMessageBoxUI 使用 Android 对话框，保留原有选项顺序、取消结果和异步通知。无法创建时保留原绘制路径。游戏本身的纸张确认框仍由游戏绘制。
3. 按四个客体地址保留书页。每次比较绘制顺序、纹理、状态和完整顶点字节，完全相同才复用。翻页时分别处理正反面，保留尚未被覆盖的旧页面，避免角色图像出现在错误的一侧。
4. 触摸摇杆单独移动或回中也立即提交，复用触点状态数组。手柄事件消费者按顺序读取，连续同一根轴只保留最新值，按下和松开事件不会合并。HoDInput 中 pad_to_poll_us 从 SDL 事件开始计时，与触控的 Android 事件时间基准不同。
5. 复用 GLES 采样器，按需切换纹理、混合、裁剪和面剔除，减少重复上传已解析的书页顶点。颜色查找表逐项为原值且无模型目标时才省去最后的全屏绘制。窗口偏好与内容帧率分开，API 30 起向系统报告 60 FPS 固定内容。
6. Android 要求回收内存时，在 GL 线程释放闲置资源，在下一次交换清理冷贴图。窗口暂时丢失时保留 pbuffer，并限制重试次数。重建序号防止旧窗口的延迟任务接管新窗口。此处理不保证完整 EGL 上下文丢失后可恢复。

HoDCache 的 async、split、pages 分别统计后台解码次数、并行地图次数和页面复用数 / 解析数。HoDGL 的 draws 为 GLES 绘制次数，state_changes 仅统计已跟踪的部分状态切换。direct 表示是否省去颜色查找表，与 HoDScene 的 native 计数含义不同。

## 0.43-gl.34 验证与边界

联想 TB323FU 上用相同签名覆盖安装，设备端 APK 的 SHA-256 与签名包一致。启动、主菜单、翻书、选角、切换角色和第十章普通难度开场已检查。加载大图的统计窗口中，4 张地图使用并行解码，2 个提交间隔超过 25 ms，最长 49.76 ms。由启动第十章至开场的日志未见回退或保留上一帧。这个场景需要颜色查找表，未走跳过颜色校正的路径。

测试切到其他应用时游戏已在换帧点暂停，GL 线程清理缓存后保留了 27 张可见贴图。停止了屏幕操作，排除被打断的实战样本。此版本尚未完成恢复后操作、持续战斗、实体手柄和 Android 系统弹窗实测。ARM64 独立测试通过了 BC1/2/3 数据快照、采样器复用、1048576 个地图像素比对、缓存释放和书页失效检查。校验脚本确认原生库导入导出兼容，隔离构建目录重新打包后，全部 141 个 ZIP 条目的解压内容一致。

### 中间版 0.43-gl.33 的第十章实测

下面的完整战斗样本来自 gl.33。gl.34 调整了向 Android 报告的内容帧率、原值颜色表处理和弹窗销毁时的等待逻辑。两次测试未在相同温度和频率条件下对照，不能据此判断最终版热机表现。

| 场景 | SurfaceFlinger 显示 FPS | 约 16.67 ms 间隔占比 | 最长间隔 | 触控次数 | 触控至首次读取中位数 / P95 |
|---|---:|---:|---:|---:|---:|
| 入口至城堡 | 59.98 | 2504 / 3191 | 33.34 ms | 30 | 8.75 / 16.82 ms |
| 城堡内 | 60.00 | 3157 / 4101 | 25.00 ms | 42 | 7.72 / 16.94 ms |

两段的场景统计共 7080 次交换，全部走 GLES，未保留上一帧。ReX 命令处理器报告 0 次 Vulkan 队列提交。入口段有 343 对约 8.33 和 25 ms 的显示间隔，城堡段有 472 对。平均 60 FPS 仍可能存在不均匀的显示节奏。计时不包含触摸硬件和显示扫描。主菜单静止时多组统计为每 360 次书页解析复用 341 次。单独进入选角时，单个统计窗口记录 31 次异步解码。

## Android 兼容性

实测设备仅联想 TB323FU，Android 16，SM8850P，Adreno 840，OpenGL ES 3.2，最大纹理 16384，4 KiB 内存页。以下为代码和安装包检查结果，其他设备仍需实测。

| 环境 | 判断与排查 |
|---|---|
| 处理器与系统 | 此包只有 arm64-v8a，minSdk 29，targetSdk 33。Android 9 及以下、仅 32 位和无 ARM 转译的 x86 环境不支持。Android 10 无 Surface.setFrameRate，使用窗口模式偏好。Android 13 起才尝试动态加载性能提示 API。 |
| GPU | 清单要求 Vulkan 1.1，运行时仍用 Vulkan 初始化。默认路径还需要 GLES 3、外部纹理 ESSL3 扩展、可同时创建窗口和 pbuffer 的 EGL 配置、最大纹理至少 8192。GLES 初始化不满足条件时尝试 Vulkan 直出。Adreno 其他型号、Mali、Immortalis、Xclipse、PowerVR 需要检查大纹理、驱动同步、颜色和窗口恢复。不能用 GPU 品牌预测帧率。 |
| 屏幕 | 优先请求 120 Hz，其次 60 Hz。60 FPS 在这两者上可均匀呈现。固定 90 和 144 Hz 屏没有整倍数关系，可能以不同显示间隔交替。省电、游戏工具和厂商系统可能覆盖刷新率或横屏请求。游戏视口维持 16:9。 |
| 内存页 | 124 个 .so 均为 ARM64，所有 PT_LOAD 段至少 16 KiB 对齐，偏移与虚拟地址同余。APK 解压原生库。ReX 使用运行时系统页大小，客体仍有 4 KiB 映射。还需 16 KiB 真机验证映射、权限切换和读档。 |
| 内存和后台 | 贴图缓存通常按 256 MiB 管理，单次准入上限 300 MiB，另有 GL 副本、仍被帧引用的贴图、客体内存等额外开销。内存紧张时系统可能回收进程。离线暂停依赖进程存活，联机不冻结网络时钟。 |
| 存储和输入 | 推荐应用外部 files/HoD。Android 11 及以上直接访问共享 /sdcard/HoD 涉及所有文件访问授权。蓝牙、USB、电视遥控器和各厂商手柄映射需要单独验证，触控计时不能代表这些设备。 |

出现异常时先记录设备型号、系统版本、GPU、触发场景以及 HoDCanvas 和 HoDScene 日志。在应用外部 files 目录使用前述 legacy-scene 或 direct-vulkan 文件可分别隔离场景生成和 GLES 合成问题。切换前正常退出游戏，保留存档。


## 0.43-gl.31 平板实测

联想 TB323FU，普通难度第十章，原有通关存档。测试时系统报告两组 CPU 的频率上限为 1.9968 和 2.88 GHz，电池温度 39.7 至 39.9 °C。通过触控层反复移动、跳跃和攻击。以下是两段实战采样，不包含加载、开场镜头和后台时间。

| 场景 | 显示帧率 | 显示间隔超过 25.01 ms | 最长显示间隔 | 按键样本数 | 读取中位数 | 读取 P95 |
|---|---:|---:|---:|---:|---:|---:|
| 入口至城堡 | 59.92 | 4 / 3207 | 33.34 ms | 30 | 8.95 ms | 17.91 ms |
| 城堡内 | 60.00 | 0 / 4133 | 16.67 ms | 42 | 7.77 ms | 16.56 ms |

显示数据来自 SurfaceFlinger。按键耗时从 Android 触控事件到游戏首次读取，不包含触摸硬件、后续处理和显示扫描。按原生场景每 120 帧一组的日志，两段分别有 3240 / 3240、4200 / 4200 帧通过 GLES 提交，均没有保留上一帧。ReX 的 Vulkan 命令处理器这两段均记录到 0 次队列提交。该计数仅覆盖游戏的命令处理器，不能用于推断系统合成器或其他进程的行为。

第九章开场全景实测有一次贴图回退，保留上一帧一次，随后全景进入 GLES 绘制。第九章加载时游戏提交的最长间隔约 149 ms，第十章加载时约 67 ms。第九章的 START 中文选项和退出确认对话框已检查。保留原游戏的计时行为，打开 START 菜单时仍在倒计时。未逐章、逐个特效或联机验证，也未测量物理手柄的端到端延迟。

离线战斗时按 Home 返回桌面，约 63 秒后从桌面图标重进，进程号仍为 10102，输出窗口重连，继续显示同一局的城堡和倒计时。Android 报告为强制横屏。返回后重新验证了触控和战斗菜单。这只验证了进程存活时的恢复。没有将未保存的战斗状态写入存档。

## 基准版本实机测量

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

### ARM64 渲染回归检查

使用与构建相同的 HOD_PORT 和 NDK PATH。下列测试只使用合成的像素和顶点，不启动游戏。

~~~powershell
$test = (New-Item -ItemType Directory -Force "$build/scene-test").FullName
python -c "import pathlib,sys; sys.path.insert(0,'tools/android/rex'); import canvas; canvas.compile_canvas(pathlib.Path(sys.argv[1]))" $test
clang++ --target=aarch64-linux-android29 -std=c++20 -O2 -static-libstdc++ -I $test tools/android/rex/scene_test.cpp -lGLESv3 -llog -landroid -o "$test/hod-scene-test"
adb push "$test/hod-scene-test" /data/local/tmp/hod-scene-test
adb shell "chmod 700 /data/local/tmp/hod-scene-test && /data/local/tmp/hod-scene-test"
~~~
