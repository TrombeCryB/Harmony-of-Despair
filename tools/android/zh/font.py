import sys
import zipfile
import struct
import hashlib
import pathlib

work = pathlib.Path(sys.argv[2])
lib = "lib/arm64-v8a/librexruntime.so"
with (
    zipfile.ZipFile(sys.argv[1]) as src,
    zipfile.ZipFile(work / "zh-unsigned.apk", "w") as out,
):
    if lib not in src.namelist():
        raise ValueError("找不到运行库")
    for entry in src.infolist():
        if entry.filename.startswith("META-INF/"):
            continue
        b = src.read(entry)
        entry.extra = b""
        if entry.filename == lib:
            if (
                hashlib.sha256(b).hexdigest()
                != "2951cb2e723a3c318db8c013548db3b433d7ac73928b8bcd6028798cd7a1ed98"
            ):
                raise ValueError("仅支持匹配的 0.43 原版库")
            b = bytearray(b)
            # ImGuiDrawer::Initialize - use the device font instead of ProggyTiny.
            # AddFontFromFileTTF and AddFontFromMemoryCompressedBase85TTF have the same signature.
            path = b"/system/fonts/ZUKChinese.ttf\0"
            ranges = struct.pack(
                "<11H",
                0x20,
                0xFF,
                0x2000,
                0x206F,
                0x3000,
                0x30FF,
                0x4E00,
                0x9FFF,
                0xFF00,
                0xFFEF,
                0,
            )
            b[0x2850B6 : 0x2850B6 + len(path)] = path
            b[0x285100 : 0x285100 + len(ranges)] = ranges
            struct.pack_into("<I", b, 0x43DFC4, 0x91000063 | (0x100 << 10))
            struct.pack_into("<I", b, 0x43DFA8, 0x1E26D000)
            struct.pack_into(
                "<I", b, 0x43DFD4, 0x94000000 | ((0x543FA8 - 0x43DFD4) // 4)
            )
            b = b.replace(b"Message Box\0", "提示".encode().ljust(12, b"\0"))
            (work / "librexruntime.so").write_bytes(b)
        out.writestr(entry, b)
