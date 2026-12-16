from pathlib import Path
import sys
import struct
import xxhash

root = Path(sys.argv[1])


def cache(suffix, header, shader):
    b = (root / ("58410A7A" + suffix)).read_bytes()
    assert b.startswith(bytes.fromhex(header))
    i = len(bytes.fromhex(header))
    rows = {}
    while i < len(b):
        (k,) = struct.unpack_from("<Q", b, i)
        start = i
        if shader:
            (flags,) = struct.unpack_from("<I", b, i + 8)
            n = (flags & 0x7FFFFFFF) * 4
            assert 0 < n <= 0xFFFF * 4
            i += 12
        else:
            i += 8
            n = 58
            vs, ps = struct.unpack_from("<Q8xQ", b, i)
            assert vs in shaders and (ps == 0 or ps in shaders)
        assert i + n <= len(b) and k == xxhash.xxh3_64_intdigest(b[i : i + n]), (
            suffix,
            i,
            k,
        )
        assert k not in rows
        rows[k] = b[start : i + n]
        i += n
    assert i == len(b)
    print(suffix, len(rows), "records verified, bytes", len(b))
    return rows, b


shaders, xsh = cache(".xsh", "5845534820201219", True)
pipelines, xpso = cache(".fbo.vk.xpso", "584550530000000020260228", False)
if len(sys.argv) > 2:
    with Path(sys.argv[2]).open("w") as f:
        for name, blob in [("xsh", xsh), ("xpso", xpso)]:
            f.write(
                "static constexpr unsigned char "
                + name
                + "[]={"
                + ",".join(str(x) for x in blob)
                + "};\n"
            )
