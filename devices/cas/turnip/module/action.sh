#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

if ! mounted; then
	echo "Driver mới chưa chạy. Khởi động lại máy rồi thử lại."
	exit 0
fi
if [ -f "$MODDIR/ui" ]; then
	rm -f "$MODDIR/ui"
	echo "Đã tắt giao diện Vulkan. Khởi động lại để áp dụng."
else
	touch "$MODDIR/ui"
	echo "Đã bật giao diện Vulkan. Khởi động lại để áp dụng."
	echo "Nếu máy không lên, giữ nguồn khởi động lại: nó sẽ tự tắt."
fi
sleep 2
