#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"
[ -f "$MODDIR/booting" ] || exit 0

until [ "$(getprop sys.boot_completed)" = 1 ]; do
	sleep 2
done
note "máy đã lên"

# Theo dõi thêm 2 phút: SystemUI hoặc màn hình chính cứ sập liên tục thì quay về driver gốc.
old="" n=0 i=0
while [ $i -lt 24 ]; do
	new="$(pidof com.android.systemui) $(pidof com.miui.home)"
	[ -n "$old" ] && [ "$new" != "$old" ] && n=$((n + 1))
	old=$new
	i=$((i + 1))
	# Tự khởi động lại sau khi máy đã chạy được một lúc thì không tính là lỗi.
	[ $i -eq 6 ] && rm -f "$MODDIR/booting"
	if [ $n -ge 6 ]; then
		note "giao diện sập liên tục"
		if [ -f "$MODDIR/ui" ]; then
			rm -f "$MODDIR/ui"
			status "Đã tự tắt giao diện Vulkan vì bị sập liên tục."
		else
			touch "$MODDIR/disable"
			status "Đã tự tắt vì giao diện sập liên tục. Đang dùng driver gốc."
		fi
		rm -f "$MODDIR/booting"
		sync
		reboot
		exit 0
	fi
	sleep 5
done

rm -f "$MODDIR/booting"
note "ổn định, số lần giao diện khởi động lại: $n"
if [ -f "$MODDIR/ui" ]; then
	status "Đang chạy: driver Turnip, giao diện vẽ bằng Vulkan."
else
	status "Đang chạy: driver Turnip. Giao diện vẫn vẽ bằng OpenGL (bấm Hành động để đổi)."
fi
