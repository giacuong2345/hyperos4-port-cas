#!/bin/sh
# Biên dịch trình cài đặt recovery (ARM64, static). Cần image_specs.h do
# scripts/port.sh sinh ra cho đúng bản build.
set -eu
cd "$(dirname "$0")"
CC=${CC:-aarch64-linux-gnu-gcc}
OUTBIN=${1:-cas-recovery-arm64}
"$CC" -std=c11 -O2 -static -s -DNDEBUG -D_FORTIFY_SOURCE=2 \
 -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 -Werror=implicit-function-declaration \
 -fstack-protector-strong -ffunction-sections -fdata-sections -Wl,--gc-sections \
 -DMINIZ_NO_DEFLATE_APIS -Iminiz -ffile-prefix-map="$PWD"=. -fmacro-prefix-map="$PWD"=. \
 cas_recovery.c miniz/miniz.c miniz/miniz_tinfl.c miniz/miniz_zip.c -o "$OUTBIN"
