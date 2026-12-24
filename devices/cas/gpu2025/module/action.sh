#!/system/bin/sh
# Chỉ đọc log, không thay đổi gì: su -c 'sh /data/adb/modules/cas_gpu2025/log.sh'
MODDIR=${0%/*}
. "$MODDIR/common.sh"
OUT=/sdcard/Download/gpu.txt
{
	cat "$LOG"
	mounted && echo "driver: 2025" || echo "driver: gốc"
	dumpsys SurfaceFlinger | grep -m1 GLES
	cat /sys/class/kgsl/kgsl-3d0/gpu_model /sys/class/kgsl/kgsl-3d0/gpuclk
	for p in com.miui.home com.android.systemui com.facebook.katana com.ss.android.ugc.trill com.zhiliaoapp.musically; do
		echo "== $p"
		dumpsys gfxinfo $p | grep -E "Pipeline|Total frames|Janky|percentile"
	done
	echo "=== sập"
	cat "$MODDIR/crash.txt"
	logcat -d -b crash | tail -n 400
	echo "=== log"
	logcat -d -b main,system | grep -iE "adreno|vulkan|kgsl|libEGL" | tail -n 1000
	echo "=== kernel"
	dmesg | grep -iE "kgsl|adreno|iommu.*fault" | tail -n 200
} >"$OUT" 2>&1
echo "Đã ghi $OUT"
