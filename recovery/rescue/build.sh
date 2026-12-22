#!/bin/sh
# Tạo hai zip nhỏ flash qua TWRP. Cách dùng: build.sh <thư mục ra>
#   cas_rescue_back_to_HyperOS3.zip : gom log + dọn cờ Android 17 để về HyperOS 3
#   cas_collect_logs.zip            : chỉ gom log
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
make_zip() { # <tên> <dọn cờ 0|1>
    d=$tmp/$1/META-INF/com/google/android
    mkdir -p "$d"
    sed "s/@@CLEAN@@/$2/" "$here/update-binary.template" > "$d/update-binary"
    echo '#dummy' > "$d/updater-script"
    rm -f "$out/$1.zip"
    (cd "$tmp/$1" && zip -q -r -X "$out/$1.zip" META-INF)
}
make_zip cas_rescue_back_to_HyperOS3 1
make_zip cas_collect_logs 0
