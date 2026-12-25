#!/system/bin/sh
# Đo độ mượt giao diện, tự vuốt như nhau mỗi lần để so driver: su -c 'sh /data/adb/modules/cas_gpu819/do.sh'
# Chỉ vuốt màn hình chính và mở đóng thanh thông báo, khoảng 1 phút. Mở khoá màn hình trước khi chạy.
MODDIR=${0%/*}
. "$MODDIR/common.sh"
OUT=/sdcard/Download/do_muot.txt
UI=com.android.systemui
size=$(wm size | sed -n 's/.*: //p' | tail -n 1)
w=${size%x*} h=${size#*x}
sf() { dumpsys SurfaceFlinger --timestats "$@"; }
ui() { dumpsys gfxinfo $UI | grep -E "^(Total frames|Janky frames|Number|[59][0-9]th)" | head -n 20; }

echo "Đang đo khoảng 1 phút, đừng chạm vào màn hình..."
input keyevent HOME
sleep 3
{
	mounted && echo "=== driver 0819" || echo "=== driver goc"
	date
	cut -d' ' -f1 /proc/uptime
	for lan in 1 2; do
		echo "--- lan $lan man hinh chinh"
		sf -disable -clear -enable >/dev/null
		for _ in 1 2 3 4 5 6; do
			input swipe $((w * 8 / 10)) $((h / 2)) $((w * 2 / 10)) $((h / 2)) 160
			sleep 0.6
			input swipe $((w * 2 / 10)) $((h / 2)) $((w * 8 / 10)) $((h / 2)) 160
			sleep 0.6
		done
		sf -dump -maxlayers 3
		echo "--- lan $lan thong bao"
		dumpsys gfxinfo $UI reset >/dev/null
		sf -disable -clear -enable >/dev/null
		for _ in 1 2 3 4 5; do
			cmd statusbar expand-notifications
			sleep 0.9
			cmd statusbar collapse
			sleep 0.7
			cmd statusbar expand-settings
			sleep 0.9
			cmd statusbar collapse
			sleep 0.7
		done
		ui
		sf -dump -maxlayers 3
	done
	sf -disable -clear >/dev/null
} >>"$OUT" 2>&1
echo "Xong, đã ghi vào $OUT"
