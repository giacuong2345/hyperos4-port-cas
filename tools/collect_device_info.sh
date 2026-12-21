#!/system/bin/sh
# Chạy trên điện thoại (root):  adb push tools/collect_device_info.sh /data/local/tmp/
#                                adb shell su -c sh /data/local/tmp/collect_device_info.sh
# Chỉ ĐỌC thông tin, không ghi gì vào máy.
echo "== thiet bi"
for p in ro.product.vendor.device ro.vendor.build.version.sdk ro.vendor.build.version.release \
         ro.board.first_api_level ro.product.first_api_level ro.vndk.version ro.boot.slot_suffix \
         ro.boot.dynamic_partitions ro.virtual_ab.enabled ro.build.version.release \
         ro.build.version.incremental ro.crypto.type ro.crypto.state; do
  echo "$p=$(getprop $p)"
done
echo "== kernel"; cat /proc/version
echo "== super"
S=$(readlink -f /dev/block/by-name/super)
echo "super_dev=$S size=$(blockdev --getsize64 $S 2>/dev/null)"
echo "== phan vung logic"
ls /dev/block/mapper/ 2>/dev/null
for d in /dev/block/mapper/*; do [ -b "$d" ] && echo "$(basename $d) $(blockdev --getsize64 $d)"; done
echo "== mount"
grep -E ' /(system|system_ext|product|vendor|odm|mi_ext)(/| )' /proc/mounts
echo "== vintf / vndk"
ls /system/system_ext/apex /system_ext/apex 2>/dev/null | grep -i vndk
ls /vendor/etc/vintf/ 2>/dev/null
grep -h -o 'target-level="[0-9]*"' /vendor/etc/vintf/manifest.xml 2>/dev/null
cat /vendor/etc/selinux/plat_sepolicy_vers.txt 2>/dev/null
echo "== fstab"
cat /vendor/etc/fstab.* 2>/dev/null | grep -vE '^\s*#' | grep -E 'system|vendor|odm|product|mi_ext|userdata|metadata'
echo "== firmware (by-name)"
ls /dev/block/by-name/ | tr '\n' ' '; echo
