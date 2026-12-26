#!/usr/bin/env bash
# Build lại prebuilt/libmiphone_bokeh_xi15.so (chưa có trọng số, make_depth.py điền lúc port).
# NDK=<android-ndk-r27c> MNN=<mã nguồn MNN 3.2.0> CAS=<vendor/lib64 của ROM gốc> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
: "${NDK:?}" "${MNN:?}" "${CAS:?}"
bin=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin cc=$bin/aarch64-linux-android30-clang
if [ ! -f "$MNN/b64/libMNN.a" ]; then
  cmake -S "$MNN" -B "$MNN/b64" -G Ninja -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
    -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cc++" -DCMAKE_ASM_COMPILER="$cc" \
    -DCMAKE_AR="$bin/llvm-ar" -DCMAKE_RANLIB="$bin/llvm-ranlib" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DMNN_BUILD_SHARED_LIBS=OFF -DMNN_SEP_BUILD=OFF \
    -DMNN_OPENCL=ON -DMNN_ARM82=ON -DMNN_BUILD_TOOLS=OFF -DMNN_KLEIDIAI=OFF \
    -DCMAKE_CXX_FLAGS='-fvisibility=hidden -ffunction-sections -fdata-sections -g0' \
    -DCMAKE_C_FLAGS='-ffunction-sections -fdata-sections -g0'
  ninja -C "$MNN/b64" MNN
fi
mkdir -p prebuilt
# SkinBeautifier::now_ms để ngỏ, lấy từ libmialgoengine.so lúc nạp
out=${OUT:-prebuilt/libmiphone_bokeh_xi15.so}
"$cc++" -O3 -std=c++17 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden -fstack-protector-strong \
  -Wall -Wextra -Werror -Wno-unused-parameter ${EXTRA:-} -I"$MNN/include" -I"$MNN/3rd_party/OpenCLHeaders" shim.cpp blur.cpp depth.cpp skin.cpp skin_net.cpp skin_touch.cpp enhance.cpp enhance_gpu.cpp strand.cpp settle.cpp merge.cpp -o "$out" \
  -Wl,--whole-archive "$MNN/b64/libMNN.a" -Wl,--no-whole-archive -Wl,--exclude-libs,ALL -static-libstdc++ -l:libunwind.a \
  -Wl,-z,max-page-size=16384 -Wl,--gc-sections -Wl,-s -Wl,-soname,libmiphone_bokeh_xi15.so \
  -Wl,--no-as-needed "$CAS/libmiphone_bokeh_proc.so" "$CAS/libmiphone_bokeh_gpf.so" -Wl,--as-needed -llog -lm -ldl -Wl,--allow-shlib-undefined
# xi15_rt.o: phần tự viết của libcas_dsp.so (bộ nhớ, luồng, cổng vào). Phần dịch từ DSP do xi15/make.py tạo lúc port.
for c in rt dsp; do
  "$cc" -O2 -fPIC -ffp-contract=off -mno-outline-atomics -fvisibility=hidden -fstack-protector-strong -DNT=4 \
    -Wall -Wextra -Werror -Wno-parentheses -Wno-unused-function -Wno-unused-parameter -c "xi15/$c.c" -o "xi15/$c.o"
done
"$bin/ld.lld" -r xi15/rt.o xi15/dsp.o -o "${OUT_RT:-prebuilt/xi15_rt.o}"
rm -f xi15/rt.o xi15/dsp.o
# white.bin: mã rời gắn vào com.qti.stats.awb.so (patch_white.py), không được có dữ liệu riêng
"$cc" -Os -ffreestanding -fpie -fno-stack-protector -fno-asynchronous-unwind-tables -mno-outline-atomics \
  -Wall -Wextra -Werror -c white.c -o white.o
"$bin/ld.lld" --section-start=.text=0x58a00 --defsym=original=0x29f50 --defsym=memory=0x5c180 -e hook white.o -o white.elf
if "$bin/llvm-readelf" -SW white.elf | grep -E ' \.(rodata|data|bss|got)'; then echo "white.c có dữ liệu riêng" >&2; exit 1; fi
"$bin/llvm-objcopy" -O binary -j .text white.elf "${OUT_WHITE:-prebuilt/white.bin}"
rm -f white.o white.elf
