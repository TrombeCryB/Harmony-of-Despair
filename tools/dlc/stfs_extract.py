#!/usr/bin/env python3
"""Minimal STFS (LIVE/CON/PIRS) reader for Xbox 360 marketplace content.

Block maths ported from ReXGlue/Xenia StfsContainerDevice so the DLC packages of
this Harmony of Despair repack can be unpacked on macOS without the Windows
runtime. Directory listings live in the file table (one 0x1000 block each);
file data lives in the data blocks.

usage: stfs_extract.py <package> <dest-dir|->
"""
import os
import struct
import sys

BLOCK = 0x1000
BLOCKS_PER_HASH = (0xAA, 0xAA * 0xAA, 0xAA * 0xAA * 0xAA)
VD = 0x379


class Stfs:
    def __init__(self, path):
        self.path = path
        self.size = os.path.getsize(path)
        self.f = open(path, 'rb')
        hdr = self.f.read(0x971A)
        if hdr[:4] not in (b'CON ', b'LIVE', b'PIRS'):
            raise ValueError('not an STFS package: %r' % hdr[:4])
        self.header_size = struct.unpack_from('>I', hdr, 0x340)[0]
        self.flags = hdr[VD + 2]
        self.read_only = bool(self.flags & 1)
        self.ft_block_count = struct.unpack_from('<H', hdr, VD + 3)[0]
        self.ft_block_number = int.from_bytes(hdr[VD + 5:VD + 8], 'little')
        self.total_blocks = struct.unpack_from('>I', hdr, VD + 0x1C)[0]
        self.blocks_per_hash_table = 1 if self.read_only else 2
        self.base_offset = (self.header_size + BLOCK - 1) // BLOCK * BLOCK
        if not self.read_only:
            raise ValueError("secondary STFS hash tables are unsupported")
        if not 0 < self.ft_block_count <= self.total_blocks <= self.size // BLOCK:
            raise ValueError("invalid STFS volume size")
        self.ft = self.read_file(self.ft_block_number, BLOCK * self.ft_block_count)

    def block_offset(self, index):
        block = index
        base = BLOCKS_PER_HASH[0]
        for _ in range(3):
            block += ((index + base) // base) * self.blocks_per_hash_table
            if index < base:
                break
            base *= BLOCKS_PER_HASH[0]
        return self.base_offset + (block << 12)

    def chain(self, index, count):
        """Follow level-zero hash records, including fragmented files and tables."""
        seen = set()
        for _ in range(count):
            if not 0 <= index < self.total_blocks or index in seen:
                raise ValueError(f"invalid STFS block chain at {index}")
            seen.add(index)
            yield index
            slot = index % BLOCKS_PER_HASH[0]
            table = self.block_offset(index - slot) - BLOCK
            self.f.seek(table + slot * 24 + 21)
            link = self.f.read(3)
            if len(link) != 3:
                raise ValueError("truncated STFS block link")
            index = int.from_bytes(link, "big")
        if count and index != 0xFFFFFF:
            raise ValueError("STFS chain longer than declared length")

    def tree(self):
        # directory_index is a parent record number in the entire file table.
        # 0xffff denotes the root. Only earlier directories can be parents.
        dirs = {0xFFFF: ()}
        paths = set()
        used = set(self.chain(self.ft_block_number, self.ft_block_count))
        files = []
        for i in range(0, len(self.ft), 64):
            rec = self.ft[i:i + 64]
            length = rec[40] & 63
            if not length:
                continue
            name = rec[:length].decode("ascii")
            parent = int.from_bytes(rec[50:52], "big")
            if (length > 40 or name in (".", "..") or "/" in name or chr(92) in name
                    or not name.isprintable() or parent not in dirs or i // 64 >= 0xFFFF):
                raise ValueError(f"invalid STFS entry {i // 64}: {name!r}")
            parts = dirs[parent] + (name,)
            rel = os.path.join(*parts)
            if len(parts) > 32 or rel.casefold() in paths:
                raise ValueError(f"duplicate or too deep STFS path: {rel}")
            paths.add(rel.casefold())
            if rec[40] & 0x80:
                dirs[i // 64] = parts
                continue
            start = int.from_bytes(rec[47:50], "little")
            size = int.from_bytes(rec[52:56], "big")
            blocks = (size + BLOCK - 1) // BLOCK
            if blocks != int.from_bytes(rec[41:44], "little"):
                raise ValueError(f"invalid allocation for {rel}")
            for block in self.chain(start, blocks):
                if block in used:
                    raise ValueError(f"overlapping STFS allocation for {rel}")
                used.add(block)
            files.append((rel, start, size))
        return files

    def read_file(self, start, length):
        result = bytearray()
        for index in self.chain(start, (length + BLOCK - 1) // BLOCK):
            self.f.seek(self.block_offset(index))
            data = self.f.read(BLOCK)
            if len(data) != BLOCK:
                raise ValueError(f"truncated STFS data block {index}")
            result.extend(data[:length - len(result)])
        return bytes(result)

    def extract(self, dest):
        files = self.tree()
        for rel, start, length in files:
            target = os.path.join(dest, rel)
            parent = os.path.dirname(target)
            if os.path.commonpath([os.path.realpath(dest), os.path.realpath(target)]) != os.path.realpath(dest):
                raise ValueError("path escapes output directory")
            if parent:
                os.makedirs(parent, exist_ok=True)
            with open(target, 'xb') as out:
                out.write(self.read_file(start, length))
        return files


def main():
    pkg, dest = sys.argv[1], sys.argv[2]
    s = Stfs(pkg)
    files = s.tree()
    total = sum(f[2] for f in files)
    print('%-24s files %-4d payload %8d bytes (container %d, %.0f%%)'
          % (os.path.basename(pkg), len(files), total, s.size, 100.0 * total / s.size))
    if dest != '-':
        s.extract(dest)
    else:
        for rel, start, length in files[:8]:
            print('   %-50s %9d' % (rel, length))


if __name__ == '__main__':
    main()
