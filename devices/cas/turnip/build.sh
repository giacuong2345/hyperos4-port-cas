#!/bin/bash
# Build driver Vulkan Turnip cho cas rồi đóng thành module KernelSU.
#   NDK=<android-ndk-r27c> MESA=<nguồn mesa 26.3.3 sạch> OUT=<thư mục ra> bash build.sh
# Cần meson, ninja, mako, pyyaml, packaging, glslang-tools.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
: "${NDK:?}" "${MESA:?}" "${OUT:?}"
bin=$(realpath "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin")
[ "$(cat "$MESA/VERSION")" = 26.3.3 ] || { echo "Cần Mesa 26.3.3" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -r "$MESA" "$work/mesa"
patch -s -d "$work/mesa" -p1 <"$here/mesa-26.3.3-cas.patch"

flags="'-march=armv8.2-a+crypto+dotprod+fp16', '-mtune=cortex-a77'"
link="'-Wl,-z,max-page-size=4096', '-Wl,--gc-sections', '-Wl,--icf=safe'"
cat >"$work/cross.ini" <<EOF
[binaries]
ar = '$bin/llvm-ar'
c = ['$bin/aarch64-linux-android34-clang']
cpp = ['$bin/aarch64-linux-android34-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '--start-no-unused-arguments', '-static-libstdc++', '--end-no-unused-arguments']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$bin/llvm-strip'
pkg-config = '/bin/false'
[built-in options]
c_args = [$flags]
cpp_args = [$flags]
c_link_args = [$link]
cpp_link_args = [$link]
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF
meson setup "$work/b" "$work/mesa" --cross-file "$work/cross.ini" -Dbuildtype=release \
	-Dplatforms=android -Dplatform-sdk-version=34 -Dandroid-stub=true \
	-Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl \
	-Degl=disabled -Dgbm=disabled -Dglx=disabled -Dopengl=false \
	-Dllvm=disabled -Dshared-llvm=disabled -Dzstd=disabled \
	-Dandroid-libbacktrace=disabled -Dvideo-codecs= -Dtools= -Dbuild-tests=false \
	--force-fallback-for=zlib,expat
ninja -C "$work/b"

cp -r "$here/module" "$work/zip"
"$bin/llvm-strip" --strip-unneeded -o "$work/zip/vulkan.adreno.so" \
	"$work/b/src/freedreno/vulkan/libvulkan_freedreno.so"
(cd "$work/zip" && sha256sum vulkan.adreno.so >driver.sha256)
mkdir -p "$OUT"
rm -f "$OUT/cas_turnip.zip"
(cd "$work/zip" && zip -qr9 "$OUT/cas_turnip.zip" .)
ls -l "$OUT/cas_turnip.zip"
