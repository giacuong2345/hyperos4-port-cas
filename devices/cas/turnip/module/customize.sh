# shellcheck shell=sh disable=SC2148,SC2154
[ "$ARCH" = arm64 ] || abort "Chỉ dùng cho máy arm64"
[ "$(getprop ro.board.platform)" = kona ] || abort "Chỉ dùng cho Snapdragon 865 (kona)"
[ -f /vendor/lib64/hw/vulkan.adreno.so ] || abort "Không thấy driver Vulkan gốc"
(cd "$MODPATH" && sha256sum -c driver.sha256 >/dev/null 2>&1) || abort "File tải về bị lỗi, hãy tải lại"
rm -f "$MODPATH/booting" "$MODPATH/ui"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/vulkan.adreno.so" 0 0 0644 u:object_r:same_process_hal_file:s0
ui_print "- Khởi động lại để dùng driver mới"
ui_print "- Nút Hành động: bật/tắt vẽ giao diện bằng Vulkan"
