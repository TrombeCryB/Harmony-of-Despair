import sys
import zipfile
import pathlib
import hashlib
import subprocess

w = pathlib.Path(sys.argv[2])
gpu = "lib/arm64-v8a/librexgpu-xenos.so"
warm = "lib/arm64-v8a/libhodwarm.so"
with zipfile.ZipFile(sys.argv[1]) as z, zipfile.ZipFile(w / "unsigned.apk", "w") as out:
    if gpu not in z.namelist() or warm in z.namelist():
        raise ValueError("找不到原版 GPU 库或已应用补丁")
    for entry in z.infolist():
        if entry.filename.startswith("META-INF/"):
            continue
        b = z.read(entry)
        if entry.filename == gpu:
            if (
                hashlib.sha256(b).hexdigest()
                != "57defa66efb48ec321a2b4a92f7a0df59b1398b5f2762f8192be8545724b59f7"
            ):
                raise ValueError("仅支持匹配的 0.43 原版库")
            # GPU imports only; OpenWarm delegates all other calls to the original runtime.
            old = b"librexruntime.so\0"
            if not (b.count(old) == 1 and b.count(b"8OpenFile") == 1):
                raise ValueError("库符号校验失败")
            b = b.replace(old, b"libhodwarm.so".ljust(len(old), b"\0")).replace(
                b"8OpenFile", b"8OpenWarm"
            )
            sym = next(
                line.split()[-1]
                for line in subprocess.check_output(
                    ["llvm-nm", "-D", str(w / "libhodwarm.so")]
                ).splitlines()
                if b"8OpenWarm" in line
            )
            if sym + b"\0" not in b:
                raise ValueError("库符号校验失败")
        entry.extra = b""
        out.writestr(entry, b)
    out.write(w / "libhodwarm.so", warm, compress_type=zipfile.ZIP_DEFLATED)
