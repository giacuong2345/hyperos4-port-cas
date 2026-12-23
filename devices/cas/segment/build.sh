#!/usr/bin/env bash
# Build lại prebuilt/libmace_wrapper.so (chưa có trọng số, make_model.py điền lúc port).
# NDK=<android-ndk-r27c> bash build.sh
# golden.bin: mặt nạ 256x256 của ảnh mẫu trong mace_npu.c, tính bằng mạng gốc.
set -euo pipefail
cd "$(dirname "$0")"
: "${NDK:?}"
mkdir -p prebuilt
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang" -O2 -fPIC -shared \
  -fvisibility=hidden -fstack-protector-strong -Wall -Wextra -Werror -Wno-unused-parameter \
  -Wl,-soname,libmace_wrapper.so -Wl,-z,max-page-size=16384 -Wl,-z,defs -Wl,-s \
  mace_npu.c -o prebuilt/libmace_wrapper.so -llog -lm
