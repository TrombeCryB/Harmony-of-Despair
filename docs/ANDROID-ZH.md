# Android 0.43 中文版使用说明

## 选择安装方式

**已有可运行的游戏**　先正常保存并退出，备份玩家数据，再安装[发布版 APK](https://github.com/TrombeCryB/Harmony-of-Despair/releases/tag/android-0.43-zh.1)。仅同签名安装包可以原位更新。已有游戏配置和资源会保留。

**只有游戏本体和 TU2**　打开启动器，按提示允许访问文件，选择自己的游戏数据目录。导入完成后点 Play，进入标题画面按 START。

**已有解包的本体、TU2 和原始 DLC，想使用中文文本及日语配音**　按下一节在电脑上准备目录。中文文本需要事先放在英文资源位置。没有中文资源时，这一选项得到的是英文文本和日语配音。

## 用电脑准备游戏目录

使用 Python 3.10 或更高版本，以下命令均从 `android-zh` 分支的仓库根目录执行。准备一个新的输出位置，避免混入个人存档或旧数据。

- `assets` 应包含 `default.xex`、`default.xexp`、角色模块和完整数据。支持的标题 ID 为 `58410A7A`，媒体 ID 为 `6480C08F`，本体版本为 `0.0.1.4`。
- `dlc` 应包含本作只读 STFS 包，每个包保留原始文件名，目录中不要放说明文件。支持只准备已有的部分 DLC。
- 把 APK 放在仓库之外。以下路径为示例，按本机情况替换。

```sh
python3 tools/android/zh/prepare.py /path/to/assets /path/to/dlc /path/to/new-pack \
  --zh-ja --apk /path/to/HarmonyRecomp-Android-0.43-zh.apk
cd /path/to/new-pack
python3 install.py
```

脚本检查本体和角色模块版本、TU2 补丁、DLC 标题与目录入口。再写入本体安装标记、内容头、语言配置和本地校验清单。最后一条命令只核对本地文件。希望保留原有语言时，同时省略 `--zh-ja` 和 `--apk`，此时仅生成数据目录，使用下方手动方式安装。

### 新设备安装

先安装 Android SDK Platform-Tools，确保 `adb` 在 PATH 中。仅连接一台启用了 USB 调试并已授权的设备。

```sh
python3 install.py --install
```

该操作安装 APK 并复制数据。发现同名本体目录、DLC 或配置会停止，防止覆盖已有内容。只想比较本地包与设备时使用 `python3 install.py --verify`。校验会读取已安装的 APK、游戏资源和语言文件。游玩后调整过配置可能导致校验值不同。

### 手动放置

先安装 APK。将生成的两个目录按原结构复制到手机内部存储根目录，保留隐藏文件。Android 对应用目录的写入可能受限，建议使用电脑。已有设备请先备份，只合并需要更新的内容。

| 内容 | 设备上的位置 |
|---|---|
| 本体、补丁和安装标记 | `/sdcard/HoD/game-data/` |
| 应用文件根目录 | `/sdcard/Android/data/net.dojutsu.harmony/files/` |
| DLC | 应用文件根目录下的 `user/0000000000000000/58410A7A/00000002/` |
| DLC 头文件 | 应用文件根目录下的 `user/0000000000000000/58410A7A/Headers/00000002/` |
| 语言设置 | 应用文件根目录下的 `harmonyrecomp.toml` |

游戏仍提示导入时，检查 `.harmonyrecomp-install.json` 和 `default.xex` 是否在同一层。DLC 未出现时，检查每个包的 `000info/package*.dat` 是否在子目录内，并确认有对应的 `.header`。6 个追加角色安装齐全时，单人角色列表有 11 人。

## 从匹配的 APK 构建增强版

使用 macOS 或 Linux、JDK、Python 3.10+ 和 Python 包 `xxhash`。验证环境使用 NDK 28.2.13676358 和 Android Build Tools 36.1.0。以下示例在 macOS 上运行。

```sh
python3 -m pip install xxhash
export ANDROID_NDK_HOME="$HOME/Library/Android/sdk/ndk/28.2.13676358"
export ANDROID_BUILD_TOOLS="$HOME/Library/Android/sdk/build-tools/36.1.0"
export HARMONY_KEYSTORE=/path/to/signing.keystore
export HARMONY_KEYSTORE_PASS_FILE=/path/to/password-file
export HARMONY_KEY_ALIAS=harmony
adb pull /sdcard/Android/data/net.dojutsu.harmony/files/user/cache/shaders/shareable /path/to/new-cache
tools/android/zh/build.sh /path/to/base-0.43.apk /path/to/new-cache /path/to/output.apk
```

- 使用自己的签名文件，密码文件放在仓库外。私钥密码不同可设置独立的 `HARMONY_KEY_PASS_FILE`。自签名包无法覆盖使用其他签名的包。
- 缓存目录须包含 `58410A7A.xsh` 和 `58410A7A.fbo.vk.xpso`。构建前校验版本、内容哈希和着色器引用。实际预热范围取决于传入的记录。
- 脚本只接受已核对的 0.43 原始运行库和 GPU 库。已应用补丁的 APK 不可重复作为输入。输入图标会保留。升级底层库后需要重新核对偏移和符号。
- `tools/android/build-apk.sh` 面向完整原生构建的输出。自定义图标需 Pillow，设置 `HARMONY_ICON` 和 `HARMONY_ICON_FULLBLEED=1`，可用 `HARMONY_ICON_FOCUS` 选择 `top`、`centre`、`bottom`。与上述 APK 补丁流程分开使用。
- Android 原生导入器源码另增加了查找源目录内或相邻 `dlc` 目录的逻辑。它需要重新编译原生库，发布版 0.43 中文 APK 的 DLC 验证走的是电脑端解包流程。
