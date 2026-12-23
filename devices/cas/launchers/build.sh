#!/usr/bin/env bash
# Build lại các launcher và thư viện trong prebuilt/.
# NDK=<android-ndk-r27c> VNDK=<lib64 của APEX com.android.vndk.v30> VENDOR=<vendor/lib64 của cas>
# C2=<frameworks/av/media/codec2 của AOSP android-11.0.0_r48> bash build.sh
set -euo pipefail
cd "$(dirname "$0")"
: "${NDK:?}" "${VNDK:?}" "${VENDOR:?}" "${C2:?}"
P="$NDK/toolchains/llvm/prebuilt/linux-x86_64"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
# libc++ của nền tảng Android dùng namespace std::__1, không phải __ndk1
cp -r "$P/sysroot/usr/include/c++/v1" "$tmp/cxx"
sed -i 's/__ndk1/__1/' "$tmp/cxx/__config_site"
# shellcheck disable=SC2054
cc=("$P/bin/aarch64-linux-android30-clang++" -O2 -fPIE -pie -std=c++17 -fno-rtti -fno-exceptions
    -fstack-protector-strong -nostdinc++ -isystem "$tmp/cxx" -nostdlib++ -Wall
    -Wno-return-type-c-linkage -Wl,-z,max-page-size=16384 -Wl,--allow-shlib-undefined -Wl,-s)
mkdir -p prebuilt
"${cc[@]}" audio_service.cpp -o prebuilt/audio_service \
  "$VNDK"/{libhidlbase,libbinder,libcutils,libc++}.so -llog
"${cc[@]}" -I include -I "$C2/core/include" -I "$C2/vndk/include" c2_service.cpp vpp_filter.cpp -o prebuilt/c2_service \
  "$VNDK"/{libhidlbase,libbinder,libcutils,libutils,android.hardware.media.c2@1.0,libc++}.so \
  "$VENDOR"/{libqcodec2_core,libcodec2_hidl@1.0,libcodec2_vndk,libavservices_minijail}.so -llog
"$P/bin/aarch64-linux-android30-clang" -O2 -fPIC -shared -fvisibility=hidden -fstack-protector-strong \
  -Wall -Wextra -Werror -Wl,-soname,libhardware_legacy.so -Wl,-z,max-page-size=16384 -Wl,-z,defs -Wl,-s \
  wakelock.c -o prebuilt/libhardware_legacy.so -llog
"$P/bin/armv7a-linux-androideabi30-clang" -O2 -fPIC -shared -fvisibility=hidden -Wall -Wextra -Werror \
  -Wl,-soname,libbinder_ndk.so -Wl,--version-script,binder_ndk32.map -Wl,-z,defs -Wl,-s \
  binder_ndk32.c -o prebuilt/libbinder_ndk32.so
