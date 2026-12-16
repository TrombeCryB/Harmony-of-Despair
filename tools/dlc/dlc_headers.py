#!/usr/bin/env python3
"""Write XCONTENT_AGGREGATE_DATA header files matching ReXGlue's on-disk layout.

The layout was verified byte-for-byte against a header the runtime itself wrote on
device (dchd_savedata.header, 328 = 0x148 bytes):

  0x000 be32  device_id            (HDD = 1)
  0x004 be32  content_type         (kMarketplaceContent = 2)
  0x008 0x100 display_name         UTF-16BE, null padded
  0x108 42    file_name            ASCII, null padded
  0x132 2     padding
  0x134 4     struct padding (xuid is 8-byte aligned -> offset 0x138)
  0x138 be64  xuid                 (0 for marketplace content)
  0x140 be32  title_id             (0x58410A7A)
  0x144 4     tail padding (sizeof == 0x148)
  0x148 LE32  license_mask         (only written when non-zero)

usage: dlc_headers.py <dlc-package-dir> <out-dir>
"""
import os
import struct
import sys

STRUCT_SIZE = 0x148
TITLE_ID = 0x58410A7A
CONTENT_TYPE_MARKETPLACE = 2
DEVICE_ID_HDD = 1


def license_mask(header_bytes):
    mask = 0
    for i in range(0x10):
        off = 0x22C + i * 0x10
        licensee_id, bits, flags = struct.unpack_from('>QII', header_bytes, off)
        if flags:
            mask |= bits
    return mask


def display_name(header_bytes):
    for off in (0x411, 0x1691):        # english / locale-neutral display name
        raw = header_bytes[off:off + 0x100]
        if raw.strip(b'\0'):
            return raw.decode('utf-16-be', 'ignore').split('\x00')[0].strip()
    return ''


def make_header(pkg_path, name):
    with open(pkg_path, 'rb') as f:
        hdr = f.read(0x971A)
    mask = license_mask(hdr)
    buf = bytearray(STRUCT_SIZE)
    struct.pack_into('>I', buf, 0x000, DEVICE_ID_HDD)
    struct.pack_into('>I', buf, 0x004, CONTENT_TYPE_MARKETPLACE)
    label = (display_name(hdr) or name)[:127]
    buf[0x008:0x108] = label.encode('utf-16-be')[:0xFE].ljust(0x100, b'\0')
    buf[0x108:0x132] = name.encode('ascii')[:42].ljust(42, b'\0')
    # 0x132..0x138 stay zero (padding)
    struct.pack_into('>Q', buf, 0x138, 0)
    struct.pack_into('>I', buf, 0x140, TITLE_ID)
    out = bytes(buf)
    if mask:
        out += struct.pack('<I', mask)
    return out, label, mask


def main():
    src, dest = sys.argv[1], sys.argv[2]
    os.makedirs(dest, exist_ok=True)
    for name in sorted(os.listdir(src)):
        pkg = os.path.join(src, name)
        if not os.path.isfile(pkg):
            continue
        data, label, mask = make_header(pkg, name)
        with open(os.path.join(dest, name + '.header'), 'wb') as out:
            out.write(data)
        print('%-24s %-32s license=0x%08X bytes=%d' % (name, label, mask, len(data)))


if __name__ == '__main__':
    main()
