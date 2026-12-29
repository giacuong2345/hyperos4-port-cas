#!/usr/bin/env bash
# Port HyperOS 4 (Android 17) lên Mi 10 Ultra (cas).
#
#   BASE_ROM  : ROM đang chạy được trên cas (vd. bản port HyperOS 3 hiện tại).
#               Lấy vendor, odm và vài file riêng của máy từ đây.
#   PORT_ROM  : OTA HyperOS 4 của máy nguồn (zip có payload.bin).
#               Lấy system, system_ext, product, mi_ext từ đây.
#
# Đầu ra: out/HyperOS4_<phiên bản>_cas_<ngày>_<mã bản dựng>.zip, flash qua TWRP, cài đè được.
# boot = boot của ROM gốc, thay kernel Streak nếu có KERNEL_ZIP.
#
# Nguyên tắc an toàn (cố ý, không có tuỳ chọn tắt):
#   - không sửa fstab/mã hoá, không tắt AVB/vbmeta, không bỏ kiểm tra chữ ký APK,
#     không bật ADB ngầm, không thêm khoá ADB.
set -Eeuo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEVICE="${DEVICE:-cas}"
# shellcheck source=/dev/null
. "$ROOT/devices/$DEVICE/device.conf"

: "${BASE_ROM:?đặt BASE_ROM = đường dẫn hoặc URL ROM gốc của cas}"
: "${PORT_ROM:?đặt PORT_ROM = đường dẫn hoặc URL OTA HyperOS 4 nguồn}"
TOOLS_DIR="${TOOLS_DIR:-$ROOT/.tools}"
WORK="${WORK:-$ROOT/work}"
OUT="${OUT:-$ROOT/out}"
SUPER_SIZE="${SUPER_SIZE_OVERRIDE:-$SUPER_SIZE}"
# có trong tên zip và trong ro.build.display.id, để biết máy đang chạy bản nào
export BUILD_ID="${GITHUB_RUN_ID:-$(date +%s)}"
export PATH="$TOOLS_DIR:$PATH"

log()  { printf '\n\033[1;36m[%s]\033[0m %s\n' "$(date +%H:%M:%S)" "$*"; }
die()  { printf '\033[1;31m[LOI]\033[0m %s\n' "$*" >&2; exit 1; }
need() { for t in "$@"; do command -v "$t" >/dev/null || die "thiếu công cụ: $t"; done; }

need secilc payload-dumper-go extract.erofs mkfs.erofs lpmake lpunpack simg2img img2simg unzip zip python3 aarch64-linux-gnu-gcc clang-18 ld.lld-18 llvm-objdump-18

rm -rf "$WORK"; mkdir -p "$WORK"/{dl,base,port,tree,img} "$OUT"

# ---------------------------------------------------------------- 1. tải ROM
fetch() { # <nguồn> <đích>
  case "$1" in
    http://*|https://*)
      if command -v aria2c >/dev/null; then
        aria2c -q -x16 -s16 -o "$(basename "$2")" -d "$(dirname "$2")" "$1"
      else curl -fL --retry 3 -o "$2" "$1"; fi ;;
    *) [ -f "$1" ] || die "không thấy file $1"; ln -sf "$(readlink -f "$1")" "$2" ;;
  esac
}
log "1/7 Tải ROM"
# Chỉ để đọc, không đóng gói: luật SELinux cũ, VNDK apex, file riêng của cas
BASE_EXTRA="system system_ext product"
# CACHE_DIR: nếu đặt, phần lấy từ ROM gốc (vendor, odm, boot...) được giữ lại
# theo URL/đường dẫn ROM gốc; lần sau dùng lại, khỏi tải 5-6 GB.
BASE_KEY="$(printf '%s' "$BASE_ROM" | sha256sum | cut -c1-16)"
BASE_CACHE=""
if [ -n "${CACHE_DIR:-}" ]; then
  BASE_CACHE="$CACHE_DIR/base-$BASE_KEY"
  # cache cũ có thể thiếu phân vùng mới cần tới: coi như chưa có
  for p in $BASE_PARTITIONS $BASE_EXTRA; do
    [ -f "$BASE_CACHE/base/$p.img" ] || rm -f "$BASE_CACHE/.done"
  done
  [ -f "$BASE_CACHE/.done" ] || { rm -rf "$CACHE_DIR"/base-*; BASE_CACHE_MISS=1; }
