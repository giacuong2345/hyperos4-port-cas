#!/usr/bin/env python3
"""Lấy bản chỉnh loa ngoài của Mi 10S (misound_res_spk.bin); legacy_vendor.py ghi lại nó theo định dạng của cas.

fetch_speaker.py <file ra>

File gốc của Xiaomi nằm trong vendor chính thức của Mi 10S; TheMuppets lưu nguyên bản. Loa ngoài hai máy dùng
cùng loại chip và cùng bảng cân âm. File bảo vệ loa (cs35l41-*) giới hạn nhiệt và độ rung nên giữ của cas.
Chép nguyên khối của Mi 10S sang thì DSP của cas mất tiếng: định dạng đó mới hơn (NUMM, MODU, OAL1...).
"""
import hashlib
import os
import struct
import sys
import time
import urllib.request

URL = ("https://raw.githubusercontent.com/TheMuppets/proprietary_vendor_xiaomi_thyme/"
       "192baed19c284d173f8901cd73a02f29c0ccc42b/proprietary/vendor/lib/rfsa/adsp/misound_res_spk.bin")
THYME = "cc5c01e6614408a5a6a1f172ddde6d0d73542c89a3178a149aa50e184568882a"
CAS = "311e27ab1f52b6b4224a18a4a07dcd08c485adfcd8e776a22edb7a74c9271eef"
OUT = "b7ff81a7af6bb7b94cc27efaa0231d6107eac4334f409eb13cb5b3184c2223bb"


def save(path, data):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path + ".tmp", "wb") as f:
        f.write(data)
    os.replace(path + ".tmp", path)


def download():
    for wait in (2, 4, 8, 16, 0):
        try:
            with urllib.request.urlopen(URL, timeout=60) as r:
                return r.read()
        except OSError as e:
            err = e
        time.sleep(wait)
    sys.exit(f"[LOI] fetch_speaker: không tải được ({err})")


def load(path, sha):
    with open(path, "rb") as f:
        data = f.read()
    if hashlib.sha256(data).hexdigest() != sha:
        sys.exit(f"[LOI] fetch_speaker: {path} khác bản đã kiểm tra")
    return data


def curves(b):
    """{tần số lấy mẫu: (vị trí bộ lọc, số bộ lọc)} của mô hình đầu tiên."""
    out, end = {}, b.index(b"ENDM")
    o = b.index(b"SMPR")
    while 0 <= o < end:
        rate, count = struct.unpack_from("<I", b, o + 4)[0], struct.unpack_from("<I", b, o + 12)[0]
        if b[o + 8:o + 12] != b"NSOS" or b[o + 16:o + 20] != b"COEF" or b[o + 20 + 24 * count:][:4] != b"SCAL":
            sys.exit("[LOI] fetch_speaker: khối lọc âm có dạng lạ")
        out[rate] = o + 20, count
        o = b.find(b"SMPR", o + 20 + 24 * count)
    return out


def params(block, tag):
    """Các cặp (số thứ tự, giá trị) của một khối xử lý trong định dạng mới: tên, -1, số thứ tự, giá trị."""
    return [(block[p + 8:p + 12], block[p + 12:p + 16]) for p in range(0, len(block) - 15, 4)
            if block[p:p + 8] == tag + b"\xff" * 4]


def merge(thyme, cas):
    """File của cas với âm sắc, tiếng trầm và bộ nén 5 dải của Mi 10S; phần tai nghe giữ nguyên."""
    if thyme[:4] != b"SPKD" or cas[:4] != b"SPKD":
        sys.exit("[LOI] fetch_speaker: không thấy khối SPKD")
    out = bytearray(cas)
    theirs = curves(thyme)
    for rate, (o, count) in curves(cas).items():
        src, n = theirs[rate]
        if n > count:
            sys.exit("[LOI] fetch_speaker: Mi 10S dùng nhiều bộ lọc hơn cas")
        # thiếu thì thêm bộ lọc rỗng (tín hiệu đi thẳng) để số bộ lọc như cũ
        out[o:o + 24 * count] = thyme[src:src + 24 * n] + struct.pack("<6f", 1, 0, 0, 1, 0, 0) * (count - n)
    start = thyme.index(b"NORM")
    normal = thyme[start + 8:thyme.index(b"ENDM", start)]
    bass = dict(params(normal, b"PBE0"))
    bass[struct.pack("<I", 1)] = struct.pack("<f", -160)  # mọi file định dạng cũ đều để mức này
    end = 8 + struct.unpack_from("<I", cas, 4)[0]
    p = out.index(b"ENDP")
    for q in range(p, end - 11, 4):
        if out[q:q + 4] == b"PBE0":
            out[q + 8:q + 12] = bass[bytes(out[q + 4:q + 8])]
    comp = b"".join(b"MBC0" + k + v for k, v in params(normal, b"MBC0")) + b"EMOD"
    p += 4
    new = out[:p]
    while out[p:p + 4] != b"ENDS":  # NORM, MOVI, GAME: tên, độ dài, các khối xử lý
        size = struct.unpack_from("<I", out, p + 4)[0]
        body = out[p + 8:p + 8 + size]
        k = body.index(b"LMT0")
        new += out[p:p + 4] + struct.pack("<I", size + len(comp)) + body[:k] + comp + body[k:]
        p += 8 + size
    new += b"ENDS"
    new[4:8] = struct.pack("<I", len(new) - 8)
    return bytes(new) + cas[end:]


def main():
    path = sys.argv[1]
    if os.path.isfile(path):
        print("  loa Mi 10S: dùng bản đã lưu")
    else:
        save(path, download())
        print("  loa Mi 10S: đã tải")
    load(path, THYME)


if __name__ == "__main__":
    main()
