#!/usr/bin/env python3
"""Lấy bản chỉnh loa ngoài của Mi 10S (misound_res_spk.bin); legacy_vendor.py ghép với phần tai nghe của cas.

fetch_speaker.py <file ra>

File gốc của Xiaomi nằm trong vendor chính thức của Mi 10S; TheMuppets lưu nguyên bản. Loa ngoài hai máy dùng
cùng loại chip và cùng bảng cân âm. File bảo vệ loa (cs35l41-*) giới hạn nhiệt và độ rung nên giữ của cas.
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
OUT = "2645f878fa61bdfe71561d11cb24ba0ddbc3ec35b043ada89d8b42a1868457a6"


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


def merge(thyme, cas):
    """Khối SPKD (loa) của Mi 10S, tiếp theo là khối HEAD (tai nghe) và phần còn lại của cas."""
    if thyme[:4] != b"SPKD" or cas[:4] != b"SPKD":
        sys.exit("[LOI] fetch_speaker: không thấy khối SPKD")
    return thyme[:8 + struct.unpack_from("<I", thyme, 4)[0]] + cas[cas.index(b"HEAD"):]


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
