#!/usr/bin/env python3
"""Lấy bộ tách nền ảnh và nhận chữ chạy bằng GPU/CPU từ một OTA HyperOS 4 chính thức.

fetch_ai.py <thư mục ra>

Bản nguồn (Xiaomi 15) chỉ kèm mô hình biên dịch riêng cho NPU của SM8750, cas không chạy
được nên mất hiệu ứng chiều sâu ở màn hình khoá. Xiaomi có bản chạy bằng OpenCL cho các
máy tầm trung, trong đó có máy dùng GPU Adreno (amethyst, giống từng byte). Ba file nằm
liền mạch và không nén trong mi_ext nên chỉ cần tải 24 MB. SHA-256 bảo đảm file nguyên gốc.
"""
import hashlib
import http.client
import lzma
import os
import sys
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

URL = ("https://cdnorg.d.miui.com/OS4.0.1.0.XFOMIXM/"
       "emerald_r_global-ota_full-OS4.0.1.0.XFOMIXM-user-17.0-5f10ca66fc.zip")
CHUNK = 512 * 4096                    # mỗi đoạn payload bung ra đúng 2 MiB của mi_ext.img
# khối 4 KiB đầu tiên trong mi_ext.img: (vị trí trong file zip, số byte); đủ CHUNK là không nén
BLOBS = {
    3584: (4818607021, 2095732), 4096: (4820702753, 2097152), 4608: (4822799905, 2097152),
    5120: (4824897057, 2070392), 7168: (4833225301, 2095656), 10752: (4847826109, 2086112),
    11264: (4849912221, 2097152), 11776: (4852009373, 2096264), 12288: (4854105637, 2097152),
    12800: (4856202789, 2090996), 13312: (4858293785, 2091628), 13824: (4860385413, 2090156),
}
# tên -> SHA-256, các đoạn (vị trí trong mi_ext.img, số byte)
FILES = {
    "plugin-segment-segment_v3_gpu-3.taiyi": (
        "71742fd172d1bfb222301fb5fe744988ad849785a747e17c124c006fd2f64e67",
        ((13526 * 4096, 698 * 4096), (58261552, 2701))),
    "segment_model_gpu-1.taiyi.model": (
        "02d93d20acb955acace8ef60a8085da48edbac84d73a1f924095b70c79982629",
        ((3696 * 4096, 5971955),)),
    "plugin-ocr-ocr-1.taiyi": (
        "fd0766029ff9e33dec0dc77339d18974a790264d20f7a71fc8d6c3f16c87418d",
        ((10921 * 4096, 2605 * 4096), (31443248, 424))),
}


def get(url, start, size):
    for wait in (2, 4, 8, 16, 0):
        try:
            req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{start + size - 1}"})
            with urllib.request.urlopen(req, timeout=60) as r:
                if r.status != 206:   # máy chủ gửi cả bản OTA thì bỏ
                    raise OSError(f"máy chủ trả {r.status} thay vì 206")
                data = r.read()
            if len(data) == size:
                return data if size == CHUNK else lzma.decompress(data)
            err = f"nhận {len(data)}/{size} byte"
        except (OSError, http.client.HTTPException, lzma.LZMAError) as e:   # đứt giữa chừng là HTTPException
            err = e
        print(f"  tải lại plugin AI: {err}", file=sys.stderr)
        time.sleep(wait)
    sys.exit(f"[LOI] fetch_ai: không tải được {url}: {err}")


def blob(item):
    first, (start, size) = item
    return first, get(URL, start, size)


def saved(path, sha):
    if not os.path.isfile(path):
        return False
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest() == sha


def main():
    dst = sys.argv[1]
    if all(saved(f"{dst}/{name}", sha) for name, (sha, _) in FILES.items()):
        print("  plugin AI: dùng bản đã lưu")
        return
    with ThreadPoolExecutor(4) as pool:
        image = dict(pool.map(blob, BLOBS.items()))

    def cut(at, size):
        out = bytearray()
        while size:
            first, skip = at // CHUNK * 512, at % CHUNK
            part = image[first][skip:skip + size]
            out += part
            at, size = at + len(part), size - len(part)
        return bytes(out)

    os.makedirs(dst, exist_ok=True)
    for name, (sha, parts) in FILES.items():
        data = b"".join(cut(*p) for p in parts)
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit(f"[LOI] fetch_ai: {name} không đúng mã băm")
        with open(f"{dst}/{name}.tmp", "wb") as f:
            f.write(data)
        os.replace(f"{dst}/{name}.tmp", f"{dst}/{name}")
    print(f"  plugin AI: đã tải {sum(n for _, n in BLOBS.values()) >> 20} MB từ OTA HyperOS 4")


if __name__ == "__main__":
    main()
