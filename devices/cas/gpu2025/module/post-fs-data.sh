#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -f "$LOG" ] && [ "$(wc -c <"$LOG")" -gt 65536 ] && rm -f "$LOG"

# File booting chỉ bị xoá khi máy đã lên hẳn (service.sh). Còn sót lại nghĩa là lần trước không lên được.
if [ -f "$MODDIR/booting" ]; then
	turn_off "lần trước máy không khởi động xong"
	exit 0
fi
touch "$MODDIR/booting"
sync
note "khởi động với driver mới"

# Giao diện sập lặp lại thì máy đứng ở logo chứ không tự khởi động lại.
(
	sleep 240
	[ "$(getprop sys.boot_completed)" = 1 ] && exit 0
	[ -f "$MODDIR/booting" ] || exit 0
	logcat -d -b crash >"$MODDIR/crash.txt" 2>&1
	turn_off "sau 4 phút máy vẫn chưa lên"
	reboot
) >/dev/null 2>&1 &
