#!/usr/bin/env python3
"""Lấy app NFC cho chip NXP từ OTA HyperOS 4 chính thức của Xiaomi 14 (houji).

fetch_nfc.py <NQNfcNci.apk ra>

Xiaomi 15 dùng chip NFC của ST nên app trong bản nguồn không nhận chip NXP của cas.
Trong OTA 7 GB, app này nằm gọn ở một đoạn liền 10 MB của payload.bin, nên chỉ tải đoạn
đó. Vị trí và cách nén được ghi cứng theo đúng một bản OTA; SHA-256 ở cuối bảo đảm
file ra là file gốc còn nguyên chữ ký của Xiaomi.
"""
import hashlib
import http.client
import lzma
import os
import re
import sys
import time
import urllib.request

URL = ("https://cdnorg.d.miui.com/OS4.0.2.0.XNCMIXM/"
       "houji_global-ota_full-OS4.0.2.0.XNCMIXM-user-17.0-73cf8572a1.zip")
SHA256 = "6888e64fdde8c0cd5bd84d8f27c9e1b60c14c4c693f56a9c93d5dd7b434a37e4"
SIZE = 19119456
START = 3730929417                    # khối xz đầu tiên, tính từ đầu file zip
BLOBS = (1724332, 1583568, 1507028, 1538432, 2032272, 2061960)
FIRST_BLOCK = 543744                  # khối 4 KiB của product mà các đoạn trên bắt đầu
FILE_AT = 2228559872                  # vị trí của APK trong product.img
# cụm EROFS: z = nén LZ4, p = để nguyên; số khối 4 KiB[/số byte dùng] * số cụm
CLUSTERS = ("z4*60,p1*1,z4*40,p1*2,z4*111,p1*2,z4*47,p1*2,z4*55,p1*1,z4*42,p1*1,z4*3,p1*4,"
            "z4*4,p1*2,z4*12,p1*1,z4*2,p1*19,z4*23,p1*5,z4*27,p1*6,z4*2,p1*1,z4*1,p1*1,z4*8,"
            "p1*35,z4*1,p1*86,z4*1,p1*18,p1/2395*1,p1*189,z4*37,p1*39,z4*4,z2*1")


def download():
    want = sum(BLOBS)
    for wait in (2, 4, 8, 16, 0):
        try:
            req = urllib.request.Request(URL, headers={"Range": f"bytes={START}-{START + want - 1}"})
            with urllib.request.urlopen(req, timeout=60) as r:
                if r.status != 206:   # máy chủ gửi cả 7 GB thì bỏ
                    raise OSError(f"máy chủ trả {r.status} thay vì 206")
                data = r.read()
            if len(data) == want:
                return data
            err = f"nhận {len(data)}/{want} byte"
        except (OSError, http.client.HTTPException) as e:   # đứt giữa chừng là HTTPException
            err = e
        print(f"  tải lại app NFC: {err}", file=sys.stderr)
        time.sleep(wait)
    sys.exit(f"[LOI] fetch_nfc: không tải được {URL}: {err}")


def lz4(src):
    out, i, n = bytearray(), 0, len(src)
    while src[i] == 0:                # EROFS đệm số 0 ở đầu cụm
        i += 1
    while i < n:
        token = src[i]
        i += 1
        length = token >> 4
        if length == 15:
            while True:
                length += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        out += src[i:i + length]
        i += length
        if i >= n:
            break
        back = src[i] | src[i + 1] << 8
        i += 2
        length = (token & 15) + 4
        if length == 19:
            while True:
                length += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        at = len(out) - back
        if back >= length:
            out += out[at:at + length]
        else:
            out += (out[at:] * (length // back + 1))[:length]
    return bytes(out)


def main():
    dst = sys.argv[1]
    if os.path.isfile(dst):
        with open(dst, "rb") as f:
            if hashlib.sha256(f.read()).hexdigest() == SHA256:
                print("  app NFC: dùng bản đã lưu")
                return
    data, image, at = download(), bytearray(), 0
    for size in BLOBS:
        image += lzma.decompress(data[at:at + size])
        at += size
    at, out = FILE_AT - FIRST_BLOCK * 4096, bytearray()
    for kind, blocks, used, count in re.findall(r"([zp])(\d+)(?:/(\d+))?\*(\d+)", CLUSTERS):
        for _ in range(int(count)):
            raw = bytes(image[at:at + 4096 * int(blocks)])
            at += len(raw)
            out += lz4(raw) if kind == "z" else raw[:int(used or len(raw))]
    out = bytes(out[:SIZE])
    if hashlib.sha256(out).hexdigest() != SHA256:
        sys.exit("[LOI] fetch_nfc: app giải ra không đúng mã băm")
    os.makedirs(os.path.dirname(os.path.abspath(dst)), exist_ok=True)
    with open(dst + ".tmp", "wb") as f:
        f.write(out)
    os.replace(dst + ".tmp", dst)
    print(f"  app NFC: đã tải {len(data) >> 20} MB từ OTA của Xiaomi 14")


if __name__ == "__main__":
    main()
