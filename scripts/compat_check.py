#!/usr/bin/env python3
"""Dừng build khi system của máy nguồn chắc chắn không chạy được trên vendor của cas.

compat_check.py <cây system/system_ext/product> <thư mục vendor> <phiên bản kernel>
Lỗi (thoát 1): thiếu VNDK, thiếu ánh xạ SELinux, thiếu runtime 32-bit.
Cảnh báo: VINTF level cũ, kernel thấp hơn mức Android yêu cầu.
"""
import os
import re
import sys


def prop(path, key):
    try:
        with open(path, errors="replace") as f:
            for line in f:
                if line.startswith(key + "="):
                    return line.split("=", 1)[1].strip()
    except OSError:
        pass
    return ""


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def services_32bit(vendor):
    out = []
    for sub in ("bin", "bin/hw"):
        d = os.path.join(vendor, sub)
        for name in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            p = os.path.join(d, name)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    if f.read(5) == b"\x7fELF\x01":
                        out.append(name)
    return out


def main():
    tree, vendor, kernel = sys.argv[1:4]
    system = os.path.join(tree, "system/system")
    errors, warnings = [], []

    vndk = (prop(f"{vendor}/build.prop", "ro.vndk.version")
            or prop(f"{vendor}/default.prop", "ro.vndk.version"))
    if not vndk:
        warnings.append("vendor không khai ro.vndk.version, bỏ qua kiểm tra VNDK")
    else:
        apex = f"{tree}/system_ext/apex"
        names = os.listdir(apex) if os.path.isdir(apex) else []
        if not any(re.match(rf"com\.android\.vndk\.v{vndk}\.c?apex$", n) for n in names):
            errors.append(f"vendor cần VNDK v{vndk} nhưng system_ext/apex không có")

    ver = read(f"{vendor}/etc/selinux/plat_sepolicy_vers.txt").strip()
    if not ver:
        errors.append("không đọc được phiên bản sepolicy của vendor")
    elif not os.path.isfile(f"{system}/etc/selinux/mapping/{ver}.cil"):
        errors.append(f"vendor dùng sepolicy {ver} nhưng system không có mapping/{ver}.cil")

    svc = services_32bit(vendor)
    if svc and not os.path.lexists(f"{system}/bin/linker"):
        errors.append("system chỉ có 64-bit, vendor có dịch vụ 32-bit: " + ", ".join(svc))

    level = re.search(r'target-level="(\d+)"', read(f"{vendor}/etc/vintf/manifest.xml"))
    if level and not os.path.isfile(f"{system}/etc/vintf/compatibility_matrix.{level[1]}.xml"):
        warnings.append(f"system đã bỏ VINTF level {level[1]} của vendor")

    sdk = int(prop(f"{system}/build.prop", "ro.build.version.sdk") or 0)
    need = {37: (5, 10), 36: (5, 4)}.get(min(sdk, 37))
    m = re.match(r"(\d+)\.(\d+)", kernel)
    if need and m and (int(m[1]), int(m[2])) < need:
        warnings.append(f"kernel {m[0]} thấp hơn mức {need[0]}.{need[1]}: "
                        "bộ nạp BPF có thể từ chối, làm hỏng mạng (netd)")

    for w in warnings:
        print(f"  [CANH BAO] {w}")
    for e in errors:
        print(f"  [KHONG TUONG THICH] {e}", file=sys.stderr)
    if errors:
        print("[LOI] ROM này sẽ không khởi động được trên máy, dừng build.", file=sys.stderr)
        return 1
    print("  kiểm tra tương thích: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
