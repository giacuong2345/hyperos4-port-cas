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

# Giao diện sập lặp lại thì máy đứng ở logo chứ không tự khởi động lại, nên phải tự canh.
# service.sh cũng canh, phòng khi tiến trình nền này bị dừng.
(wait_boot) >/dev/null 2>&1 &
