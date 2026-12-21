#!/usr/bin/env python3
"""Thêm fs_config / file_contexts cho các file mới chép vào cây phân vùng.

extract.erofs chỉ ghi metadata cho file có sẵn trong ảnh gốc. File chép thêm
(overlay, VNDK apex, file của cas) cần một dòng cho mỗi đường dẫn, nếu không
mkfs.erofs sẽ gán quyền/nhãn mặc định sai.

Cách dùng: fsmeta.py <tree> <config_dir> <part...>
"""
import os
import sys


def load(path):
    keys = set()
    if os.path.exists(path):
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            for line in f:
                if line.strip():
                    keys.add(line.split()[0])
    return keys


def main():
    tree, cfg, parts = sys.argv[1], sys.argv[2], sys.argv[3:]
    for part in parts:
        root = os.path.join(tree, part)
        fsc = os.path.join(cfg, f"{part}_fs_config")
        fctx = os.path.join(cfg, f"{part}_file_contexts")
        known = load(fsc)
        known_ctx = load(fctx)
        label = "u:object_r:system_file:s0"
        add_fs, add_ctx = [], []
        for dirpath, dirnames, filenames in os.walk(root):
            for name in dirnames + filenames:
                full = os.path.join(dirpath, name)
                rel = os.path.relpath(full, tree)
                if rel in known:
                    continue
                is_dir = os.path.isdir(full) and not os.path.islink(full)
                mode = "0755" if is_dir else "0644"
                if os.path.islink(full):
                    add_fs.append(f"{rel} 0 0 0644 {os.readlink(full)}")
                else:
                    add_fs.append(f"{rel} 0 0 {mode}")
                ctx_key = "/" + rel.replace(".", "\\.").replace("+", "\\+")
                if ctx_key not in known_ctx:
                    add_ctx.append(f"{ctx_key} {label}")
        if add_fs:
            with open(fsc, "a", encoding="utf-8", errors="surrogateescape") as f:
                f.write("\n".join(add_fs) + "\n")
        if add_ctx:
            with open(fctx, "a", encoding="utf-8", errors="surrogateescape") as f:
                f.write("\n".join(add_ctx) + "\n")
        print(f"  {part}: +{len(add_fs)} fs_config, +{len(add_ctx)} file_contexts")


if __name__ == "__main__":
    main()