fi
if [ -n "$BASE_CACHE" ] && [ -z "${BASE_CACHE_MISS:-}" ]; then
  log "  ROM gốc: dùng cache $BASE_KEY"
else
  fetch "$BASE_ROM" "$WORK/dl/base.zip"
fi
fetch "$PORT_ROM" "$WORK/dl/port.zip"
# app NFC cho chip NXP, lấy một đoạn nhỏ từ OTA của Xiaomi 14
NFC_APK="${NFC_CACHE:-$WORK/dl}/NQNfcNci.apk"
python3 "$ROOT/scripts/fetch_nfc.py" "$NFC_APK"
# plugin AI chạy GPU/CPU cho hiệu ứng chiều sâu và nhận chữ
AI_DIR="${NFC_CACHE:-$WORK/dl}/ai"
python3 "$ROOT/scripts/fetch_ai.py" "$AI_DIR"
python3 "$ROOT/scripts/fetch_depth.py" "$AI_DIR/depth.dlc"
# driver GPU 4/2025 cho Adreno 650
python3 "$ROOT/scripts/fetch_gpu.py" "${NFC_CACHE:-$WORK/dl}/gpu"
python3 -B "$ROOT/devices/$DEVICE/gpu819/make.py" "${NFC_CACHE:-$WORK/dl}/gpu" "$WORK/gpu"
# bản chỉnh loa ngoài của Mi 10S
SPEAKER="${NFC_CACHE:-$WORK/dl}/misound_thyme.bin"
python3 "$ROOT/scripts/fetch_speaker.py" "$SPEAKER"
# bộ xoá phông ảnh của Xiaomi 15, lấy từ odm của ROM nguồn (bản port không dùng odm này)
XI15_DIR="${NFC_CACHE:-$WORK/dl}/xi15"; XI15_ODM=""
[ -f "$XI15_DIR/libcas_dsp.so" ] || XI15_ODM=odm

# ------------------------------------------------- 2. lấy ảnh phân vùng (.img)
# get_images <zip> <thư mục ra> <các phân vùng...>
get_images() {
  local zip="$1" dst="$2"; shift 2
  local list; list="$(unzip -Z1 "$zip")"
  local names; names="$(tr -d '?' <<<"$*")"
  if grep -qx 'payload.bin' <<<"$list"; then
    unzip -q -o "$zip" payload.bin -d "$dst"
    payload-dumper-go -c "$(nproc)" -p "$(tr ' ' ',' <<<"$names")" -o "$dst" "$dst/payload.bin" >/dev/null
    rm -f "$dst/payload.bin"
  elif grep -qE '(^|/)super\.img(\.zst)?$' <<<"$list"; then
    local s; s="$(grep -E '(^|/)super\.img(\.zst)?$' <<<"$list" | head -1)"
    unzip -q -o "$zip" "$s" -d "$dst"
    case "$s" in *.zst) zstd -q -d --rm "$dst/$s" ;; esac
    s="$dst/${s%.zst}"
    if file "$s" | grep -qi 'sparse'; then simg2img "$s" "$dst/super.raw"; rm -f "$s"; else mv "$s" "$dst/super.raw"; fi
    for p in $names; do
      lpunpack -p "$p" "$dst/super.raw" "$dst" 2>/dev/null \
        || lpunpack -p "${p}_a" "$dst/super.raw" "$dst" 2>/dev/null || true
      [ -f "$dst/${p}_a.img" ] && mv "$dst/${p}_a.img" "$dst/$p.img"
    done
    # giữ super.raw để đọc kích thước super khi SUPER_SIZE=auto
  else
    for p in $names; do
      local f; f="$(grep -E "(^|/)$p\.img$" <<<"$list" | head -1 || true)"
      [ -n "$f" ] && unzip -q -o -j "$zip" "$f" -d "$dst"
    done
  fi
  for p in "$@"; do
    case "$p" in \?*) p="${p#\?}"; [ -f "$dst/$p.img" ] || continue ;; esac
    [ -f "$dst/$p.img" ] || die "không tìm thấy $p.img trong $(basename "$zip")"
    if file "$dst/$p.img" | grep -qi sparse; then simg2img "$dst/$p.img" "$dst/$p.raw" && mv "$dst/$p.raw" "$dst/$p.img"; fi
  done
}
log "2/7 Lấy phân vùng: nguồn ($PORT_PARTITIONS), gốc ($BASE_PARTITIONS $BASE_EXTRA)"
# shellcheck disable=SC2086
get_images "$WORK/dl/port.zip" "$WORK/port" $PORT_PARTITIONS $XI15_ODM
rm -f "$WORK/dl/port.zip"            # tiết kiệm ổ đĩa
if [ -n "$XI15_ODM" ]; then
  X="$WORK/xi15"; mkdir -p "$X"/odm/{etc/camera,lib64,lib/rfsa/adsp}   # công cụ không tự tạo thư mục
  for f in lib64/libmiphone_capture_bokeh.so lib/rfsa/adsp/libmialgo_bokeh_effect_cdsp_skel.so \
      etc/camera/{dualcam_bokeh_params_pro.json,dualcam_prebokeh_params_pro.json,mdbokeh_ngt.bin,NGT_compressed.bin,norm_circle.bin}; do
    extract.erofs -i "$WORK/port/odm.img" -X "/$f" -o "$X" >/dev/null 2>&1 || die "odm của ROM nguồn không có $f"
  done
  rm -f "$WORK/port/odm.img"
  python3 -B "$ROOT/devices/$DEVICE/camera/xi15/make.py" "$X/odm" "$XI15_DIR"
  rm -rf "$X"
