#!/usr/bin/env python3
"""Dựng mạng sửa độ sâu cho GPU của cas từ mô hình NPU của Xiaomi 15.

make_depth.py <dualcam_caputre_h512w512_quan16.dlc> <thư viện vào> <thư viện ra>

Mạng chỉ gồm tích chập, cộng, ghép và phóng ảnh. depth_net.bin là khung MNN của mạng đó, chưa
có trọng số; script giải trọng số int8 trong file gốc ra float16 rồi điền vào khung, và đặt
kết quả vào chỗ chờ trong thư viện. Mã băm cố định: file gốc đổi là build dừng.
"""
import hashlib
import io
import json
import os
import struct
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SHA = "0f89b1ee6bbe84cce20833959d7ecf23dc339abf2793064acb48b93bac4caf42"
SLOT = b"MNNDEPTHSLOT0001"


def die(msg):
    sys.exit(f"[LOI] make_depth: {msg}")


def unmask(d):
    """XOR 0xFA xen kẽ từng khối 64 byte, theo đoạn 32000 byte; đoạn cuối che toàn bộ."""
    table, out, n = bytes(b ^ 0xFA for b in range(256)), bytearray(d), 32000
    last = (len(d) - 1) // n
    for c in range(last):
        if c == 0 or c % 2:
            for i in range(c * n + 64, c * n + n, 128):
                out[i:i + 64] = out[i:i + 64].translate(table)
    out[last * n:] = out[last * n:].translate(table)
    return bytes(out)


class Table:   # đọc flatbuffer tối thiểu
    def __init__(self, b, p):
        self.b, self.p = b, p
        v = p - struct.unpack_from("<i", b, p)[0]
        n = struct.unpack_from("<H", b, v)[0]
        self.f = struct.unpack_from(f"<{(n - 4) // 2}H", b, v + 4)

    def at(self, i):
        return self.p + self.f[i] if i < len(self.f) and self.f[i] else 0

    def ref(self, i):
        return self.at(i) + struct.unpack_from("<I", self.b, self.at(i))[0]

    def get(self, i, fmt, default=0):
        return struct.unpack_from(fmt, self.b, self.at(i))[0] if self.at(i) else default

    def raw(self, i):
        o = self.ref(i)
        return self.b[o + 4:o + 4 + struct.unpack_from("<I", self.b, o)[0]]

    def tables(self, i):
        o = self.ref(i)
        for k in range(struct.unpack_from("<I", self.b, o)[0]):
            q = o + 4 + 4 * k
            yield Table(self.b, q + struct.unpack_from("<I", self.b, q)[0])


def graph(data):
    b = data[8:]
    return next(Table(b, struct.unpack_from("<I", b)[0]).tables(0))


def half(x):   # float16, cắt về phía 0 như bộ chuyển của MNN
    h = struct.unpack("<H", struct.pack("<e", x))[0]
    if abs(struct.unpack("<e", struct.pack("<H", h))[0]) > abs(x):
        h -= 1
    return h


def build(dlc):
    try:
        z = zipfile.ZipFile(io.BytesIO(unmask(dlc)))
        model, params = z.read("model"), z.read("model.params")   # tự kiểm CRC
    except (zipfile.BadZipFile, KeyError) as e:
        die(f"mô hình không còn dạng đã biết: {e}")
    data = {t.raw(0).decode(): t.raw(1) for t in graph(params).tables(1)}
    quant = {}
    for t in graph(model).tables(2):
        name = t.raw(1).decode()
        if name not in data:
            continue
        o = t.ref(3)
        dims = struct.unpack_from(f"<{struct.unpack_from('<I', t.b, o)[0]}I", t.b, o + 4)
        q = Table(t.b, t.ref(5))
        if q.at(3):
            axis = Table(t.b, q.ref(3))
            scales = [e.get(3, "<f") for e in axis.tables(1)]
            zero = [e.get(4, "<i") for e in axis.tables(1)]
        else:
            e = Table(t.b, q.ref(2))
            scales, zero = [e.get(3, "<f")], [e.get(4, "<i")]
        quant[name] = dims, scales, zero
    with open(f"{HERE}/depth_net.bin", "rb") as f:
        net = zlib.decompress(f.read())
    size = struct.unpack_from("<I", net)[0]
    layout, out = json.loads(net[4:4 + size]), bytearray(net[4 + size:])
    for name, kind, at in layout:
        dims, sc, zp = quant[name]
        if kind == "b":
            v = struct.unpack(f"<{dims[0]}{'i' if len(data[name]) == 4 * dims[0] else 'B'}", data[name])
            struct.pack_into(f"<{dims[0]}f", out, at,
                             *((x + zp[k % len(sc)]) * sc[k % len(sc)] for k, x in enumerate(v)))
            continue
        h, w, ci, co = dims   # trọng số xếp h, w, vào, ra; hệ số theo kênh ra
        v = struct.unpack(f"<{h * w * ci * co}{'B' if len(sc) == 1 else 'b'}", data[name])
        ks = [{x: half(float(struct.unpack("<f", struct.pack("<f", (x + zp[k % len(sc)]) * sc[k % len(sc)]))[0]))
               for x in set(v[k::co])} for k in range(co)]
        r = []
        if kind == "oihw":
            for o in range(co):
                for i in range(ci):
                    r += [ks[o][x] for x in v[i * co + o::ci * co]]
        else:
            for i in range(ci):
                for o in range(co):
                    r += [ks[o][x] for x in v[i * co + o::ci * co]]
        struct.pack_into(f"<{len(r)}H", out, at, *r)
    return bytes(out)


def main():
    src, lib, dst = sys.argv[1:4]
    with open(src, "rb") as f:
        net = build(f.read())
    if hashlib.sha256(net).hexdigest() != SHA:
        die(f"mạng dựng ra khác bản đã thử: {hashlib.sha256(net).hexdigest()}")
    with open(lib, "rb") as f:
        so = bytearray(f.read())
    at = so.find(SLOT)
    if at < 0 or so.find(SLOT, at + 1) >= 0 or struct.unpack_from("<I", so, at + 16)[0] != len(net):
        die("thư viện không có đúng một chỗ chờ mô hình")
    so[at:at + len(net)] = net
    with open(f"{dst}.tmp", "wb") as f:
        f.write(so)
    os.replace(f"{dst}.tmp", dst)
    print(f"  mạng sửa độ sâu: {len(net) >> 10} KB")


if __name__ == "__main__":
    main()
