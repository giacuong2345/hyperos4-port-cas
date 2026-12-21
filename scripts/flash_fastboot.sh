#!/usr/bin/env bash
# Flash bản port HyperOS 4 lên Mi 10 Ultra (cas) qua fastboot.
# Chỉ ghi phân vùng super. KHÔNG đụng boot (giữ kernel Streak), vbmeta,
# firmware hay recovery.
set -euo pipefail
cd "$(dirname "$0")"

sha256sum -c SHA256SUMS || shasum -a 256 -c SHA256SUMS
product="$(fastboot getvar product 2>&1 | awk '/product:/ {print $2}')"
[ "$product" = "cas" ] || { echo "Máy không phải cas (product=$product). Dừng."; exit 1; }

echo "Sẽ ghi đè phân vùng super trên máy cas."
echo "Lần đầu chuyển từ ROM khác phải xoá dữ liệu (fastboot -w) - MẤT TOÀN BỘ dữ liệu."
read -r -p "Gõ YES để tiếp tục: " ok
[ "$ok" = "YES" ] || exit 1

fastboot flash super super.img
read -r -p "Xoá dữ liệu (userdata + metadata)? Gõ WIPE để xoá, Enter để bỏ qua: " w
[ "$w" = "WIPE" ] && fastboot -w
fastboot reboot
