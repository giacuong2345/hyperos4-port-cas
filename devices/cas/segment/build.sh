#!/usr/bin/env bash
# Build lại prebuilt/ (libmace_wrapper.so chưa có trọng số, make_model.py điền lúc port).
# NDK=<android-ndk-r27c> bash build.sh
# golden.bin: mặt nạ 256x256 của ảnh mẫu trong mace_npu.c, tính bằng mạng gốc.
set -euo pipefail
cd "$(dirname "$0")"
: "${NDK:?}"
bin=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
flags=(-O2 -fPIC -shared -fvisibility=hidden -fstack-protector-strong -Wall -Wextra -Werror
  -Wno-unused-parameter '-Wl,-z,max-page-size=16384' '-Wl,-z,defs' '-Wl,-s')
mkdir -p prebuilt
"$bin/aarch64-linux-android30-clang" "${flags[@]}" -Wl,-soname,libmace_wrapper.so \
  mace_npu.c -o prebuilt/libmace_wrapper.so -llog -lm
"$bin/aarch64-linux-android30-clang++" "${flags[@]}" -std=c++17 -fvisibility-inlines-hidden \
  -static-libstdc++ -Wl,--exclude-libs,ALL -Wl,-soname,libSEGModel.so \
  seg_video.cpp -o prebuilt/libSEGModel.so -Lprebuilt -lmace_wrapper -llog
