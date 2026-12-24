#!/usr/bin/env python3
"""Dựng bộ xoá phông của Xiaomi 15 cho cas từ các tệp trong odm của OTA HyperOS 4 (dada).

make.py <thư mục odm đã giải nén> <thư mục ra>

- libmiphone_capture_bokeh.so: giữ nguyên mã, chỉ đổi tên hai thư viện cần nạp sang libcas_dsp.so.
- libcas_dsp.so: phần chạy trên DSP (Hexagon v68, cas chỉ có v66) được dịch từng lệnh sang C rồi biên dịch
  cho CPU. Kết quả trùng từng byte với bản gốc. Mã dịch ra là của Xiaomi nên chỉ tạo lúc port, không để trong repo.
- các tệp thông số.
"""
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SKEL = "libmialgo_bokeh_effect_cdsp_skel.so"
LIB = "libmiphone_capture_bokeh.so"
FILES = {
    "libmiphone_capture_bokeh.so": "443e9fc650b6fc7ff6fee1aae35456f2e21705757f34197efd32648cdd8236a5",
    "libmialgo_bokeh_effect_cdsp_skel.so": "c690edd624e6eca377410bb4569be8774c5945a445a6b65d9b06415209800231",
    "dualcam_bokeh_params_pro.json": "898728b447d53ebffdf12b18dba5e1831096d26e28e9cbaeb2b8a8fa8222c3e3",
    "dualcam_prebokeh_params_pro.json": "583f7ce7571d1971f7b8e66ed4244ccb5c29f2e3fbcee9dbc63d71543b0b831b",
    "mdbokeh_ngt.bin": "01663c36e360dd67979cf912978bec12ad8d5074a13c68c91a229c5e2dae3922",
    "NGT_compressed.bin": "b952a164ce88e31ec5435cd9ec6ef2cf62ab56b8163dcc2d5d76afa1b8d65dfd",
    "norm_circle.bin": "89f5daf7f908781c01d4cfc90f74ca021929cbf261228cda365d26e19a56d8c2",
}
OUT = "libcas_dsp.so"
LLVM = os.environ.get("LLVM_SUFFIX", "-18")
ARM = ["--target=aarch64-linux-android30", "-mcpu=cortex-a76", "-fPIC"]


def die(msg):
    sys.exit(f"[LOI] xi15: {msg}")


def run(*cmd, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if p.returncode:
        die(f"{' '.join(cmd[:3])}: {p.stderr[-2000:]}")
    return p.stdout


def find(root, name):
    for p in sorted(glob.glob(f"{glob.escape(root)}/**/{name}", recursive=True)):
        with open(p, "rb") as f:
            data = f.read()
        if hashlib.sha256(data).hexdigest() == FILES[name]:
            return data
    return die(f"không thấy đúng bản {name} trong {root}")


def rename(d):
    for old in (b"libcdsprpc.so", b"libmiaio_head_seg.so"):
        if d.count(b"\0" + old + b"\0") != 1:
            die(f"{LIB}: không thấy đúng một tên {old.decode()}")
        d = d.replace(b"\0" + old + b"\0", b"\0" + OUT.encode().ljust(len(old), b"\0") + b"\0")
    return d


def levels(text):
    """Mức mờ tối đa -> tệp thông số; blur.cpp chọn mức theo khẩu độ."""
    for level in range(24, 81, 8):
        t = text
        for side, v in (("back", level), ("fore", level // 2)):
            t, n = re.subn(rf'("max_rendor_blurlevel_{side}": )\d+', rf"\g<1>{v}", t)
            if n != 2:
                die(f"tệp thông số có {n} mức mờ {side}")
        yield f"cas_bokeh_{level}.json", t.encode()


def main():
    src, dst = map(os.path.abspath, sys.argv[1:3])
    got = {n: find(src, n) for n in FILES}
    with tempfile.TemporaryDirectory() as w:
        with open(f"{w}/{SKEL}", "wb") as f:
            f.write(got.pop(SKEL))
        env = {**os.environ, "SKEL": f"{w}/{SKEL}", "PYTHONDONTWRITEBYTECODE": "1"}
        with open(f"{w}/d.s", "w") as f:
            f.write(run(f"llvm-objdump{LLVM}", "-d", "--mcpu=hexagonv68",
                        "--mattr=+hvxv68,+hvx-length128b,+hvx-qfloat,+hvx-ieee-fp", f"{w}/{SKEL}"))
        os.mkdir(f"{w}/ra")
        print(run(sys.executable, f"{HERE}/dich.py", "ra", cwd=w, env=env).strip())
        with open(f"{w}/anh.S", "w") as f:
            f.write('.section .rodata\n.global hx_anh\n.global hx_anh_het\n.balign 128\nhx_anh: .incbin "anh.bin"\nhx_anh_het:\n')
        with open(f"{w}/rong.c", "w"):
            pass
        # không đổi thứ tự hay gộp phép tính số thực, để khớp từng byte
        opt = [f"clang{LLVM}", *ARM, "-O2", "-w", "-ffreestanding", "-fbuiltin", "-ffp-contract=off", "-mno-outline-atomics",
               "-DTU_DO", f"-I{HERE}", f"-I{w}", "-c"]
        jobs = sorted(glob.glob(f"{w}/ra/o*.c")) + [f"{w}/anh.S", f"{w}/rong.c"]
        with ThreadPoolExecutor(os.cpu_count()) as ex:
            list(ex.map(lambda c: run(*opt, c, "-o", f"{c}.o", cwd=w), jobs))
        ld = [f"ld.lld{LLVM}", "-m", "aarch64linux", "-shared", "-z", "max-page-size=16384", "--hash-style=gnu"]
        libs = ["libc.so", "libm.so", "libdl.so", "liblog.so"]
        for n in libs:   # chỉ để ghi tên thư viện cần nạp
            run(*ld, "-soname", n, f"{w}/rong.c.o", "-o", f"{w}/{n}")
        run(*ld, "-s", "-soname", OUT, "--no-as-needed", *(j + ".o" for j in jobs), f"{HERE}/../prebuilt/xi15_rt.o",
            *(f"{w}/{n}" for n in libs), "-o", f"{w}/{OUT}")
        with open(f"{w}/{OUT}", "rb") as f:
            got[OUT] = f.read()
    got[LIB] = rename(got[LIB])
    got.update(levels(got.pop("dualcam_bokeh_params_pro.json").decode()))
    shutil.rmtree(dst, ignore_errors=True)
    os.makedirs(dst)
    for n, data in got.items():
        with open(f"{dst}/{n}", "wb") as f:
            f.write(data)
    print(f"xoá phông Xiaomi 15: {len(got)} tệp, {sum(map(len, got.values())) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
