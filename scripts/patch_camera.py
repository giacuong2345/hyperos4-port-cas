#!/usr/bin/env python3
"""Vá app MiuiCamera (HyperOS 3) để chạy trên framework Android 17.

patch_camera.py <MiuiCamera.apk vào> <apk ra>

App dựng StreamConfigurationMap bằng reflection với 18 tham số. Android 17 thêm bộ
ba heicUltraHDR nên hàm dựng có 21 tham số, app không tìm thấy, nhận danh sách cỡ
ảnh rỗng rồi không mở được camera. Bản vá sửa tại chỗ, không đổi kích thước dex và
APK, nên khối chữ ký, căn lề và các file khác giữ nguyên.
"""
import hashlib
import re
import struct
import sys
import zlib

CLS = b"Lcom/xiaomi/compat/camera2/CameraConstructCompat;"
FN = b"getStreamConfigurationMap"


def die(msg):
    sys.exit(f"[LOI] patch_camera: {msg}")


def uleb(d, o):
    r = s = 0
    while True:
        b = d[o]
        o += 1
        r |= (b & 127) << s
        s += 7
        if b < 128:
            return r, o


def code_offset(d):
    """Vị trí mã lệnh (đơn vị 2 byte đầu tiên) và số đơn vị của FN trong CLS."""
    def u32(o):
        return struct.unpack_from("<I", d, o)[0]

    _, so, _, to, _, _, _, _, _, mo, cn, co = struct.unpack_from("<12I", d, 0x38)

    def string(i):
        _, o = uleb(d, u32(so + 4 * i))
        return bytes(d[o:d.index(b"\0", o)])

    for i in range(cn):
        if string(u32(to + 4 * u32(co + 32 * i))) != CLS:
            continue
        o = u32(co + 32 * i + 24)
        sizes = []
        for _ in range(4):
            v, o = uleb(d, o)
            sizes.append(v)
        for _ in range(2 * (sizes[0] + sizes[1])):
            _, o = uleb(d, o)
        idx = 0
        for _ in range(sizes[2]):
            v, o = uleb(d, o)
            idx += v
            _, o = uleb(d, o)
            code, o = uleb(d, o)
            if string(u32(mo + 8 * idx + 4)) == FN:
                return code + 16, u32(code + 12)
    return None


