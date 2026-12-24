#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -f "$LOG" ] && [ "$(wc -c <"$LOG")" -gt 65536 ] && rm -f "$LOG"

# File booting chỉ bị xoá khi máy đã lên hẳn (service.sh). Còn sót lại nghĩa là lần
# trước máy không lên được: bỏ phần giao diện trước, vẫn không được thì tắt module.
if [ -f "$MODDIR/booting" ]; then
	rm -f "$MODDIR/booting"
	if [ -f "$MODDIR/ui" ]; then
		rm -f "$MODDIR/ui"
		note "lần trước không khởi động xong: tắt giao diện Vulkan"
	else
		touch "$MODDIR/disable"
		note "lần trước không khởi động xong: tắt module"
		status "Đã tự tắt vì lần trước máy không khởi động xong. Đang dùng driver gốc."
		exit 0
	fi
fi

touch "$MODDIR/booting"
sync

chcon u:object_r:same_process_hal_file:s0 "$MODDIR/vulkan.adreno.so"
if mount -o bind "$MODDIR/vulkan.adreno.so" "$LIB" && mounted; then
	note "đã thay driver"
else
	note "không gắn được driver, dùng driver gốc"
	rm -f "$MODDIR/booting" "$MODDIR/ui"
	status "Không gắn được driver, đang dùng driver gốc."
	exit 0
fi

if [ -f "$MODDIR/ui" ]; then
	for p in /data/adb/ksu/bin/resetprop resetprop; do
		command -v "$p" >/dev/null 2>&1 && "$p" -n debug.hwui.renderer skiavk && break
	done
	note "giao diện: $(getprop debug.hwui.renderer)"
fi