fi
if [ -n "$BASE_CACHE" ] && [ -z "${BASE_CACHE_MISS:-}" ]; then
  rm -rf "$WORK/base"; mv "$BASE_CACHE/base" "$WORK/base"; mv "$BASE_CACHE/flash" "$WORK/flash"
  BASE_SUPER_SIZE="$(cat "$BASE_CACHE/super_size" 2>/dev/null || true)"
  rm -rf "$BASE_CACHE"   # đã chuyển sang WORK; bước cuối sẽ ghi lại
else
get_images "$WORK/dl/base.zip" "$WORK/base" $BASE_PARTITIONS $BASE_EXTRA '?mi_ext'
# boot/dtbo/vbmeta của ROM gốc: đưa nguyên vào gói TWRP (giống trạng thái
# máy đang chạy). boot sẽ được thay kernel nếu có KERNEL_ZIP.
mkdir -p "$WORK/flash"
for p in boot dtbo vbmeta vbmeta_system; do
  f="$(unzip -Z1 "$WORK/dl/base.zip" | grep -E "(^|/)$p\.img$" | head -1 || true)"
  [ -n "$f" ] || die "ROM gốc thiếu $p.img (cần cho gói TWRP)"
  unzip -q -o -j "$WORK/dl/base.zip" "$f" -d "$WORK/flash"
done
rm -f "$WORK/dl/base.zip"
if [ -f "$WORK/base/super.raw" ]; then
  BASE_SUPER_SIZE="$(stat -c %s "$WORK/base/super.raw")"; rm -f "$WORK/base/super.raw"
fi
fi

# mi_ext: bảng phân vùng gốc của cas không có. Chỉ giữ thành phân vùng riêng
# khi ROM gốc cũng có mi_ext (tức vendor/fstab của nó đã mount mi_ext).
MI_EXT_SEPARATE=0
case "${MI_EXT_MODE:-auto}" in
  separate) MI_EXT_SEPARATE=1 ;;
  merge)    MI_EXT_SEPARATE=0 ;;
  auto)     [ -f "$WORK/base/mi_ext.img" ] && MI_EXT_SEPARATE=1 ;;
esac
if [ "$MI_EXT_SEPARATE" = 0 ]; then
  EROFS_PARTITIONS="$(sed 's/\bmi_ext\b//' <<<"$EROFS_PARTITIONS")"
  log "  mi_ext: ROM gốc không có -> sẽ gộp vào product/system/system_ext"
else
  log "  mi_ext: giữ thành phân vùng riêng"
fi

