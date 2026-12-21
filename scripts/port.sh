#!/usr/bin/env bash
# Port HyperOS 4 (Android 17) lên Mi 10 Ultra (cas).
#
#   BASE_ROM  : ROM đang chạy được trên cas (vd. bản port HyperOS 3 hiện tại).
#               Lấy vendor, odm và vài file riêng của máy từ đây.
#   PORT_ROM  : OTA HyperOS 4 của máy nguồn (zip có payload.bin).
#               Lấy system, system_ext, product, mi_ext từ đây.
#
# Đầu ra: out/<tên>/ gồm super.img (sparse) + flash_fastboot.sh + SHA256SUMS.
# Không đụng boot/kernel: máy giữ kernel Streak đang chạy.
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
export PATH="$TOOLS_DIR:$PATH"

log()  { printf '\n\033[1;36m[%s]\033[0m %s\n' "$(date +%H:%M:%S)" "$*"; }
die()  { printf '\033[1;31m[LOI]\033[0m %s\n' "$*" >&2; exit 1; }
need() { for t in "$@"; do command -v "$t" >/dev/null || die "thiếu công cụ: $t"; done; }

need payload-dumper-go extract.erofs mkfs.erofs lpmake lpunpack simg2img img2simg unzip python3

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
fetch "$BASE_ROM" "$WORK/dl/base.zip"
fetch "$PORT_ROM" "$WORK/dl/port.zip"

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
log "2/7 Lấy phân vùng: nguồn ($PORT_PARTITIONS), gốc ($BASE_PARTITIONS system_ext product)"
get_images "$WORK/dl/port.zip" "$WORK/port" $PORT_PARTITIONS
rm -f "$WORK/dl/port.zip"            # tiết kiệm ổ đĩa
# system_ext/product của ROM gốc chỉ dùng để lấy VNDK apex và file riêng của cas
get_images "$WORK/dl/base.zip" "$WORK/base" $BASE_PARTITIONS system_ext product '?mi_ext'
rm -f "$WORK/dl/base.zip"
if [ -f "$WORK/base/super.raw" ]; then
  BASE_SUPER_SIZE="$(stat -c %s "$WORK/base/super.raw")"; rm -f "$WORK/base/super.raw"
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

# ----------------------------------------------------------- 3. giải nén EROFS
is_erofs() { [ "$(od -An -tx4 -j1024 -N4 "$1" | tr -d ' ')" = "e0f5e1e2" ]; }
extract_part() { # <img> <thư mục ra>
  is_erofs "$1" || die "$(basename "$1") không phải EROFS (chưa hỗ trợ ext4 ở bước này)"
  (cd "$2" && extract.erofs -i "$1" -x -T"$(nproc)" >/dev/null)
}
log "3/7 Giải nén"
for p in $PORT_PARTITIONS; do extract_part "$WORK/port/$p.img" "$WORK/tree"; rm -f "$WORK/port/$p.img"; done
mkdir -p "$WORK/basetree"
for p in system_ext product; do
  if is_erofs "$WORK/base/$p.img"; then extract_part "$WORK/base/$p.img" "$WORK/basetree"; rm -f "$WORK/base/$p.img"
  else log "  (bỏ qua $p của ROM gốc: không phải EROFS)"; fi
done
T="$WORK/tree"; B="$WORK/basetree"
CFG="$T/config"   # extract.erofs ghi <part>_fs_config và <part>_file_contexts ở đây

# ------------------------------------------------------------- 4. vá cho cas
log "4/7 Vá"
DONOR="$(grep -m1 -h '^ro.product.system.device=' "$T"/system/system/build.prop | cut -d= -f2 || true)"
[ -n "$DONOR" ] || DONOR="$(grep -m1 -h '^ro.product.product.device=' "$T"/product/etc/build.prop | cut -d= -f2)"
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
done

# 4b. VNDK apex: vendor cũ của cas cần VNDK đúng phiên bản; Android 15+ đã bỏ
#     VNDK khỏi system nên mang từ ROM gốc sang nếu bản nguồn không có.
VNDK="$(grep -rhoE 'com\.android\.vndk\.v[0-9]+' "$B"/system_ext/apex 2>/dev/null | head -1 || true)"
if [ -n "$VNDK" ] && ! ls "$T"/system_ext/apex/"$VNDK".apex* >/dev/null 2>&1; then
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
for o in "$B"/product/overlay/*Cas* "$B"/product/overlay/Devices*Overlay*.apk; do
  [ -e "$o" ] && cp -a "$o" "$T/product/overlay/" && log "  overlay $(basename "$o") <- ROM gốc"
done

# 4d. File thêm tay trong devices/cas/overlay/<phân vùng>/...
if [ -d "$ROOT/devices/$DEVICE/overlay" ]; then
  for d in "$ROOT/devices/$DEVICE/overlay"/*/; do
    [ -d "$d" ] && cp -a "$d". "$T/$(basename "$d")/"
  done
fi

# 4e. Ghi fs_config/file_contexts cho file mới (mặc định 0644, nhãn của phân vùng)
python3 "$ROOT/scripts/fsmeta.py" "$T" "$CFG" $PORT_FS_PARTS

# 4f. Kiểm tra an toàn: không được có thay đổi làm yếu bảo mật
python3 "$ROOT/scripts/safety_check.py" "$T"

# ------------------------------------------------------------ 5. đóng gói EROFS
log "5/7 Đóng gói EROFS ($EROFS_COMP)"
for p in $EROFS_PARTITIONS; do
  mkfs.erofs -z"$EROFS_COMP" -T1230768000 --mount-point "/$p" \
    --fs-config-file "$CFG/${p}_fs_config" --file-contexts "$CFG/${p}_file_contexts" \
    "$WORK/img/$p.img" "$T/$p" >/dev/null
  log "  $p.img $(du -h "$WORK/img/$p.img" | cut -f1)"
  rm -rf "${T:?}/$p"
done
for p in $EXT4_PARTITIONS; do cp "$WORK/base/$p.img" "$WORK/img/$p.img"; done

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
for p in $EROFS_PARTITIONS $EXT4_PARTITIONS; do
  sz=$(stat -c %s "$WORK/img/$p.img"); total=$((total+sz))
  args+=(--partition "${p}${SLOT_SUFFIX}:readonly:$sz:${SUPER_GROUP}${SLOT_SUFFIX}"
         --image "${p}${SLOT_SUFFIX}=$WORK/img/$p.img")
done
log "  tổng $((total/1048576)) MiB / nhóm $((GROUP_SIZE/1048576)) MiB"
[ "$total" -le "$GROUP_SIZE" ] || die "vượt dung lượng super ($total > $GROUP_SIZE byte)"
lpmake "${args[@]}" --sparse --output "$WORK/super.img"

# ---------------------------------------------------------------- 7. đóng gói
log "7/7 Đóng gói"
VER="$(grep -m1 -h '^ro.mi.os.version.incremental=' "$T"/product/etc/build.prop "$T"/system/system/build.prop 2>/dev/null | cut -d= -f2 || true)"
NAME="HyperOS4_${VER:-unknown}_${DEVICE}_$(date +%Y%m%d)"
PKG="$OUT/$NAME"; mkdir -p "$PKG"
mv "$WORK/super.img" "$PKG/"
cp "$ROOT/scripts/flash_fastboot.sh" "$PKG/"
{ echo "donor=$DONOR"; echo "version=$VER"; echo "super_size=$SUPER_SIZE"; echo "vndk=${VNDK:-none}"; } > "$PKG/port_info.txt"
(cd "$PKG" && sha256sum super.img > SHA256SUMS)
log "Xong: $PKG"
