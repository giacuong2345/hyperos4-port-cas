#!/system/bin/sh
# Lưu log khởi động vào phân vùng cache để đọc lại trong TWRP khi máy không lên.
# Chỉ chạy tới khi máy khởi động xong, giữ 3 lần gần nhất, tự giới hạn dung lượng.
D=/mnt/cas_log/bootlog
[ -d "$D" ] || exit 0
umask 027
rm -rf "$D/boot.3"
[ -d "$D/boot.2" ] && mv "$D/boot.2" "$D/boot.3"
[ -d "$D/boot.1" ] && mv "$D/boot.1" "$D/boot.2"
O=$D/boot.1
mkdir "$O" || exit 0

# log kernel của lần chạy trước, nếu máy vừa bị treo hoặc tự khởi động lại
for f in /sys/fs/pstore/*; do
    [ -f "$f" ] && cat "$f" > "$O/prev_${f##*/}"
done

logcat -b all -v threadtime -f "$O/logcat.txt" -r 4096 -n 3 &
i=0
while [ "$(getprop sys.boot_completed)" != 1 ] && [ "$i" -lt 400 ]; do
    case $i in
        # đoạn đầu dễ bị xoay vòng mất nên chụp riêng
        4|12) dmesg > "$O/dmesg_$i.txt"; logcat -d -b all -v threadtime > "$O/early_$i.txt" ;;
    esac
    [ $((i % 5)) = 0 ] && { cat /proc/uptime; getprop; } > "$O/props.txt"
    sync -f "$O"
    i=$((i + 1))
    sleep 3
done
[ "$(getprop sys.boot_completed)" = 1 ] && { cat /proc/uptime > "$O/BOOT_OK"; sleep 20; }
dmesg > "$O/dmesg_end.txt"
kill %1
sync -f "$O"