def patch_dex(d):
    d = bytearray(d)
    found = code_offset(d)
    if not found:
        return None
    base, units = found
    if units != 305:
        die("mã của app camera khác bản đã biết, cần xem lại cách vá")

    def get(at, n):
        return bytes(d[base + 2 * at:base + 2 * (at + n)])

    def put(at, new, room):
        """Ghi lệnh vào [at, at+room), phần thừa điền nop."""
        if len(new) > 2 * room:
            die("bản vá dài hơn chỗ trống")
        d[base + 2 * at:base + 2 * (at + room)] = new.ljust(2 * room, b"\0")

    def expect(at, text):
        want = bytes.fromhex(text)
        if get(at, len(want) // 2) != want:
            die(f"lệnh tại 0x{at:x} khác bản đã biết")

    def const16(reg, val):
        return bytes([0x13, reg]) + struct.pack("<H", val)

    def aput(val, arr, idx):
        return bytes([0x4D, val, arr, idx])

    def goto(units):
        return bytes([0x28, units & 0xFF])

    expect(0x08, "13051200")          # v5 = 18: số tham số
    expect(0x26, "38025100")          # if (!isAndroidU) nhảy tới nhánh Android 13
    expect(0x28, "2352")              # new Class[v5]
    expect(0x66, "1c16")              # HighSpeedVideoConfiguration[].class
    expect(0x6A, "1c16")              # ReprocessFormatsMap.class
    expect(0x70, "6216")              # Boolean.TYPE
    expect(0x76, "283f")
    expect(0xB5, "13160000")          # v22 = null
    expect(0xE6, "4d1602084d1602074d1602064d23020313031000")
    expect(0xF0, "4d240203")
    expect(0xF2, "7701")
    expect(0xF6, "13041100")

    stream, duration = get(0x2A, 2), get(0x2E, 2)
    high_speed, reprocess, boolean = get(0x66, 2), get(0x6A, 2), get(0x70, 2)
    if get(0x5A, 2) != stream or get(0x5E, 2) != duration:
        die("thứ tự tham số khác bản đã biết")

    put(0x08, const16(5, 21), 2)
    # Bỏ nhánh Android 13 để lấy chỗ ghi thêm ba phần tử (máy luôn là Android 17).
    put(0x26, b"", 2)
    tail = b""
    for idx, kind in ((15, stream), (16, duration), (17, duration),
                      (18, high_speed), (19, reprocess), (20, boolean)):
        tail += const16(21, idx) + kind + aput(22, 2, 21)
    at, end = 0x66, 0xB5
    tail += goto(end - at - len(tail) // 2)
    put(at, tail, end - at)
    # Ba phần tử null 12..14 vốn đã là null; dùng chỗ đó để đổi chỉ số 15,16,17 -> 18,19,20.
    put(0xE6, const16(3, 18) + aput(35, 2, 3) + const16(3, 19), 10)
    put(0xF6, const16(4, 20), 2)

    d[12:32] = hashlib.sha1(d[32:]).digest()
    d[8:12] = struct.pack("<I", zlib.adler32(d[12:]))
    return bytes(d)


def deflate_exact(data, size):
    """Nén data thành đúng size byte, chèn khối rỗng để lấp chỗ thừa."""
    for mem in (9, 8):
        for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED):
            c = zlib.compressobj(9, zlib.DEFLATED, -15, mem, strategy)
            out = c.compress(data) + c.flush(zlib.Z_SYNC_FLUSH)
            pad = size - len(out)
            # khối rỗng 5 byte, kết thúc bằng 03 00 (2 byte) hoặc 01 0000 ffff (5 byte);
            # mỗi khối huffman rỗng rồi về lề byte chiếm 1 + 5 byte
            for six in range(5):
                for end in (b"\x03\0", b"\x01\0\0\xff\xff"):
                    rest = pad - len(end) - 6 * six
                    if rest >= 0 and rest % 5 == 0:
                        # 02 00: khối huffman cố định rỗng (10 bit) + khối stored rỗng
                        res = out + b"\x02\0\0\0\xff\xff" * six \
                            + b"\0\0\0\xff\xff" * (rest // 5) + end
                        if zlib.decompress(res, -15) != data:
                            die("dữ liệu nén lại không khớp")
                        return res
    die(f"nén lại dài hơn bản gốc ({len(out)} > {size})")


def main(src, dst):
    with open(src, "rb") as f:
        a = bytearray(f.read())
    end = a.rfind(b"PK\5\6")
    count, _, p = struct.unpack_from("<HII", a, end + 10)
    done = 0
    for _ in range(count):
        flags, method = struct.unpack_from("<HH", a, p + 8)
        csize, usize = struct.unpack_from("<II", a, p + 20)
        nlen, elen, clen = struct.unpack_from("<HHH", a, p + 28)
        name = bytes(a[p + 46:p + 46 + nlen])
        lho = struct.unpack_from("<I", a, p + 42)[0]
        if re.fullmatch(rb"classes\d*\.dex", name):
            ln, le = struct.unpack_from("<HH", a, lho + 26)
            start = lho + 30 + ln + le
            raw = bytes(a[start:start + csize])
            dex = zlib.decompress(raw, -15) if method == 8 else raw
            new = patch_dex(dex) if CLS in dex else None
            if new:
                assert len(new) == usize
                a[start:start + csize] = deflate_exact(new, csize) if method == 8 else new
                crc = struct.pack("<I", zlib.crc32(new))
                a[p + 16:p + 20] = crc
                if flags & 8:
                    dd = start + csize
                    dd += 4 if a[dd:dd + 4] == b"PK\7\x08" else 0
                    a[dd:dd + 4] = crc
                if a[lho + 14:lho + 18] != b"\0\0\0\0":
                    a[lho + 14:lho + 18] = crc
                done += 1
        p += 46 + nlen + elen + clen
    if done != 1:
        die(f"cần đúng 1 dex có {CLS.decode()}, thấy {done}")
    with open(dst, "wb") as f:
        f.write(a)


if __name__ == "__main__":
    main(*sys.argv[1:3])