# lưu cache bằng hard link (không tốn thêm chỗ); các bước sau chỉ xoá/thay
# file chứ không ghi đè tại chỗ nên cache không bị đổi
if [ -n "$BASE_CACHE" ]; then
  mkdir -p "$BASE_CACHE"
  cp -al "$WORK/base" "$BASE_CACHE/base"; cp -al "$WORK/flash" "$BASE_CACHE/flash"
  echo "${BASE_SUPER_SIZE:-}" > "$BASE_CACHE/super_size"; touch "$BASE_CACHE/.done"
  # báo cho workflow biết có bản mới cần lưu
  if [ -n "${BASE_CACHE_MISS:-}" ] && [ -n "${GITHUB_ENV:-}" ]; then echo "BASE_CACHE_MISS=1" >> "$GITHUB_ENV"; fi
fi

# ------------------------------------------- 2b. thay kernel Streak vào boot
# KERNEL_ZIP: gói AnyKernel3 của kernel Streak (có kernels/<os>/Image, dtb,
# dtbo.img). Không đặt thì giữ nguyên boot/dtbo của ROM gốc.
if [ -n "${KERNEL_ZIP:-}" ]; then
  log "  thay kernel từ $(basename "$KERNEL_ZIP")"
  need magiskboot
  fetch "$KERNEL_ZIP" "$WORK/dl/kernel.zip"
  K="$WORK/kernel"; mkdir -p "$K/ak" "$K/boot"
  unzip -q -o "$WORK/dl/kernel.zip" -d "$K/ak"
  img="$(find "$K/ak/kernels" -path '*/miui/Image' -type f | head -1)"
  [ -n "$img" ] || img="$(find "$K/ak/kernels" -name Image -type f | head -1)"
  dtb="$(dirname "$img")/dtb"; dtbo="$(dirname "$img")/dtbo.img"
  [ -f "$img" ] || die "gói kernel không có kernels/*/Image"
  ( cd "$K/boot" && magiskboot unpack -h "$WORK/flash/boot.img" >/dev/null 2>&1 ) || die "magiskboot không mở được boot.img"
  cp "$img" "$K/boot/kernel"
  [ -f "$dtb" ] && cp "$dtb" "$K/boot/dtb"
  ( cd "$K/boot" && magiskboot repack "$WORK/flash/boot.img" new-boot.img >/dev/null 2>&1 ) || die "magiskboot không đóng gói lại được boot.img"
  # boot phải giữ đúng kích thước phân vùng (128 MiB): đệm số 0 cho đủ
  bsz=$(stat -c %s "$WORK/flash/boot.img")
  [ "$(stat -c %s "$K/boot/new-boot.img")" -le "$bsz" ] || die "boot mới lớn hơn phân vùng boot"
  truncate -s "$bsz" "$K/boot/new-boot.img"
  mv "$K/boot/new-boot.img" "$WORK/flash/boot.img"
  if [ -f "$dtbo" ]; then
    osz=$(stat -c %s "$WORK/flash/dtbo.img")
    [ "$(stat -c %s "$dtbo")" -le "$osz" ] || die "dtbo mới lớn hơn phân vùng dtbo"
    rm -f "$WORK/flash/dtbo.img"; cp "$dtbo" "$WORK/flash/dtbo.img"; truncate -s "$osz" "$WORK/flash/dtbo.img"
  fi
  KERNEL_VER="$(strings "$img" | grep -m1 -oE 'Linux version [0-9][^ ]*' | cut -d' ' -f3 || true)"
  # kernel báo phiên bản 5.10 cho riêng netbpfload/bpfloader/netd (kernel/sys.c).
  # Bản cũ báo 5.15: mô-đun mạng Google Play tải về nạp không được, máy khởi động lại mãi.
  if [ "$(strings "$img" | grep -cE 'fake uname: |^5\.10\.[0-9]+$')" -ge 2 ]; then KERNEL_BPF_OK=1; fi
  log "  kernel: ${KERNEL_VER:-?}"
  # phiên bản KernelSU, SUSFS, NoMount... do build_kernel.sh của Streak ghi
  if [ -f "$K/ak/streak_versions.txt" ]; then
    sed 's/^/    /' "$K/ak/streak_versions.txt"
    KERNEL_PARTS="$(sed 's/^/streak_/' "$K/ak/streak_versions.txt")"
  fi
  rm -rf "$K" "$WORK/dl/kernel.zip"
fi

