#!/usr/bin/env python3
"""Đóng gói driver GPU Qualcomm 0615.96 (2/2025) thành module KernelSU cho cas.

make.py <thư mục lib64 của vendor Redmi 15 4G (creek)> <file zip ra>

Nguồn: creek_global-ota_full-OS2.0.211.0.VBOMIXM (Android 15), phân vùng vendor.

Chỉ thay OpenGL ES và Vulkan. Các thư viện nền của bộ mới mang tên riêng, nên OpenCL, C2D,
camera và video vẫn dùng bộ 2021 của máy. Thư viện là của Qualcomm/Xiaomi, không để trong repo.
"""
import hashlib
import os
import struct
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
HEAP = b"libdmabufcas1.so"   # heap.c: cấp bộ nhớ qua ION của kernel 4.19
RENAME = {   # cùng độ dài để thay thẳng trong bảng tên
    b"libdmabufheap.so": HEAP,
    b"libgsl.so": b"libg25.so",
    b"libadreno_utils.so": b"libadreno_uti25.so",
    b"libllvm-glnext.so": b"libllvm-gl2025.so",
    b"libllvm-qgl.so": b"libllvm-q25.so",
    b"libadreno_app_profiles.so": b"libadreno_app_profil25.so",
}
FILES = ["egl/eglSubDriverAndroid.so", "egl/libEGL_adreno.so", "egl/libGLESv1_CM_adreno.so", "egl/libGLESv2_adreno.so",
         "hw/vulkan.adreno.so", *(k.decode() for k, v in RENAME.items() if v != HEAP)]
BUILD = b"700cfb7ebe"


def main():
    src, out = sys.argv[1:3]
    data = {}
    for rel in FILES:
        with open(f"{src}/{rel}", "rb") as f:
            d = f.read()
        if d[:5] != b"\x7fELF\x02":
            sys.exit(f"[LOI] {rel} không phải thư viện 64-bit")
        for old, new in RENAME.items():
            d = d.replace(b"\0" + old + b"\0", b"\0" + new + b"\0")
            if old in d.replace(b"YZ" + old, b""):
                sys.exit(f"[LOI] {rel}: còn sót tên {old.decode()}")
        for old, new in RENAME.items():
            rel = rel.replace(old.decode(), new.decode())
        if rel == "libadreno_uti25.so":
            # Gralloc của máy ghi thông tin ảnh theo bản {2,0,0}; bản {4,1,1} của driver này ghi ra y hệt
            # (đã so 37600 cấu hình), chỉ khác số phiên bản. Không đổi thì EGL từ chối mọi vùng ảnh.
            if d.count(struct.pack("<4I", 4, 1, 1, 0)) != 1:
                sys.exit("[LOI] không thấy số phiên bản thông tin ảnh")
            d = d.replace(struct.pack("<4I", 4, 1, 1, 0), struct.pack("<4I", 2, 0, 0, 0))
        data[f"system/vendor/lib64/{rel}"] = d
    if BUILD not in data["system/vendor/lib64/egl/libGLESv2_adreno.so"]:
        sys.exit("[LOI] không phải bản 0615.96")
    with open(f"{HERE}/prebuilt/{HEAP.decode()}", "rb") as f:
        data[f"system/vendor/lib64/{HEAP.decode()}"] = f.read()
    sums = "".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in data.items())
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in sorted(os.listdir(f"{HERE}/module")):
            z.write(f"{HERE}/module/{name}", name)
        z.write(f"{HERE}/prebuilt/gputest", "gputest")
        z.writestr("driver.sha256", sums)
        for n, d in data.items():
            z.writestr(n, d)
    print(f"{out}: {os.path.getsize(out) / 1e6:.1f} MB, {len(data)} thư viện")


if __name__ == "__main__":
    main()
