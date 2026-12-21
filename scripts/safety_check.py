#!/usr/bin/env python3
"""Chặn build nếu cây ROM có thay đổi làm yếu bảo mật.

Dự án này cố ý không có tuỳ chọn tắt mã hoá, tắt AVB, bỏ kiểm tra chữ ký APK
hay bật ADB ngầm. Script này dừng build nếu thấy các dấu hiệu đó trong
system/system_ext/product/mi_ext (do bản nguồn hoặc file thêm tay mang vào).
"""
import os
import re
import sys

BAD_PROPS = {
    "ro.adb.secure": "0",          # ADB không cần xác nhận
    "ro.secure": "0",
    "ro.debuggable": "1",
    "persist.service.adb.enable": "1",
    "ro.boot.selinux": "permissive",
}
BAD_FILES = ("adb_keys",)          # khoá ADB cài sẵn
BAD_RC = re.compile(r"service\.adb\.tcp\.port|adbd.*5555|setenforce\s+0")


def main():
    tree = sys.argv[1]
    problems = []
    for dirpath, _, files in os.walk(tree):
        for name in files:
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, tree)
            if name in BAD_FILES:
                problems.append(f"{rel}: khoá ADB cài sẵn")
            if name.endswith(".prop"):
                with open(path, errors="ignore") as f:
                    for line in f:
                        k, _, v = line.strip().partition("=")
                        if BAD_PROPS.get(k) == v.strip():
                            problems.append(f"{rel}: {k}={v.strip()}")
            elif name.endswith(".rc"):
                with open(path, errors="ignore") as f:
                    for n, line in enumerate(f, 1):
                        if BAD_RC.search(line) and not line.lstrip().startswith("#"):
                            problems.append(f"{rel}:{n}: {line.strip()}")
    if problems:
        print("[LOI] Phát hiện thay đổi làm yếu bảo mật:")
        for p in problems:
            print("   ", p)
        sys.exit(1)
    print("  kiểm tra an toàn: OK")


if __name__ == "__main__":
    main()
