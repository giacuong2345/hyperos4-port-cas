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
