#!/usr/bin/env bash
# Dựng libdmabufcas1.so và gputest. NDK=<android-ndk-r27c> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p prebuilt
cc="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang"
"$cc" -O2 -Wall -Wextra -Werror -shared -fPIC -fvisibility=hidden \
  -fstack-protector-strong -Wl,-soname,libdmabufcas1.so -Wl,-z,max-page-size=16384 -s heap.c -o prebuilt/libdmabufcas1.so
"$cc" -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -fstack-protector-strong -s test/gputest.c -o prebuilt/gputest \
  -lEGL -lGLESv3 -lnativewindow -lvulkan -lm
