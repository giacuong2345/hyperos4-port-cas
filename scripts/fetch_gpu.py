#!/usr/bin/env python3
"""Lấy driver GPU Qualcomm 0819.0 (4/2025) từ firmware chính thức của Meta Quest 2.

fetch_gpu.py <thư mục ra>

Quest 2 cũng dùng kona với Adreno 650 và kernel 4.19. Chín thư viện nằm trong phân vùng vendor (ext4) của
bản 52371960023100150, chỉ cần tải 16 MB trong 1,1 GB. Vị trí ghi cứng theo đúng bản đó; SHA-256 bảo đảm
file còn nguyên gốc dù tải từ nơi lưu trữ của bên thứ ba.
"""
import hashlib
import os
import sys
from concurrent.futures import ThreadPoolExecutor

from fetch_ai import get, saved

URL = "https://files.cocaine.trade/firmware/meta/Quest%202/q2_52371960023100150.zip"
PAGE, STEP = 4096, 512
# khối 4 KiB đầu tiên trong vendor.img: (vị trí trong file zip, số byte), mỗi đoạn bung ra 2 MiB
BLOBS = {
    43520: (1061202778, 571108), 44032: (1061773886, 858080), 44544: (1062631966, 668044),
    48640: (1066889858, 791124), 49152: (1067680982, 771292), 49664: (1068452274, 566884),
    56320: (1076752906, 398248), 56832: (1077151154, 623200), 57856: (1078260290, 515136),
    58368: (1078775426, 690400), 58880: (1079465826, 538820), 59392: (1080004646, 613052),
    59904: (1080617698, 882880), 60416: (1081500578, 958204), 60928: (1082458782, 966396),
    61440: (1083425178, 881468), 61952: (1084306646, 956008), 62464: (1085262654, 869528),
    62976: (1086132182, 910716), 63488: (1087042898, 666428), 64000: (1087709326, 666028),
    64512: (1088375354, 593460),
}
# tên -> số byte, SHA-256, các đoạn (khối đầu, số khối)
FILES = {
    "egl/eglSubDriverAndroid.so": (
        84200, "958138fb717667e101a94f75c4363491828cf0ff24ccc3ec46ab2b06c653baf4",
        ((43654, 21),)),
    "egl/libEGL_adreno.so": (
        39832, "c9968473a1065cd7d0fe54e29a843e0bb261548a4c9bf33513cdd10a98832645",
        ((43675, 10),)),
    "egl/libGLESv1_CM_adreno.so": (
        233824, "553b1a465a9b9f96ae27a1c5c36df2c8f6eacd58c467d6b4042d35ee563d6155",
        ((43685, 58),)),
    "egl/libGLESv2_adreno.so": (
        4319672, "a0d4d099a67d4a0db54ee6b5cd69e15e1787484128667120c7a90d6ae333b316",
        ((43743, 1055),)),
    "hw/vulkan.adreno.so": (
        3274488, "0f316d0331ef5b4ec60d8d3f21a845f47583b14ccaabe54f316e619b9897bd8d",
        ((48712, 800),)),
    "libgsl.so": (
        2185480, "8971ade1009b02ca49a19cde9a78e324b2f7b868253f614c337105bbb669cfb6",
        ((56414, 534),)),
    "libadreno_utils.so": (
        93792, "8bca58979c908b1da4b7caf064c65a5b72eb8ae6989a316e63611b2c1597eb57",
        ((49819, 23),)),
    "libllvm-glnext.so": (
        2486744, "64054b91e804c2e021e28bc1225b205cf754a633850c577db445132ed4ea29fb",
        ((58366, 608),)),
    "libllvm-qgl.so": (
        24447552, "e52264451deb74c86e728b3559b99267eb37b1b0a1973f578d584707767ae49a",
        ((58974, 263), (59235, 1), (59237, 1), (59235, 1), (59238, 1),
         (59235, 1), (59240, 2), (59235, 1), (59242, 5698))),
}


def main():
    dst = sys.argv[1]
    if all(saved(f"{dst}/{name}", sha) for name, (_, sha, _) in FILES.items()):
        print("  driver GPU: dùng bản đã lưu")
        return
    with ThreadPoolExecutor(4) as pool:
        image = dict(zip(BLOBS, pool.map(lambda b: get(URL, *b), BLOBS.values())))
    for name, (size, sha, parts) in FILES.items():
        data = bytearray()
        for first, count in parts:
            for b in range(first, first + count):
                at = b % STEP * PAGE
                data += image[b - b % STEP][at:at + PAGE]
        data = bytes(data[:size])
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit(f"[LOI] fetch_gpu: {name} không đúng mã băm")
        path = f"{dst}/{name}"
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".tmp", "wb") as f:
            f.write(data)
        os.replace(path + ".tmp", path)
    print(f"  driver GPU: đã tải {sum(n for _, n in BLOBS.values()) >> 20} MB từ firmware Quest 2")


if __name__ == "__main__":
    main()
