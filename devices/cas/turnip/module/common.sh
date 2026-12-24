# shellcheck shell=sh disable=SC2148,SC2034
LIB=/vendor/lib64/hw/vulkan.adreno.so
LOG=$MODDIR/log.txt

note() {
	echo "$(date '+%m-%d %H:%M:%S') $*" >>"$LOG"
}

# Trạng thái hiện trong danh sách module
status() {
	sed -i "s/^description=.*/description=$*/" "$MODDIR/module.prop"
}

mounted() {
	cmp -s "$MODDIR/vulkan.adreno.so" "$LIB"
}