# ----------------------------------------------------------- 3. giải nén EROFS
is_erofs() { [ "$(od -An -tx4 -j1024 -N4 "$1" | tr -d ' ')" = "e0f5e1e2" ]; }
extract_part() { # <img> <thư mục ra>
  is_erofs "$1" || die "$(basename "$1") không phải EROFS (chưa hỗ trợ ext4 ở bước này)"
  (cd "$2" && extract.erofs -i "$1" -x -T"$(nproc)" >/dev/null)
}
log "3/7 Giải nén"
for p in $PORT_PARTITIONS; do extract_part "$WORK/port/$p.img" "$WORK/tree"; rm -f "$WORK/port/$p.img"; done
mkdir -p "$WORK/basetree"
for p in $BASE_EXTRA; do
  if is_erofs "$WORK/base/$p.img"; then extract_part "$WORK/base/$p.img" "$WORK/basetree"; rm -f "$WORK/base/$p.img"
  else die "$p của ROM gốc không phải EROFS"; fi
done
# vendor/odm của cas: sửa ở bước 4e cho chạy được với system chỉ 64-bit
for p in vendor odm; do
  is_erofs "$WORK/base/$p.img" || die "$p của ROM gốc không phải EROFS"
  extract_part "$WORK/base/$p.img" "$WORK/basetree"; rm -f "$WORK/base/$p.img"
done
T="$WORK/tree"; B="$WORK/basetree"
CFG="$T/config"   # extract.erofs ghi <part>_fs_config và <part>_file_contexts ở đây

# ------------------------------------------------------------- 4. vá cho cas
log "4/7 Vá"
# system/product là ảnh chung của Xiaomi (missi, miproduct...): giữ nguyên.
# Tên máy thật (vd. dada) nằm trong mi_ext hoặc mod_device.
PROPS=("$T"/mi_ext/etc/build.prop "$T"/product/etc/build.prop "$T"/system_ext/etc/build.prop "$T"/system/system/build.prop)
DONOR="$(grep -h -E '^ro\.product\.([a-z_]+\.)?device=' "${PROPS[@]}" 2>/dev/null | cut -d= -f2 \
  | grep -vxE 'missi.*|miproduct.*|mi_ext.*|qssi.*|generic.*|mainline.*' | head -1 || true)"
[ -n "$DONOR" ] || DONOR="$(grep -h -m1 '^ro.product.mod_device=' "${PROPS[@]}" 2>/dev/null | head -1 | cut -d= -f2 | cut -d_ -f1 || true)"
[ -n "$DONOR" ] || die "không xác định được tên máy nguồn"
VER="$(grep -m1 -h -E '^ro\.mi\.os\.version\.incremental=' "$T"/product/etc/build.prop "$T"/system/system/build.prop "$T"/mi_ext/etc/build.prop 2>/dev/null | cut -d= -f2 || true)"
[ -n "$VER" ] || VER="$(grep -m1 -h '^ro.build.version.incremental=' "$T"/system/system/build.prop | cut -d= -f2 || true)"
log "  máy nguồn: $DONOR -> $DEVICE"

# 4-0. Gộp mi_ext khi cas không có phân vùng này.
#      mi_ext chứa các thư mục product/, system/, system_ext/ được overlay lên
#      phân vùng tương ứng lúc khởi động; ở đây chép thẳng vào phân vùng đó.
if [ "$MI_EXT_SEPARATE" = 0 ] && [ -d "$T/mi_ext" ]; then
  for sub in product system_ext system; do
    src="$T/mi_ext/$sub"; [ -d "$src" ] || continue
    case "$sub" in system) dst="$T/system/system" ;; *) dst="$T/$sub" ;; esac
    cp -a "$src"/. "$dst"/
    # giữ quyền/nhãn SELinux gốc của file trong mi_ext
    rel_dst="$(realpath --relative-to="$T" "$dst")"
    part="${rel_dst%%/*}"
    grep -E "^mi_ext/$sub/" "$CFG/mi_ext_fs_config" 2>/dev/null \
      | sed "s#^mi_ext/$sub/#$rel_dst/#" >> "$CFG/${part}_fs_config" || true
    grep -E "^/mi_ext/$sub/" "$CFG/mi_ext_file_contexts" 2>/dev/null \
      | sed "s#^/mi_ext/$sub/#/$rel_dst/#" >> "$CFG/${part}_file_contexts" || true
    log "  mi_ext/$sub -> $rel_dst"
  done
  if [ -f "$T/mi_ext/etc/build.prop" ]; then
    { echo; echo "# from mi_ext"; grep -vE '^\s*(#|$|import )' "$T/mi_ext/etc/build.prop"; } >> "$T/product/etc/build.prop"
  fi
  rm -rf "${T:?}/mi_ext"
  PORT_FS_PARTS="$(sed 's/\bmi_ext\b//' <<<"$PORT_PARTITIONS")"
