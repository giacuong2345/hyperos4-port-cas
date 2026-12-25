#!/usr/bin/env bash
# Dựng gputest. NDK=<android-ndk-r27c> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p prebuilt
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang" -O2 -Wall -Wextra -Werror \
  -Wno-missing-field-initializers -fstack-protector-strong -s test/gputest.c -o prebuilt/gputest \
  -lEGL -lGLESv3 -lnativewindow -lvulkan -lm
