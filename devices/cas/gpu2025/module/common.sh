# shellcheck shell=sh disable=SC2148,SC2034
LIB=/vendor/lib64/egl/libGLESv2_adreno.so
LOG=$MODDIR/log.txt

note() {
	echo "$(date '+%m-%d %H:%M:%S') $*" >>"$LOG"
}

# Trạng thái hiện trong danh sách module
status() {
	sed -i "s/^description=.*/description=$*/" "$MODDIR/module.prop"
}

mounted() {
	cmp -s "$MODDIR/system$LIB" "$LIB" && [ -f /vendor/lib64/libg25.so ]
}

turn_off() {
	note "$*"
	status "Đã tự tắt: $*. Đang dùng driver gốc."
	touch "$MODDIR/disable"
	rm -f "$MODDIR/booting"
	sync
}

# Chờ máy lên. Phần vẽ màn hình sập 5 lần, hoặc quá 4 phút chưa lên, thì tắt module và khởi động lại.
wait_boot() {
	old="" n=0 i=0
	while [ "$(getprop sys.boot_completed)" != 1 ]; do
		[ -f "$MODDIR/disable" ] && return 1
		new=$(pidof surfaceflinger)
		[ -n "$new" ] && [ -n "$old" ] && [ "$new" != "$old" ] && n=$((n + 1))
		[ -n "$new" ] && old=$new
		i=$((i + 1))
		if [ $n -ge 5 ] || [ $i -ge 240 ]; then
			logcat -d -b crash >"$MODDIR/crash.txt" 2>&1
			turn_off "màn hình không vẽ được khi khởi động"
			reboot
			sleep 20
			reboot -f
			return 1
		fi
		sleep 1
	done
}