else
  PORT_FS_PARTS="$PORT_PARTITIONS"
fi

# 4a. build.prop: chỉ đổi tên thiết bị; giữ fingerprint của bản nguồn
for f in "$T"/system/system/build.prop "$T"/system_ext/etc/build.prop \
         "$T"/product/etc/build.prop "$T"/mi_ext/etc/build.prop; do
  [ -f "$f" ] || continue
  sed -i -E "s/^(ro\.product\.[a-z_]+\.(device|name)|ro\.build\.product|ro\.product\.board)=.*${DONOR}.*/\1=${DEVICE}/" "$f"
  sed -i -E "s/^(ro\.product\.mod_device)=${DONOR}/\1=${DEVICE}/" "$f"
  grep -h -E "^(ro\.product\.[a-z_]*\.?(device|name)|ro\.product\.mod_device)=" "$f" | sed 's/^/    /' || true
done

# 4b. VNDK apex: vendor cũ của cas cần VNDK đúng phiên bản; Android 15+ đã bỏ
#     VNDK khỏi system nên mang từ ROM gốc sang nếu bản nguồn không có.
VNDK_VER="$(cat "$B/vendor/build.prop" "$B/vendor/default.prop" 2>/dev/null | grep -m1 '^ro.vndk.version=' | cut -d= -f2 || true)"
VNDK="${VNDK_VER:+com.android.vndk.v$VNDK_VER}"
if [ -n "$VNDK" ] && ! ls "$T"/system_ext/apex/"$VNDK".apex* >/dev/null 2>&1; then
  ls "$B"/system_ext/apex/"$VNDK".apex* >/dev/null 2>&1 || die "ROM gốc không có $VNDK"
  cp -a "$B"/system_ext/apex/"$VNDK".apex* "$T"/system_ext/apex/
  for a in "$B"/system_ext/apex/"$VNDK".apex*; do
    rel="system_ext/apex/$(basename "$a")"
    echo "$rel 0 0 0644" >> "$CFG/system_ext_fs_config"
    echo "/$rel u:object_r:system_file:s0" >> "$CFG/system_ext_file_contexts"
  done
  log "  đã thêm $VNDK từ ROM gốc"
fi

# 4c. File riêng của cas lấy từ product của ROM gốc (cấu hình màn hình,
#     đặc tính thiết bị, overlay phần cứng).
copy_from_base() { # <đường dẫn tương đối trong product>
  [ -e "$B/product/$1" ] || { log "  (ROM gốc không có product/$1)"; return 0; }
  rm -rf "${T:?}/product/$1"; mkdir -p "$(dirname "$T/product/$1")"
  cp -a "$B/product/$1" "$T/product/$1"
  log "  product/$1 <- ROM gốc"
}
copy_from_base etc/device_features
copy_from_base etc/displayconfig
# camera của máy nguồn viết cho HAL khác; ROM gốc có bản đang chạy trên cas
copy_from_base priv-app/MiuiCamera
for o in "$B"/product/overlay/*Cas* "$B"/product/overlay/Devices*Overlay*.apk; do
  [ -e "$o" ] && cp -a "$o" "$T/product/overlay/" && log "  overlay $(basename "$o") <- ROM gốc"
done

# Mật độ màn hình (DPI) là của phần cứng, phải theo ROM gốc
for k in ro.sf.lcd_density persist.miui.density_v2; do
  v="$(grep -m1 "^$k=" "$B/product/etc/build.prop" | cut -d= -f2 || true)"
  [ -n "$v" ] || die "ROM gốc không khai $k"
  grep -q "^$k=" "$T/product/etc/build.prop" || die "ROM nguồn không khai $k"
  sed -i "s/^$k=.*/$k=$v/" "$T/product/etc/build.prop"
  log "  $k=$v"
