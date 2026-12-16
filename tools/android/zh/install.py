"""将已准备好的整合包安装到一台新设备。无参数时仅检查本地文件。"""

import argparse
import hashlib
import os
import shutil
import subprocess
from pathlib import Path

APP = "net.dojutsu.harmony"
FILES = f"Android/data/{APP}/files"
MARKET = FILES + "/user/0000000000000000/58410A7A"
DIRS = ["HoD/game-data", MARKET + "/00000002", MARKET + "/Headers/00000002"]
CONFIG = FILES + "/harmonyrecomp.toml"
APK = "HarmonyRecomp-Android-0.43-zh.apk"


def check(root):
    rows = (root / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
    expected = {}
    for line in rows:
        sha, name = line.split("  ", 1)
        p = (root / name).resolve()
        if root not in p.parents or hashlib.sha256(p.read_bytes()).hexdigest() != sha:
            raise SystemExit(f"文件校验失败 {name}")
        expected[name] = sha
    for folder in DIRS:
        files = {
            p.relative_to(root).as_posix()
            for p in (root / folder).rglob("*")
            if p.is_file()
        }
        if not files or files != {n for n in expected if n.startswith(folder + "/")}:
            raise SystemExit(f"目录内容不完整或含额外文件 {folder}")
    if not {APK, CONFIG}.issubset(expected):
        raise SystemExit("清单缺少启动器或语言配置")
    print(f"本地校验通过，共 {len(expected)} 个文件")
    return expected


def adb(*args):
    return subprocess.check_output([ADB, *args], encoding="utf-8").strip()


def verify(expected):
    for folder in DIRS:
        result = adb(
            "shell", f"cd /sdcard/{folder} && find . -type f -exec sha256sum {{}} +"
        )
        got = {
            folder + "/" + line[66:].removeprefix("./"): line[:64]
            for line in result.splitlines()
        }
        wanted = {n: h for n, h in expected.items() if n.startswith(folder + "/")}
        if not wanted.items() <= got.items():
            raise SystemExit(f"设备校验失败 {folder}")
    installed = adb("shell", "pm", "path", APP).splitlines()[0].removeprefix("package:")
    for path, name in ((installed, APK), ("/sdcard/" + CONFIG, CONFIG)):
        if adb("shell", "sha256sum", path).split()[0] != expected[name]:
            raise SystemExit(f"设备文件不匹配 {name}")
    print("设备本体、DLC、语言配置和 APK 校验通过")


def install(root):
    # Never replace an existing game data tree, language setting, or player profile.
    for item in [*DIRS, CONFIG]:
        if adb("shell", f"if [ -e /sdcard/{item} ]; then echo exists; fi"):
            raise SystemExit(f"已存在 {item}，停止安装。升级请单独覆盖安装同签名 APK。")
    subprocess.run([ADB, "install", "-r", str(root / APK)], check=True)
    for item in [*DIRS, CONFIG]:
        path = root / item
        parent = "/sdcard/" + str(Path(item).parent.as_posix())
        adb("shell", "mkdir", "-p", parent)
        subprocess.run([ADB, "push", str(path), parent + "/"], check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--install", action="store_true", help="首次安装到新设备")
    mode.add_argument("--verify", action="store_true", help="只读比对已安装的设备")
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    expected = check(root)
    if args.install or args.verify:
        ADB = os.environ.get("ADB") or shutil.which("adb")
        if not ADB:
            raise SystemExit(
                "请安装 Android SDK Platform-Tools，并将 adb 加入 PATH 或设置 ADB"
            )
        if adb("get-state") != "device":
            raise SystemExit("请连接并授权一台设备")
        if args.install:
            install(root)
        verify(expected)
