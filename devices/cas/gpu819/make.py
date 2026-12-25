#!/usr/bin/env python3
"""Sửa driver GPU Qualcomm 0819.0 (4/2025) của Meta Quest 2 cho cas.

make.py <thư mục từ fetch_gpu.py> <file zip ra>    module KernelSU, thay driver của máy
make.py <thư mục từ fetch_gpu.py> <thư mục ra>     để đưa vào vendor/lib64, nằm cạnh driver của máy

Nguồn: firmware Quest 2 bản 52371960023100150 (Android 14), phân vùng vendor. Quest 2 cũng là kona với
Adreno 650, kernel 4.19 và cấp bộ nhớ qua ION như cas.

Chỉ thay OpenGL ES và Vulkan. Các thư viện nền của bộ mới mang tên riêng, nên OpenCL, C2D,
camera và video vẫn dùng bộ 2021 của máy. Thư viện là của Qualcomm/Meta, không để trong repo.
"""
import hashlib
import os
import struct
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
RENAME = {   # cùng độ dài để thay thẳng trong bảng tên
    b"libgsl.so": b"libg81.so",
    b"libadreno_utils.so": b"libadreno_uti81.so",
    b"libllvm-glnext.so": b"libllvm-gl0819.so",
    b"libllvm-qgl.so": b"libllvm-q81.so",
}
BESIDE = {   # tên khi nằm cạnh driver của máy; hậu tố adr819 là giá trị của ro.hardware.egl và ro.hardware.vulkan
    b"eglSubDriverAndroid.so": b"eglSubDriverAdr0819.so",
    b"libEGL_adreno.so": b"libEGL_adr819.so",
    b"libGLESv1_CM_adreno.so": b"libGLESv1_CM_adr819.so",
    b"libGLESv2_adreno.so": b"libGLESv2_adr819.so",
    b"vulkan.adreno.so": b"vulkan.adr819.so",
}
GLES = "egl/libGLESv2_adreno.so"
VULKAN = "hw/vulkan.adreno.so"
FILES = ["egl/eglSubDriverAndroid.so", "egl/libEGL_adreno.so", "egl/libGLESv1_CM_adreno.so", GLES, VULKAN,
         *(k.decode() for k in RENAME)]
BUILD = b"274d25476a"


def words(*v):
    return struct.pack(f"<{len(v)}I", *v)


# Gralloc của máy ghi thông tin ảnh bản {2,0,0}, driver này cần bản {4,1,2}. Đã so 37600 cấu hình: phần dùng
# chung nằm y chỗ cũ, bản mới chỉ nối thêm 32 byte ở cuối và chỉ đọc khi ảnh ghi từ bản 2 trở lên. Mọi định
# dạng gralloc của máy cấp ra đều giống hệt. Không đổi thì EGL từ chối mọi vùng ảnh và máy đứng ở logo.
META = [(words(4, 1, 2, 0), words(2, 0, 0, 0)),
        (words(0x5282B007, 0x52800049), words(0x5282AC07, 0x52800049))]   # mov w7, 0x1580 thành 0x1560; mov w9, 2
# Lệnh ghi bảng lọc bicubic vào thanh ghi 0xb608-0xb60c. Kernel của Quest cho phép, kernel của máy khoá vùng
# này nên GPU sẽ báo lỗi. Đây là chỗ duy nhất hai danh sách khoá khác nhau. Đổi thành lệnh trống cùng độ dài.
BICUBIC = [(words(0x48B60885, 0, 0x3FD093E8, 0x3F4133DC), words(0x70108005, 0, 0x3FD093E8, 0x3F4133DC))]
# Bộ dịch shader 24 MB vốn chỉ được nạp khi app gặp hiệu ứng mới đầu tiên, làm khựng đúng lúc đang vẽ. Driver gốc
# nạp nó từ lúc máy khởi động rồi mọi app dùng chung, nên cho thư viện này nạp kèm. Mục FLAGS chỉ ghi "liên kết
# ngay", là điều Android luôn làm, nên dùng chỗ đó; tên đặt đè lên một hàm xuất ra mà không ai gọi (bản C2).
# Hai thư viện có vài hàm trùng tên, nên bộ dịch phải tìm hàm của chính nó trước (DF_SYMBOLIC).
SPARE = b"\0_ZN15CompilerContextC2EPN12QGPUCompiler7ContextE\0"
LATE = b"libllvm-q81.so"
NEEDED, STRTAB, FLAGS, BIND_NOW, SYMBOLIC = 1, 5, 30, 8, 2


def dyn(tag, val):
    return struct.pack("<2Q", tag, val)


def preload(d):
    at = d.find(SPARE)
    if d.count(SPARE) != 1 or d.count(dyn(FLAGS, BIND_NOW)) != 1:
        sys.exit("[LOI] không thấy chỗ để nạp sẵn bộ dịch")
    # bảng tên nằm trong đoạn đầu tiên nên vị trí trong file trùng địa chỉ
    dynamic = d.find(dyn(FLAGS, BIND_NOW))
    pos = dynamic
    while struct.unpack_from("<Q", d, pos)[0] != STRTAB:
        pos += 16
    strtab = struct.unpack_from("<Q", d, pos + 8)[0]
    d = d.replace(dyn(FLAGS, BIND_NOW), dyn(NEEDED, at + 1 - strtab))
    return d[:at + 1] + LATE + b"\0" + d[at + 2 + len(LATE):]


PATCH = {"libadreno_uti81.so": META, GLES: BICUBIC, VULKAN: BICUBIC,
         "libllvm-q81.so": [(dyn(FLAGS, BIND_NOW), dyn(FLAGS, BIND_NOW | SYMBOLIC))]}


def convert(src, names):
    """Trả về {tên trong lib64: nội dung đã sửa}."""
    data = {}
    for rel in FILES:
        with open(f"{src}/{rel}", "rb") as f:
            d = f.read()
        if d[:5] != b"\x7fELF\x02":
            sys.exit(f"[LOI] {rel} không phải thư viện 64-bit")
        for old, new in names.items():
            d = d.replace(b"\0" + old + b"\0", b"\0" + new + b"\0")
            if old in d:
                sys.exit(f"[LOI] {rel}: còn sót tên {old.decode()}")
        for old, new in RENAME.items():
            rel = rel.replace(old.decode(), new.decode())
        for old, new in PATCH.get(rel, []):
            if d.count(old) != 1:
                sys.exit(f"[LOI] {rel}: không thấy đúng một chỗ cần vá")
            d = d.replace(old, new)
        if rel == "libllvm-gl0819.so":
            d = preload(d)
        if rel == GLES and BUILD not in d:
            sys.exit("[LOI] không phải bản 0819.0")
        for old, new in names.items():
            rel = rel.replace(old.decode(), new.decode())
        data[rel] = d
    return data


def main():
    src, out = sys.argv[1:3]
    if not out.endswith(".zip"):
        for rel, d in convert(src, {**RENAME, **BESIDE}).items():
            os.makedirs(os.path.dirname(f"{out}/{rel}"), exist_ok=True)
            with open(f"{out}/{rel}", "wb") as f:
                f.write(d)
        return
    data = {f"system/vendor/lib64/{rel}": d for rel, d in convert(src, RENAME).items()}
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