done

# 4d. File thêm tay trong devices/cas/overlay/<phân vùng>/...
if [ -d "$ROOT/devices/$DEVICE/overlay" ]; then
  for d in "$ROOT/devices/$DEVICE/overlay"/*/; do
    [ -d "$d" ] && cp -a "$d". "$T/$(basename "$d")/"
  done
fi

# 4e. Sửa vendor/odm và system để hai bên chạy được với nhau
python3 "$ROOT/scripts/legacy_vendor.py" "$T" "$B" \
  "$ROOT/devices/$DEVICE/launchers/prebuilt" "$ROOT/devices/$DEVICE/seccomp" "$NFC_APK" "$AI_DIR" "$XI15_DIR" "$WORK/gpu" "$SPEAKER"

# 4e'. Bỏ app thừa để giảm dung lượng
while read -r rel; do
  case "$rel" in ''|'#'*) continue ;; esac
  [ -e "$T/$rel" ] || { log "  (debloat: không có $rel)"; continue; }
  log "  bỏ $rel ($(du -sm "$T/$rel" | cut -f1) MiB)"; rm -rf "${T:?}/$rel"
done < "$ROOT/scripts/debloat.txt"

# 4f. Ghi fs_config/file_contexts cho file mới (mặc định 0644, nhãn của phân vùng)
python3 "$ROOT/scripts/fsmeta.py" "$T" "$CFG" $PORT_FS_PARTS

# 4g. Kiểm tra an toàn: không được có thay đổi làm yếu bảo mật
# khoá ADB cài sẵn từ máy nguồn: bỏ đi (máy phải tự xác nhận khoá ADB như thường)
while IFS= read -r f; do
  log "  xoá khoá ADB cài sẵn: ${f#"$T"/}"; rm -f "$f"
  rel="${f#"$T"/}"; part="${rel%%/*}"
  sed -i "\#^${rel} #d" "$T/config/${part}_fs_config" 2>/dev/null || true
  sed -i "\#^/${rel//./\\.} #d" "$T/config/${part}_file_contexts" 2>/dev/null || true
done < <(find "$T" -name adb_keys \( -type f -o -type l \))
python3 "$ROOT/scripts/safety_check.py" "$T"

# 4h. system của máy nguồn có chạy được trên vendor của cas không
python3 "$ROOT/scripts/safety_check.py" "$B"
python3 "$ROOT/scripts/compat_check.py" "$T" "$B/vendor" "${KERNEL_BPF_OK:-0}"

# ------------------------------------------------------------ 5. đóng gói EROFS
log "5/7 Đóng gói EROFS ($EROFS_COMP)"
pack() { # <cây> <phân vùng>
  mkfs.erofs -z"$EROFS_COMP" -T1230768000 --mount-point "/$2" \
    --fs-config-file "$1/config/${2}_fs_config" --file-contexts "$1/config/${2}_file_contexts" \
    "$WORK/img/$2.img" "$1/$2" >/dev/null
  log "  $2.img $(du -h "$WORK/img/$2.img" | cut -f1)"
  rm -rf "${1:?}/$2"
}
for p in $EROFS_PARTITIONS; do pack "$T" "$p"; done
for p in $BASE_PARTITIONS; do pack "$B" "$p"; done

# ---------------------------------------------------------------- 6. super.img
log "6/7 Tạo super.img"
if [ "$SUPER_SIZE" = auto ]; then
  [ -n "${BASE_SUPER_SIZE:-}" ] || die "SUPER_SIZE=auto nhưng ROM gốc không có super.img: điền SUPER_SIZE trong devices/$DEVICE/device.conf"
  SUPER_SIZE="$BASE_SUPER_SIZE"
fi
GROUP_SIZE=$(( SUPER_SIZE - 4*1024*1024 ))
args=(--metadata-size 65536 --super-name super --metadata-slots "$SUPER_METADATA_SLOTS"
      --device "super:$SUPER_SIZE" --group "${SUPER_GROUP}${SLOT_SUFFIX}:$GROUP_SIZE")
total=0
for p in $EROFS_PARTITIONS $BASE_PARTITIONS; do
  sz=$(stat -c %s "$WORK/img/$p.img"); total=$((total+sz))
  args+=(--partition "${p}${SLOT_SUFFIX}:readonly:$sz:${SUPER_GROUP}${SLOT_SUFFIX}"
         --image "${p}${SLOT_SUFFIX}=$WORK/img/$p.img")
done
log "  tổng $((total/1048576)) MiB / nhóm $((GROUP_SIZE/1048576)) MiB"
[ "$total" -le "$GROUP_SIZE" ] || die "vượt dung lượng super ($total > $GROUP_SIZE byte)"
lpmake "${args[@]}" --sparse --output "$WORK/super.img"

# ---------------------------------------------------------------- 7. đóng gói
# Gói zip flash qua TWRP/OrangeFox, cài đè được (không đụng userdata/metadata).
# Trình cài đặt: recovery/source (MIT, xem recovery/NOTICE.txt).
log "7/7 Đóng gói zip TWRP"
for p in $EROFS_PARTITIONS $BASE_PARTITIONS; do rm -f "$WORK/img/$p.img"; done
NAME="HyperOS4_${VER:-unknown}_${DEVICE}_$(date +%Y%m%d)_$BUILD_ID"
PKG="$WORK/pkg"; rm -rf "$PKG"; mkdir -p "$PKG/images" "$PKG/META-INF/com/google/android"
mv "$WORK/super.img" "$PKG/images/super.img"
for p in boot dtbo vbmeta vbmeta_system; do mv "$WORK/flash/$p.img" "$PKG/images/"; done

# image_specs.h cho trình cài đặt: kích thước + SHA-256 từng ảnh
SRC="$ROOT/recovery/source"
{
  echo "/* Sinh tự động bởi scripts/port.sh cho $NAME. */"
  echo "static const Spec specs[]={"
  for p in super dtbo vbmeta_system vbmeta boot; do
    f="$PKG/images/$p.img"; sz=$(stat -c %s "$f"); sha=$(sha256sum "$f" | cut -d' ' -f1)
    if [ "$p" = super ]; then out=$SUPER_SIZE; sp=1; else out=$sz; sp=0; fi
    echo " {\"$p\",${sz}ULL,${out}ULL,\"$sha\",$sp},"
  done
  echo "};"
} > "$SRC/image_specs.h"
sh "$SRC/build.sh" "$WORK/cas-recovery-arm64" >/dev/null 2>&1 || sh "$SRC/build.sh" "$WORK/cas-recovery-arm64"
python3 "$SRC/pack-entry.py" "$WORK/cas-recovery-arm64" "$PKG/META-INF/com/google/android/update-binary" \
  "HyperOS 4 ${VER:-?} | Mi 10 Ultra (cas) | donor ${DONOR}"
