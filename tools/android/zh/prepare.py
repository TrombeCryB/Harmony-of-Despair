"""从本机的 TU2 目录和原始 DLC 包生成 Android 可直接读取的文件树。"""

import argparse
import hashlib
import json
import struct
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "dlc"))
from dlc_headers import make_header
from stfs_extract import Stfs
from install import APK


def validate_tu2(root):
    # Match the executable identities and sidecars checked by src/game_data.cpp.
    modules = ["Alucard", "AxeArmor", "Charlotte", "Jonathan", "Shanoa", "Soma"]
    for name in ["default.xex"] + [f"data/player_dll/dll{m}.dll" for m in modules]:
        path = root / name
        if not (root / (name + "p")).stat().st_size:
            raise ValueError(f"TU2 补丁为空 {name}p")
        b = path.read_bytes()
        size, count = struct.unpack_from(">I8xI", b, 8)
        if b[:4] != b"XEX2" or count > 4096 or not 24 + 8 * count <= size <= len(b):
            raise ValueError(f"无效 XEX 文件 {name}")
        fields = dict(struct.iter_unpack(">II", b[24 : 24 + 8 * count]))
        offset = fields.get(0x40006, 0)
        if not 0 < offset <= size - 24:
            raise ValueError(f"缺少 XEX 元数据 {name}")
        if struct.unpack_from(">II4xI", b, offset) != (0x6480C08F, 0x104, 0x58410A7A):
            raise ValueError(f"本体或角色模块版本不匹配 {name}")
    marker = dict(
        schema=1,
        title_id="58410A7A",
        media_id="6480C08F",
        version="0.0.1.4",
        payload_policy="complete-source-hierarchy",
    )
    (root / ".harmonyrecomp-install.json").write_bytes(
        (json.dumps(marker, indent=2) + "\n").encode()
    )


def prepare(base, dlc, output, chinese):
    if not all(
        (base / f).is_file()
        for f in ("default.xex", "default.xexp", "data/text/textres_en.txrc")
    ):
        raise ValueError("需要包含本体和 TU2 的 assets 目录")
    if any(
        folder.resolve() in [output.resolve(), *output.resolve().parents]
        for folder in (base, dlc)
    ):
        raise ValueError("输出目录须放在输入目录外")
    if any(p.is_symlink() for p in base.rglob("*")):
        raise ValueError("资源目录中不应包含符号链接")
    packages = sorted(
        p for p in dlc.iterdir() if not p.name.startswith(".") and p.is_file()
    )
    if not packages:
        raise ValueError("没有发现 DLC 包")
    output.mkdir(parents=True, exist_ok=False)
    root = output / "HoD/game-data"
    files = output / "Android/data/net.dojutsu.harmony/files"
    market = files / "user/0000000000000000/58410A7A"
    headers = market / "Headers/00000002"
    headers.mkdir(parents=True)
    shutil.copytree(
        base, root, ignore=shutil.ignore_patterns(".DS_Store", "._*", "Thumbs.db")
    )
    validate_tu2(root)
    trees = [root]
    for pkg in packages:
        if pkg.is_symlink() or not re.fullmatch(r"[a-zA-Z0-9_-]{1,42}", pkg.name):
            raise ValueError(f"DLC 文件名无效 {pkg.name}")
        with pkg.open("rb") as f:
            f.seek(0x360)
            if f.read(4) != bytes.fromhex("58410A7A"):
                raise ValueError(f"标题 ID 不匹配 {pkg.name}")
        dest = market / "00000002" / pkg.name
        reader = Stfs(pkg)
        try:
            entries = reader.extract(dest)
        finally:
            reader.f.close()
        if not list((dest / "000info").glob("package*.dat")):
            raise ValueError(f"缺少 DLC 入口 {pkg.name}")
        (headers / (pkg.name + ".header")).write_bytes(make_header(pkg, pkg.name)[0])
        trees.append(dest)
        print(pkg.name, len(entries))
    if chinese:
        # 只对已有民间中文文本的副本使用，保留输入文件不变。
        for tree in trees:
            texts = list((tree / "data/text").glob("textres*_en.txrc"))
            if not texts:
                raise ValueError(f"未发现文本 {tree.name}")
            for en in texts:
                ja = en.with_name(en.name.replace("_en.txrc", "_ja.txrc"))
                if not ja.is_file():
                    raise ValueError(f"缺少日语文本 {ja.name}")
                shutil.copyfile(en, ja)
        (files / "harmonyrecomp.toml").write_bytes(b"user_language = 2\n")


def bundle(output, apk):
    shutil.copyfile(apk, output / APK)
    files = sorted(p for p in output.rglob("*") if p.is_file())
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as manifest:
        for path in files:
            sha = hashlib.sha256(path.read_bytes()).hexdigest()
            manifest.write(f"{sha}  {path.relative_to(output).as_posix()}\n")
    shutil.copyfile(Path(__file__).with_name("install.py"), output / "install.py")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path)
    parser.add_argument("dlc", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--zh-ja",
        action="store_true",
        help="在副本中使用英文槽已有的中文文本并启用日语配音",
    )
    parser.add_argument(
        "--apk", type=Path, help="配合 --zh-ja 生成含 APK、校验清单和安装脚本的目录"
    )
    args = parser.parse_args()
    if args.apk and (not args.zh_ja or not args.apk.is_file()):
        parser.error("--apk 需要提供 APK 文件并启用 --zh-ja")
    prepare(args.assets, args.dlc, args.output, args.zh_ja)
    if args.apk:
        bundle(args.output, args.apk)
