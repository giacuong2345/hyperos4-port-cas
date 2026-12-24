#!/system/bin/sh
# Chỉ đọc log, không thay đổi gì: su -c 'sh /data/adb/modules/cas_turnip/log.sh'
MODDIR=${0%/*}
. "$MODDIR/common.sh"
OUT=/sdcard/Download/turnip.txt
{
	cat "$LOG"
	mounted && echo "driver: Turnip" || echo "driver: gốc"
	echo "hwui: $(getprop debug.hwui.renderer)"
	cat /sys/class/kgsl/kgsl-3d0/gpu_model /sys/class/kgsl/kgsl-3d0/gpuclk
	dumpsys gfxinfo com.miui.home | grep -E "Pipeline|Total frames|Janky|percentile"
	dumpsys gfxinfo com.android.systemui | grep -E "Pipeline|Total frames|Janky|percentile"
	echo "=== log"
	logcat -d -b main,system,crash | grep -iE "MESA|turnip|vulkan|kgsl|Fatal signal|backtrace|#[0-9][0-9] pc" | tail -n 1500
	echo "=== kernel"
	dmesg | grep -iE "kgsl|adreno|iommu.*fault" | tail -n 200
} >"$OUT" 2>&1
echo "Đã ghi $OUT"