echo '#dummy' > "$PKG/META-INF/com/google/android/updater-script"
rm -f "$SRC/image_specs.h"

cp "$ROOT/recovery/NOTICE.txt" "$PKG/NOTICE.txt"
{ echo "rom=$NAME"; echo "donor=$DONOR"; echo "version=$VER"; echo "kernel=${KERNEL_VER:-ROM gốc}"; [ -z "${KERNEL_PARTS:-}" ] || echo "$KERNEL_PARTS";
  echo "super_size=$SUPER_SIZE"; echo "vndk=${VNDK:-none}"; echo "mi_ext=$([ "$MI_EXT_SEPARATE" = 1 ] && echo partition || echo merged)"; } > "$PKG/port_info.txt"

mkdir -p "$OUT"
# EROFS dùng lz4 nên deflate vẫn giảm thêm được; trình cài đặt giải nén được deflate.
# zip tự dùng ZIP64 khi >4 GB
python3 "$ROOT/scripts/pack_zip.py" "$OUT/$NAME.zip" "$PKG" META-INF images NOTICE.txt port_info.txt
rm -rf "$PKG"
(cd "$OUT" && sha256sum "$NAME.zip" > "$NAME.zip.sha256")
# zip nhỏ để gom log và để quay về HyperOS 3
sh "$ROOT/recovery/rescue/build.sh" "$OUT"
log "Xong: $OUT/$NAME.zip ($(du -h "$OUT/$NAME.zip" | cut -f1))"
