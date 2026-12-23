#!/usr/bin/env python3
"""Lấy mạng sửa độ sâu ảnh chân dung của Xiaomi 15 từ OTA HyperOS 4 chính thức.

fetch_depth.py <file ra>

File nằm trong phân vùng odm, phần mà bản port không dùng tới. Các khối của nó nằm liền nhau
nên chỉ tải ba đoạn payload (5 MB) thay vì cả odm (3,4 GB), rồi tự giải LZ4 của erofs.
"""
import base64
import hashlib
import os
import struct
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor

from fetch_ai import get, saved

URL = ("https://cdnorg.d.miui.com/OS4.0.2.0.XOCMIXM/"
       "dada_global-ota_full-OS4.0.2.0.XOCMIXM-user-17.0-aa5f679c72.zip")
BLOBS = ((2138261490, 1604832), (2139866322, 1813056), (2141679378, 1691792))
START, PAGE = 876544, 4096   # vị trí file trong ba đoạn đã bung
SHA = "cbddf0eede6715fe5aeb34e51cbf42e3059619ce5905d520d0ee676d9076b0f7"
# số byte sau khi giải của từng khối 4 KiB
SIZES = zlib.decompress(base64.b85decode(
    b"c-qaDdrZ}37{|X!i!zOKQ!Ym?N0gHX5JC$O5Xnhi(gw>KS^XiIR@P{4nbk<CS!<<}rP45Gi!sOMrIvzp89GdzAW2eG5~hV~Z"
    b"q=-``}+L$`!UX#=XB0S!XMu~@9(*OpXYtg`=0z5Y3DQ2mWk5BNs=#4`f7sIl^|^Z7g-;6OKs?10^7hlz=mzIVUL$06Q#@Op2"
    b"M#=Rw_a6Ns_X_B5Z3s(%tyJiqAUom16${zvIX`e6PA$dNNtsjlBomXK?xpISSi##BENImQ9xKAtoJN5`Kl?d208epF#eW<k-"
    b"jehv=J#sb#&L+9hdHLxyDcO0n>Xq0g<z<*Cwz>2N~+jqmH!vtxUM{I%#Fohn5~OCODw60m&->f!YkvJRi-DbjkM^aQo-#Cyp"
    b"(5&citms77A9D&CgIGn|&3fm*__Yl`W{z7<{VlSib{ph{awxz>~J!rw+K-{<F?Zoytwq5j5PmRsk<|5alkHr3Nyg8pJ{Qtog"
    b"Mczejv&Wghi@gk<&tf}?-vV^MVP6WL0(g~UyLE<C1CLa`pC(Twy!Mi(i23}QDa}H+0^QsMb3az0tIA^U=%ohRJmSuy&qL0?M"
    b"f!!D=ZQ}yXN8mVWtUtI=?+joPWsu{A9}i;SVz3cw+TLt$fMu|;(C}v8GCv^Gyj@BZAR}jW{>}3>Q+%JgI;{hp@P`c;5F7Q$k"
    b"o{HBYz$FBd9eEzlhRnwA3X%0M5WiwkxBR8s~_qq()ARsr!O+&`Yjrc%^v)$Nt|a1GC^?0?HkM{koXL9Qbx|<~O=cT_<y&${c"
    b"p1?@SrK9t;%0|3UC+kRFVgpMh%+GygNm)OB-~4zj+$8TfHZ==C;&JnEeQoi1~oZ4WKB9UiCPu?-%%*503kM+ZE1!o%kq-dXk"
    b"|6HYVf>n!*^#NLcEQ9y6s(8r6`JijM4livE!txX#ly{+V&6wp@>Xm$kOD;wO8u~&zzGt*0t4&x4{pQbR*Of@K_-eM3Hq~;Ce"
    b"-{c<nuH^o4yUg_^Y_)L%wsPaVIL&o3Tvx}M>o;xY+vN#Rr<j}_yhAU872HV=5&IPABmV*9LTW4_KKC~6`0?S*wj1sz6HOcgA"
    b"6q!W438qa!RHoEfc?~{$>AL=G<E%XPQjy@`{p>hy}W&W&hU7&!=u%>n-T~39JY8EIom7_{d^j!QD12C==S5$3y%X{)BinuzH"
    b"|oexy8zDpe_#^Z^m8hT{7oBmNzap+x#80Gt(W!+|Hc;AphIUJsVvGI0WL^lgr4_*t6KHgUD9=I=~iu8_2m2WUyX`Up{z@y`N"
    b"3a_mMTkEFs6W`2T?42l!PZ+g#=zH)5*=r$HsTJ;)9CMiaZ%`2R3Xy0e&jjyL%gP{em!5pUgWVzKXGMwe2D{&zWQ1l$cbSu%Z"
    b"){$3C<NH;c&ycr<J@4G+OGVrjqwuO)<We9tX8}xlKfS=tqGVW~y<1Fd$(?wZww4ZLw2;iDONQR2x<bJhlJA&9I3~{Z<0QyN+"
    b"&`l5ETk;<@wqE7=h4b6IF$ABne!r(+i1DB680lY1tuYA"))


def lz4(src, size):
    """Giải một khối LZ4 của erofs: phần đệm 0 nằm ở đầu khối."""
    i, out = len(src) - len(src.lstrip(b"\0")), bytearray()
    while True:
        token = src[i]
        i += 1
        n = token >> 4
        while n >= 15 and src[i] == 255:
            n, i = n + 255, i + 1
        if token >> 4 == 15:
            n, i = n + src[i], i + 1
        out += src[i:i + n]
        i += n
        if len(out) >= size or i >= len(src):
            return bytes(out[:size])
        back = src[i] | src[i + 1] << 8
        i += 2
        n = token & 15
        if n == 15:
            while src[i] == 255:
                n, i = n + 255, i + 1
            n, i = n + src[i], i + 1
        for _ in range(n + 4):
            out.append(out[-back])


def main():
    dst = sys.argv[1]
    if saved(dst, SHA):
        print("  mạng độ sâu: dùng bản đã lưu")
        return
    with ThreadPoolExecutor(3) as pool:
        image = b"".join(pool.map(lambda b: get(URL, *b), BLOBS))
    out = bytearray()
    for k, (size,) in enumerate(struct.iter_unpack("<I", SIZES)):
        block = image[START + k * PAGE:START + (k + 1) * PAGE]
        out += block[:size] if size <= PAGE else lz4(block, size)
    if hashlib.sha256(out).hexdigest() != SHA:
        sys.exit(f"[LOI] fetch_depth: mã băm lạ {hashlib.sha256(out).hexdigest()}")
    os.makedirs(os.path.dirname(dst) or ".", exist_ok=True)
    with open(dst + ".tmp", "wb") as f:
        f.write(out)
    os.replace(dst + ".tmp", dst)
    print("  mạng độ sâu: đã tải 5 MB từ OTA HyperOS 4 của Xiaomi 15")


if __name__ == "__main__":
    main()
