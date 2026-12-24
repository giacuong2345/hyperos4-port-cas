#!/usr/bin/env python3
"""Cho bộ camera của cas (libmialgoengine.so) gọi qua libmiphone_bokeh_xi15.so.

patch_engine.py <libmialgoengine.so gốc> <file ra>

- Đổi tên thư viện xoá phông trong danh sách cần nạp (cùng độ dài, thư viện mới tự nạp bản gốc).
- Đánh dấu bốn hàm làm đẹp và hàm gộp ảnh khi zoom là "không có ở đây" trong bảng ký hiệu để lời gọi nối sang thư viện
  mới; mã gốc vẫn nằm nguyên chỗ cũ và được thư viện mới gọi lại.
"""
import os
import struct
import sys

OLD, NEW = b"libmiphone_bokeh_proc.so\0", b"libmiphone_bokeh_xi15.so\0"
# tên: địa chỉ mà shim.cpp tính theo
KEEP = {b"_ZN6mialgo14SkinBeautifier6now_msEv": 0x5DD18}
HOOK = {b"_ZN6mialgo14SkinBeautifier17processYUVArcsoftEPNS_13MiImageBufferES2_": 0x5CD84,
        b"_ZN6mialgo14SkinBeautifier24setUi9_BeautyParamsValueEbiiiiiiiiiiiiiii": 0x5BD5C,
        b"_ZN6mialgo21MiaNodeSkinBeautifier13isNodeEnabledEPv": 0x5AEEC,
        b"_ZN6mialgo21MiaNodeSkinBeautifier18updateBeautyParamsEPv": 0x5B460,
        b"_ZN6mialgo2SR13process_stillEPNS_13MiImageBufferES2_jN9almalence4RectEjmPK10ConfigInfoib": 0x9CD9C}


def die(msg):
    sys.exit(f"[LOI] patch_engine: {msg}")


def main():
    with open(sys.argv[1], "rb") as f:
        d = bytearray(f.read())
    shoff, = struct.unpack_from("<Q", d, 40)
    size, count = struct.unpack_from("<HH", d, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * size) for i in range(count)]
    dynsym = next(s for s in sections if s[1] == 11)
    base = sections[dynsym[6]][4]
    if d.count(OLD) != 1:
        die("không thấy đúng một tên thư viện xoá phông")
    at = d.find(OLD)
    if d[at - 1]:
        die("tên thư viện dùng chung đuôi với chuỗi khác")
    d[at:at + len(OLD)] = NEW
    seen = set()
    for o in range(dynsym[4], dynsym[4] + dynsym[5], 24):
        name, info, other, shndx, value, length = struct.unpack_from("<IBBHQQ", d, o)
        name = bytes(d[base + name:d.index(0, base + name)])
        want = {**KEEP, **HOOK}.get(name)
        if want is None:
            continue
        if value != want or not shndx:
            die(f"{name.decode()} ở {value:#x}, cần {want:#x}")
        seen.add(name)
        if name in HOOK:
            struct.pack_into("<IBBHQQ", d, o, struct.unpack_from("<I", d, o)[0], info, other, 0, 0, 0)
    if seen != {**KEEP, **HOOK}.keys():
        die("bộ camera thiếu hàm đã biết")
    with open(f"{sys.argv[2]}.tmp", "wb") as f:
        f.write(d)
    os.replace(f"{sys.argv[2]}.tmp", sys.argv[2])


if __name__ == "__main__":
    main()
