#!/usr/bin/env python3
"""Gắn white.bin (build từ white.c) vào com.qti.stats.awb.so của cas.

patch_white.py <com.qti.stats.awb.so gốc> <file ra>

Chỉ đổi: chỗ trống cuối .text, kích thước hai phân đoạn tương ứng, và một ô bảng hàm ảo
(GetDualcamOutput) trỏ sang mã mới. Kích thước tệp giữ nguyên.
"""
import hashlib
import os
import struct
import sys

SHA = "0b696223ee56d914e7775ed37278975c27c93a5a42d15656c215e36bea888e1f"
CODE, END, SLOT, OLD = 0x58A00, 0x59000, 0x5A948, 0x29F50
BSS_OLD, BSS_NEW = 0x3180, 0x3400       # vùng nhớ của white.c: 0x5C180, vẫn trong trang .bss cũ


def die(msg):
    sys.exit(f"[LOI] patch_white: {msg}")


def main():
    with open(sys.argv[1], "rb") as f:
        d = bytearray(f.read())
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "prebuilt/white.bin"), "rb") as f:
        code = f.read()
    if hashlib.sha256(d).hexdigest() != SHA:
        die("thư viện cân bằng trắng khác bản đã biết")
    if len(code) % 4 or not 0 < len(code) <= END - CODE or any(d[CODE:END]):
        die("không đủ chỗ trống")
    size, phoff = len(d), struct.unpack_from("<Q", d, 32)[0]
    done = 0
    for o in range(phoff, phoff + 56 * struct.unpack_from("<H", d, 56)[0], 56):
        kind, flags, off, va, _, filesz, memsz, _ = struct.unpack_from("<IIQQQQQQ", d, o)
        if kind == 1 and flags & 1 and off == va and va + filesz == CODE:
            struct.pack_into("<QQ", d, o + 32, CODE + len(code) - va, CODE + len(code) - va)
            done += 1
        elif kind == 1 and flags & 2 and memsz == BSS_OLD:
            struct.pack_into("<Q", d, o + 40, BSS_NEW)
            done += 1
    d[CODE:CODE + len(code)] = code
    entry = struct.pack("<QQQ", SLOT, 0x403, OLD)
    if done != 2 or d.count(entry) != 1:
        die("bố cục thư viện lạ")
    struct.pack_into("<Q", d, d.find(entry) + 16, CODE)
    if len(d) != size:
        die("đổi kích thước tệp")
    with open(f"{sys.argv[2]}.tmp", "wb") as f:
        f.write(d)
    os.replace(f"{sys.argv[2]}.tmp", sys.argv[2])


if __name__ == "__main__":
    main()
