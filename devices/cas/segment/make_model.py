#!/usr/bin/env python3
"""Tính mô hình tách nền 8 bit cho NPU của cas từ mô hình GPU gốc, ghi vào libmace_wrapper.so.

make_model.py <plugin .taiyi gốc> <mô hình .taiyi.model gốc> <plugin .taiyi ra>

Mô hình gốc (seg.minn) là mạng 256 phép với trọng số float16. layout.json giữ cấu trúc mạng,
hệ số lượng tử của từng lớp (đo trên 90 ảnh nền) và vị trí trọng số trong file gốc. Trọng số
thành int8 theo từng kênh, độ lệch thành int32, đúng cách NNAPI quy định cho CONV_2D.
Kết quả có mã băm cố định nên file gốc đổi là build dừng.
"""
import hashlib
import io
import json
import os
import re
import struct
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SHA = "70d1595f580b01274c9deb499bb5d287409eb2d31d3587f24d2b88b00da97783"
LIB = "lib/arm64-v8a/libmace_wrapper.so"
GPU = "lib/arm64-v8a/libmace_gpu.so"


def f32(x):
    return struct.unpack("<f", struct.pack("<f", x))[0]


def nearest(x):   # làm tròn nửa ra xa 0
    return int(x + 0.5) if x >= 0 else -int(0.5 - x)


def weights(minn):
    """1 MiB đầu của phần mạng bị XOR với một chuỗi 16 byte; sau đó là len, mạng, len, trọng số."""
    head = 76
    key = b"1234566666666666" * 65536
    body = (int.from_bytes(minn[head:head + len(key)], "little") ^
            int.from_bytes(key, "little")).to_bytes(len(key), "little") + minn[head + len(key):]
    net = struct.unpack_from("<Q", body)[0]
    size = struct.unpack_from("<Q", body, 8 + net)[0]
    if net > len(body) or 16 + net + size > len(body):
        sys.exit("[LOI] make_model: seg.minn không còn dạng đã biết")
    return body[16 + net:16 + net + size]


def build(raw):
    with open(f"{HERE}/layout.json") as f:
        net = json.load(f)
    blob = bytearray()

    def put(data):
        blob.extend(bytes(-len(blob) % 16))
        blob.extend(data)
        return len(blob) - len(data)

    recs = [None] * len(net["tensors"])

    def rec(i, kind, dims, scale, zero=0, at=-1, size=0, scales_at=-1, scales=0):
        recs[i] = struct.pack("<II4IfiiIiI", kind, len(dims), *(dims + [0] * (4 - len(dims))),
                              scale, zero, at, size, scales_at, scales)

    for i, t in enumerate(net["tensors"]):
        if len(t) == 3 and isinstance(t[0], list):
            rec(i, 0, *t)
    ops = b""
    for op in net["ops"]:
        code, out, ins, p = op[:4]
        ops += struct.pack("<III8I5i", code, len(ins), out, *(ins + [0] * (8 - len(ins))), *p)
        if len(op) == 4:
            continue
        w_at, b_at = op[4]
        n, c, h, w = net["tensors"][ins[1]]
        per = c * h * w
        val = struct.unpack_from(f"<{n * per}e", raw, w_at)
        bias = struct.unpack_from(f"<{n}e", raw, b_at)
        s_in = f32(net["tensors"][ins[0]][1])
        q, scales, b_q, b_scales = bytearray(), [], [], []
        for k in range(n):
            part = val[k * per:(k + 1) * per]
            s = f32(max(map(abs, part)) / 127) or 1.0
            scales.append(s)
            inv = f32(1 / s)
            for y in range(h * w):          # OIHW -> OHWI
                q += struct.pack(f"<{c}b", *(max(-127, min(127, nearest(f32(v * inv))))
                                             for v in part[y::h * w]))
            b_scales.append(f32(s_in * s))
            b_q.append(nearest(bias[k] / (s_in * s)))
        at = put(q)
        s_at = put(struct.pack(f"<{n}f", *scales)) if n > 1 else -1
        rec(ins[1], 1, [n, h, w, c], scales[0], 0, at, len(q), s_at, n)
        data = struct.pack(f"<{n}i", *b_q)
        at = put(data)
        s_at = put(struct.pack(f"<{n}f", *b_scales)) if n > 1 else -1
        rec(ins[2], 2, [n], b_scales[0], 0, at, len(data), s_at, n)
    head = struct.pack("<4sIIIII", b"MV66", 1, len(recs), len(net["ops"]),
                       net["input"], net["output"]) + b"".join(recs) + ops
    return head + bytes(-len(head) % 16) + bytes(blob)


def main():
    plugin, model, dst = sys.argv[1:]
    with zipfile.ZipFile(model) as z:
        out = build(weights(z.read("seg.minn")))
    if hashlib.sha256(out).hexdigest() != SHA:
        sys.exit(f"[LOI] make_model: mô hình tính ra khác bản đã kiểm ({hashlib.sha256(out).hexdigest()})")
    with open(f"{HERE}/prebuilt/libmace_wrapper.so", "rb") as f:
        lib = bytearray(f.read())
    slot = [m.start() for m in re.finditer(rb"MV66SLOT" + struct.pack("<I", len(out)), lib)]
    if len(slot) != 1 or any(lib[slot[0] + 12:slot[0] + len(out)]):
        sys.exit("[LOI] make_model: thư viện NPU không có chỗ trống cho mô hình")
    lib[slot[0]:slot[0] + len(out)] = out
    buf = io.BytesIO()
    with zipfile.ZipFile(plugin) as src, zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for i in src.infolist():
            data = src.read(i)
            info = zipfile.ZipInfo(i.filename, i.date_time)
            info.compress_type, info.external_attr = zipfile.ZIP_DEFLATED, i.external_attr
            if i.filename == LIB:
                gpu = zipfile.ZipInfo(GPU, i.date_time)
                gpu.compress_type, gpu.external_attr = info.compress_type, info.external_attr
                z.writestr(gpu, data)
                data = bytes(lib)
            z.writestr(info, data)
    with open(dst + ".tmp", "wb") as f:
        f.write(buf.getvalue())
    os.replace(dst + ".tmp", dst)
    print(f"  plugin tách nền: thêm mô hình NPU {len(out) >> 10} KB")


if __name__ == "__main__":
    main()
