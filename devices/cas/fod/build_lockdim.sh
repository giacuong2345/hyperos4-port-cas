#!/usr/bin/env bash
# Build lại lockdim.o. NDK=<android-ndk-r27c> bash build_lockdim.sh
set -euo pipefail
cd "$(dirname "$0")"
: "${NDK:?}"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" --target=aarch64-linux-android30 -Oz -ffreestanding \
  -fPIC -mcmodel=tiny -mbranch-protection=standard -fno-stack-protector -fno-unwind-tables \
  -fno-asynchronous-unwind-tables -fvisibility=hidden -Wall -Wextra -Werror -c lockdim.c -o lockdim.o
