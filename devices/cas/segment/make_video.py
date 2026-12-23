#!/usr/bin/env python3
"""Ghép plugin tách nền video chạy được trên cas.

make_video.py <plugin video gốc của SM8750> <plugin tách nền ảnh từ make_model.py> <plugin ra>

Giữ nguyên phần Java và trình phát của Xiaomi. Lõi AI libSEGModel.so (chỉ chạy trên NPU của
SM8750) được thay bằng bản trong seg_video.cpp, dùng chung thư viện NPU/GPU với tách nền ảnh.
"""
import os
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
D = "lib/arm64-v8a/"
OLD = {f"{D}libSEGModel.so", f"{D}libopencv_core_se.so", f"{D}libopencv_imgproc_se.so"}
KEEP = {f"{D}libfastplayer.so", f"{D}libmiffmpeg_fastplayer.so"}
SHARED = {D + x for x in ("libmace_wrapper.so", "libmace_gpu.so", "libmiaimatting_v3_nova.so", "libvis.so")}


def main():
    video, photo, dst = sys.argv[1:]
    with zipfile.ZipFile(video) as v, zipfile.ZipFile(photo) as p, \
            zipfile.ZipFile(dst + ".tmp", "w", zipfile.ZIP_DEFLATED) as out:
        libs = {n for n in v.namelist() if n.endswith(".so")}
        if libs != OLD | KEEP or not SHARED <= set(p.namelist()):
            sys.exit(f"[LOI] make_video: plugin nguồn đã đổi thư viện: {sorted(libs)}")
        with open(f"{HERE}/prebuilt/libSEGModel.so", "rb") as f:
            core = f.read()
        files = [(i, v.read(i)) for i in v.infolist() if i.filename not in OLD]
        files += [(p.getinfo(n), p.read(n)) for n in sorted(SHARED)]
        files.append((v.getinfo(f"{D}libSEGModel.so"), core))
        for i, data in files:
            info = zipfile.ZipInfo(i.filename, i.date_time)
            info.compress_type, info.external_attr = zipfile.ZIP_DEFLATED, i.external_attr
            out.writestr(info, data)
    os.replace(dst + ".tmp", dst)
    print("  plugin tách nền video: thay lõi AI")


if __name__ == "__main__":
    main()
