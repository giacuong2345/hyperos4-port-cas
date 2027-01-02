#!/usr/bin/env python3
"""Lấy bản chỉnh loa ngoài của Mi 10S (misound_res_spk.bin); legacy_vendor.py ghi lại nó theo định dạng của cas.

fetch_speaker.py <file ra>

File gốc của Xiaomi nằm trong vendor chính thức của Mi 10S; TheMuppets lưu nguyên bản. Loa ngoài hai máy dùng
cùng loại chip và cùng bảng cân âm. File bảo vệ loa (cs35l41-*) giới hạn nhiệt và độ rung nên giữ của cas.
Chép nguyên khối của Mi 10S sang thì DSP của cas sập: 44 chế độ (cas có 21 khe) và định dạng mới hơn.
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
OUT = "36c4d70eedf7fb2ed93669bc24ccff99210fdf76c359b196652736970f1799e2"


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
    """{số thứ tự: nguyên khối MODL} của các đường cong lọc âm."""
    out, o = {}, b.index(b"MODL")
    while b[o:o + 4] == b"MODL":
        end = b.index(b"ENDM", o) + 4
        out[struct.unpack_from("<I", b, o + 4)[0]] = b[o:end]
        o = end
    return out


def modes(b):
    """{tên: nội dung} của các chế độ của loa ngoài."""
    out, p = {}, b.index(b"ENDP") + 4
    if b[p:p + 4] == b"NUMM":
        p += 8
    while b[p:p + 4] != b"ENDS":
        size = struct.unpack_from("<I", b, p + 4)[0]
        out[b[p:p + 4]] = b[p + 8:p + 8 + size]
        p += 8 + size
    return out


def block(body, tag):
    """Một khối xử lý (tên, -1, số thứ tự, giá trị) ghi lại theo định dạng của cas (tên, số thứ tự, giá trị)."""
    found = [(body[p + 8:p + 12], body[p + 12:p + 16]) for p in range(0, len(body) - 15, 4)
             if body[p:p + 8] == tag + b"\xff" * 4]
    return b"".join(tag + k + v for k, v in found) + b"EMOD" if found else b""


def number(body, tag, index):
    return struct.unpack("<f", body[body.index(tag + struct.pack("<ii", -1, index)) + 12:][:4])[0]


def merge(thyme, cas):
    """Bộ Harman Kardon của Mi 10S (chín mức nhạc, chín mức phim) theo định dạng của cas; tai nghe giữ nguyên.

    DSP của cas đổi nấc âm lượng ra khe: nhạc 15 -> 0, 14..7 -> 3..10, 6..0 -> 11; phim 15 -> 1, 14..7 -> 12..19,
    6..0 -> 20. Khi chưa ai báo âm lượng nó dùng khe 9, và HAL báo nấc 0. Các khe đó (và 18, ứng với 9) là mức
    thường; khe còn lại nâng tiếng rất nhiều, SpeakerStep.java chỉ chọn khi âm lượng đủ nhỏ. Thiếu một số ở đầu
    file là DSP sập và máy mất tiếng.
    """
    if thyme[:4] != b"SPKD" or cas[:4] != b"SPKD" or cas[24:36] != b"MAXS" + struct.pack("<I", 25) + b"MODL":
        sys.exit("[LOI] fetch_speaker: đầu file có dạng lạ")
    theirs, curve = modes(thyme), curves(thyme)
    amp = b"AMP0" + struct.pack("<if", -1, 1) + b"AMP0" + struct.pack("<if", 0, .9) + b"EMOD"
    limit = b"LMT0" + struct.pack("<if", 0, -.1) + b"EMOD"
    music = [b"NORM"] + [b"EXT%d" % i for i in range(2, 10)]
    movie = [b"MOVI"] + [b"EX%d" % i for i in range(11, 19)]

    def spread(m):  # tám khe theo nấc 14..7
        return [m[1], *m[3:8], m[0], m[8]]

    slots = [music[0], movie[0], music[0], *spread(music), music[0], *spread(movie), movie[0]]
    names = [b"NORM", b"MOVI", b"GAME"] + [b"EXTR"] * 18
    used = {m: int(number(theirs[m], b"MMS0", 0)) for m in slots}
    out = bytearray(cas[:32])
    out += b"".join(curve[k] for k in sorted(set(used.values()))) + b"ENDF"
    struct.pack_into("<I", out, 12, len(out) - 16)
    struct.pack_into("<I", out, 20, len(out) - 16)
    out += b"ENDPNUMM" + struct.pack("<I", len(slots))
    for name, m in zip(names, slots):
        body = theirs[m]
        tone = b"".join(b"MMS0" + struct.pack("<if", i, v) for i, v in ((-1, 1), (0, used[m]), (1, used[m])))
        body = (amp + block(body, b"PBE0") + block(body, b"SBC0") + tone + b"EMOD" + block(body, b"MBC0")
                + limit + b"ENDM")
        out += name + struct.pack("<I", len(body)) + body
    out += b"ENDS"
    struct.pack_into("<I", out, 4, len(out) - 8)
    return bytes(out) + cas[8 + struct.unpack_from("<I", cas, 4)[0]:]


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
