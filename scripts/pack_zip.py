#!/usr/bin/env python3
"""Đóng gói zip bằng deflate chạy trên mọi nhân CPU (zip thường chỉ dùng một nhân).

pack_zip.py <file zip ra> <thư mục gốc> <file hoặc thư mục con...>
Mỗi file được chia khối, nén song song rồi nối thành một luồng deflate chuẩn, nên
unzip, TWRP và trình cài đặt đọc được như zip bình thường. Tự dùng ZIP64 khi >4 GB.
"""
import collections
import concurrent.futures
import os
import sys
import zipfile
import zlib

CHUNK = 4 << 20
LEVEL = 6


def deflate(data, last):
    c = zlib.compressobj(LEVEL, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush(zlib.Z_FINISH if last else zlib.Z_SYNC_FLUSH)


def add(zf, pool, workers, path, name):
    info = zipfile.ZipInfo.from_file(path, name)
    size = os.path.getsize(path)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.file_size = size
    info.CRC = info.compress_size = 0  # ghi lại sau khi nén xong
    big = size * 1.05 > zipfile.ZIP64_LIMIT
    out = zf.fp
    info.header_offset = out.tell()
    out.write(info.FileHeader(zip64=big))
    crc = read = packed = 0
    queue = collections.deque()
    with open(path, "rb") as f:
        while True:
            data = f.read(CHUNK)
            read += len(data)
            crc = zlib.crc32(data, crc)
            last = read >= size or not data
            queue.append(pool.submit(deflate, data, last))
            while queue and (last or len(queue) >= workers * 2):
                block = queue.popleft().result()
                packed += len(block)
                out.write(block)
            if last:
                break
    if read != size:
        sys.exit(f"[LOI] {path} đổi kích thước khi đang nén")
    info.CRC, info.compress_size = crc, packed
    end = out.tell()
    out.seek(info.header_offset)
    out.write(info.FileHeader(zip64=big))
    out.seek(end)
    zf.start_dir = end
    zf.filelist.append(info)
    zf.NameToInfo[name] = info
    zf._didModify = True


def main():
    dst, root, items = sys.argv[1], sys.argv[2], sys.argv[3:]
    files = []
    for item in items:
        top = os.path.join(root, item)
        if os.path.isfile(top):
            files.append(top)
        elif os.path.isdir(top):
            for d, dirs, names in os.walk(top):
                dirs.sort()
                files += [os.path.join(d, n) for n in sorted(names)]
        else:
            sys.exit(f"[LOI] không có {top}")
    workers = os.cpu_count() or 2
    with concurrent.futures.ThreadPoolExecutor(workers) as pool, \
            zipfile.ZipFile(dst + ".tmp", "w") as zf:
        for path in files:
            add(zf, pool, workers, path, os.path.relpath(path, root))
    os.replace(dst + ".tmp", dst)


if __name__ == "__main__":
    main()
