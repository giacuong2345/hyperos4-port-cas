#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"
[ -f "$MODDIR/booting" ] || exit 0

until [ "$(getprop sys.boot_completed)" = 1 ]; do
	sleep 2
done
if ! mounted; then
	rm -f "$MODDIR/booting"
	note "driver chưa được gắn"
	status "Chưa gắn được driver, đang dùng driver gốc. Kiểm tra module NoMount."
	exit 0
fi

# Theo dõi thêm 2 phút: giao diện cứ sập liên tục thì quay về driver gốc.
old="" n=0 i=0
while [ $i -lt 24 ]; do
	new="$(pidof surfaceflinger) $(pidof com.android.systemui) $(pidof com.miui.home)"
	[ -n "$old" ] && [ "$new" != "$old" ] && n=$((n + 1))
	old=$new
	i=$((i + 1))
	# Tự khởi động lại sau khi máy đã chạy được một lúc thì không tính là lỗi.
	[ $i -eq 6 ] && rm -f "$MODDIR/booting"
	if [ $n -ge 6 ]; then
		logcat -d -b crash >"$MODDIR/crash.txt" 2>&1
		turn_off "giao diện sập liên tục"
		reboot
		exit 0
	fi
	sleep 5
done
rm -f "$MODDIR/booting"
note "ổn định, số lần giao diện khởi động lại: $n"
status "Đang chạy driver 0615.96 (2/2025)."
