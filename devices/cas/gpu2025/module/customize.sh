# shellcheck shell=sh disable=SC2148,SC2154
[ "$ARCH" = arm64 ] || abort "Chỉ dùng cho máy arm64"
[ "$(getprop ro.board.platform)" = kona ] || abort "Chỉ dùng cho Snapdragon 865 (kona)"
[ -f /vendor/lib64/egl/libGLESv2_adreno.so ] || abort "Không thấy driver gốc"
[ -d /data/adb/modules/cas_turnip ] && [ ! -f /data/adb/modules/cas_turnip/disable ] && abort "Hãy gỡ module Turnip trước"
(cd "$MODPATH" && sha256sum -c driver.sha256 >/dev/null 2>&1) || abort "File tải về bị lỗi, hãy tải lại"
rm -f "$MODPATH/booting"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm_recursive "$MODPATH/system/vendor/lib64" 0 0 0755 0644 u:object_r:same_process_hal_file:s0
ui_print "- Khởi động lại để dùng driver mới"
ui_print "- Lần đầu mở mỗi app có thể khựng hơn bình thường, do app dựng lại bộ nhớ đệm hình"
ui_print "- Máy không lên trong 4 phút thì module tự tắt và khởi động lại"
