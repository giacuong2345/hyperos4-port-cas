#!/system/bin/sh
# Chạy thử driver trên GPU thật mà không đụng tới hệ thống: selftest.sh <thư mục module> <file kết quả>
# Trả 0 khi driver mới làm được mọi thứ driver gốc làm được.
MOD=$1
OUT=$2
D=/data/local/tmp/cas_gpu

# phần này chạy trong vùng gắn ổ riêng (gputest rieng)
if [ "$3" = trong ]; then
	mount -t tmpfs -o size=96m,mode=755 tmpfs "$D" || exit 8
	mkdir "$D/lib" && cp "$MOD/gputest" "$D/" && cp -r "$MOD/system/vendor/lib64/." "$D/lib/" || exit 8
	chmod -R 755 "$D"
	chcon -R u:object_r:same_process_hal_file:s0 "$D/lib"
	if [ "$4" = moi ]; then
		mount -t overlay -o "ro,lowerdir=$D/lib:/vendor/lib64" overlay /vendor/lib64 || exit 8
	fi
	exec "$D/gputest"
fi

# số lỗi GPU kernel đã ghi: ghi vào thanh ghi bị khoá, lệnh lạ, treo, đọc sai địa chỉ
gpu_err() {
	dmesg | grep -icE "protected mode error|opcode error|gpu page fault|illegal instruction|gpu.*(fault|hang)"
}

mkdir -p "$D"
cp "$MOD/gputest" "$D/gputest0" && chmod 755 "$D/gputest0"
for v in goc moi; do
	n=$(gpu_err)
	timeout 90 "$D/gputest0" rieng /system/bin/sh "$MOD/selftest.sh" "$MOD" - trong $v >"$OUT.$v" 2>&1
	echo "ma thoat $?" >>"$OUT.$v"
	sleep 1
	[ "$(gpu_err)" -gt "$n" ] && echo "LOI_GPU" >>"$OUT.$v"
done
rm -rf "$D"

bad=""
grep -q "V@0819.0" "$OUT.moi" || bad="$bad khong-nap-duoc-driver-moi"
grep -q "^LOI_GPU" "$OUT.moi" && bad="$bad gpu-bao-loi"
grep -q "^XONG" "$OUT.moi" || bad="$bad dung-giua-chung"
for t in egl gl_rgba gl_man_hinh vulkan; do
	grep -q "^KQ $t ok" "$OUT.goc" || bad="$bad phep-thu-$t-hong-ca-o-driver-goc"
done
for t in $(sed -n 's/^KQ \(.*\) ok$/\1/p' "$OUT.goc"); do
	grep -q "^KQ $t ok" "$OUT.moi" || bad="$bad $t"
done
{
	echo "=== driver goc"
	cat "$OUT.goc"
	echo "=== driver 0819"
	cat "$OUT.moi"
	echo "=== ket luan: ${bad:-DAT}"
	echo "=== log"
	logcat -d -t 1500 -b main,crash,system | grep -iE "adreno|libEGL|vulkan|gputest|gralloc|mapper|linker|vndksupport|Fatal|#[0-9][0-9] pc"
	dmesg | grep -iE "kgsl|overlayfs|iommu.*fault" | tail -n 60
} >"$OUT" 2>&1
rm -f "$OUT.goc" "$OUT.moi"
[ -z "$bad" ]
