# shellcheck shell=sh disable=SC2148,SC2154
[ "$ARCH" = arm64 ] || abort "Chỉ dùng cho máy arm64"
[ "$(getprop ro.board.platform)" = kona ] || abort "Chỉ dùng cho Snapdragon 865 (kona)"
[ -f /vendor/lib64/egl/libGLESv2_adreno.so ] || abort "Không thấy driver gốc"
for m in cas_turnip cas_gpu2025; do
	d=/data/adb/modules/$m
	[ -d $d ] && [ ! -f $d/disable ] && [ ! -f $d/remove ] && abort "Hãy gỡ module $m rồi khởi động lại trước"
done
(cd "$MODPATH" && sha256sum -c driver.sha256 >/dev/null 2>&1) || abort "File tải về bị lỗi, hãy tải lại"
rm -f "$MODPATH/booting"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm_recursive "$MODPATH/system/vendor/lib64" 0 0 0755 0644 u:object_r:same_process_hal_file:s0
set_perm "$MODPATH/gputest" 0 0 0755

ui_print "- Đang chạy thử trên GPU của máy, khoảng 1 phút..."
OUT=/sdcard/Download/gpu_test.txt
if sh "$MODPATH/selftest.sh" "$MODPATH" "$OUT"; then
	ui_print "- ĐẠT: driver mới làm được mọi thứ driver gốc làm được"
	grep "^SO " "$OUT" | while read -r l; do ui_print "  $l"; done
else
	grep "^=== ket luan" "$OUT" | while read -r l; do ui_print "  $l"; done
	abort "Không cài vì chưa đạt, máy không bị thay đổi gì. Gửi file Download/gpu_test.txt để sửa"
fi
ui_print "- Khởi động lại để dùng driver mới"
ui_print "- Nếu màn hình không vẽ được, module tự tắt và khởi động lại sau khoảng 1 phút"
