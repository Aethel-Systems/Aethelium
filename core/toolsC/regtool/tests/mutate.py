#!/usr/bin/env python3
# Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
"""mutate.py -- 定向变异器：把 regf 的某个**有意义字段**改坏，供"必须失败"用例。

独立实现：这里只按 docs/AEFS-LAYOUT.md §4.3 与 MAINTAIN D-66 的偏移动手，
**不复用 regtool 的任何代码**（否则就成了"用同一份错误互相印证"）。
用法：mutate.py <kind> <in.regf> <out.regf>
"""
import struct
import sys

import xxhash

PAGE = 4096
HDR = 4096
OFF_TYPE_CODES = 0x08
OFF_CHECKSUM = 0x0C
OFF_ROOT = 0x10
OFF_HIVE_SIZE = 0x18
OFF_RESERVED = 0x20
CELL_FIRST = 0x1000
FREE_BIT = 0x80000000


def seal(buf: bytearray) -> None:
    """D-66：把校验字段置 0，对整块 4096 字节做 XXH3-64，取低 32 位。"""
    seg = bytearray(buf[:HDR])
    seg[OFF_CHECKSUM:OFF_CHECKSUM + 4] = b"\x00\x00\x00\x00"
    struct.pack_into("<I", buf, OFF_CHECKSUM,
                     xxhash.xxh3_64(bytes(seg)).intdigest() & 0xFFFFFFFF)


def walk(buf: bytes):
    out = []
    off = CELL_FIRST
    while off < len(buf):
        raw = struct.unpack_from("<I", buf, off)[0]
        size = raw & 0x7FFFFFFF
        out.append((off, size, bool(raw >> 31)))
        if size == 0:
            break
        off += size
    return out


def find_int32_cell(buf: bytes):
    for off, size, free in walk(buf):
        if free or size < 16:
            continue
        typ, vsize = struct.unpack_from("<II", buf, off + 4)
        if typ == 0x0004 and vsize == 4:
            return off
    return None


def mutate(kind: str, buf: bytearray) -> None:
    root = struct.unpack_from("<Q", buf, OFF_ROOT)[0]
    if kind == "magic":
        buf[0] ^= 0xFF
        seal(buf)
    elif kind == "version":
        struct.pack_into("<I", buf, 0x04, 2)
        seal(buf)
    elif kind == "checksum":
        buf[OFF_CHECKSUM] ^= 0xFF          # 不动字段本身之外的东西
    elif kind == "hive-size":
        struct.pack_into("<Q", buf, OFF_HIVE_SIZE, len(buf) + PAGE)
        seal(buf)
    elif kind == "reserved":
        buf[OFF_RESERVED] ^= 0xFF
        seal(buf)
    elif kind == "bitmap":
        struct.pack_into("<I", buf, OFF_TYPE_CODES, 0xFFFFFFFF)
        seal(buf)
    elif kind == "root-cell-size":
        raw = struct.unpack_from("<I", buf, root)[0]
        struct.pack_into("<I", buf, root, (raw ^ 0xFF) & 0xFFFFFFFF)
    elif kind == "cell-size-overrun":
        raw = struct.unpack_from("<I", buf, root)[0]
        struct.pack_into("<I", buf, root, (raw & 0x7FFFFFFF) + PAGE)
    elif kind == "value-type":
        off = find_int32_cell(buf)
        if off is None:
            raise SystemExit("找不到 INT32 值 cell")
        struct.pack_into("<I", buf, off + 4, 0x0099)
    elif kind == "value-size":
        off = find_int32_cell(buf)
        if off is None:
            raise SystemExit("找不到 INT32 值 cell")
        struct.pack_into("<I", buf, off + 8, 5)      # INT32 声明 5 字节
    elif kind == "list-offset":
        name_len = struct.unpack_from("<H", buf, root + 6)[0]
        sub_off_at = root + 4 + 4 + name_len
        struct.pack_into("<Q", buf, sub_off_at, 0x7FFFFFF0)
    elif kind == "truncate":
        del buf[-PAGE:]
    else:
        raise SystemExit("未知变异：%s" % kind)


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    kind, src, dst = sys.argv[1], sys.argv[2], sys.argv[3]
    with open(src, "rb") as fh:
        buf = bytearray(fh.read())
    if buf[:4] != b"regf":
        print("输入不是 regf：%s" % src, file=sys.stderr)
        return 1
    mutate(kind, buf)
    with open(dst, "wb") as fh:
        fh.write(buf)
    return 0


if __name__ == "__main__":
    sys.exit(main())
