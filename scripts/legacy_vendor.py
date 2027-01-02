#!/usr/bin/env python3
"""Ghép system Android 17 (chỉ 64-bit) với vendor gốc Xiaomi đời cũ của cas.

legacy_vendor.py <cây ROM nguồn> <cây ROM gốc> <thư mục launcher đã build> <thư mục policy> <NQNfcNci.apk> <thư mục AI> <thư mục xoá phông> <thư mục driver GPU>
Cây có dạng <cây>/<phân vùng>/... và <cây>/config/<phân vùng>_{fs_config,file_contexts}.
Mỗi bước dừng build nếu không tìm thấy thứ cần sửa, để không ra ROM sửa dở.
"""
import filecmp
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib

import fetch_speaker
import patch_camera
import tune_video
import usb_audio

T, B, LAUNCHERS, POLICY, NFC_APK, AI, BLUR, GPU, SPEAKER = sys.argv[1:10]
V = f"{B}/vendor"
LABEL = "u:object_r:%s:s0"
BUILD = os.environ.get("BUILD_ID") or str(int(time.time()))   # port.sh đặt, trùng với tên zip

# Dịch vụ 32-bit không có bản 64-bit. Tắt cả file init lẫn khai báo VINTF: để
# sót khai báo thì system_server sẽ chờ mãi một dịch vụ không bao giờ chạy.
DROP = {
    "phát DRM truyền hình (MediaCas)": ["bin/hw/android.hardware.cas@1.2-service",
                           "etc/init/android.hardware.cas@1.2-service.rc",
                           "etc/vintf/manifest/android.hardware.cas@1.2-service.xml"],
    "OMX (Android 17 đã bỏ, codecs() khai lại qua Codec2)": ["bin/hw/android.hardware.media.omx@1.0-service",
                           "etc/init/android.hardware.media.omx@1.0-service.rc"],
    "SIM ảo Xiaomi": ["bin/vsimd", "etc/init/vendor.xiaomi.hardware.vsimapp@1.0-service.rc",
                      "etc/vintf/manifest/manifest_vendor.xiaomi.hardware.vsimapp.xml"],
    "antdtx": ["bin/antdtx", "etc/init/vendor.xiaomi.hardware.antdtx@1.0-service.rc",
               "etc/vintf/manifest/manifest_vendor.xiaomi.hardware.antdtx.xml"],
    "tự kiểm tra boringssl 32-bit": ["bin/boringssl_self_test32", "bin/mm-vidc-omx-test"],
}
DROP_HALS = ("android.hardware.media.omx",)

# Miracast chỉ có bản 32-bit và mã nguồn đóng. HyperOS 4 không còn thư viện 32-bit nào,
# nên giữ dịch vụ này kèm đúng bộ thư viện nó cần, xem miracast().
WFD = "bin/wifidisplayhalservice"
WFD_RC = "etc/init/com.qualcomm.qti.wifidisplayhal@1.0-service.rc"
WFD_EXTRA = ("lib/hw/android.hardware.graphics.mapper@3.0-impl-qti-display.so",
             "lib/hw/android.hardware.graphics.mapper@4.0-impl-qti-display.so")
keep32 = set()       # thư viện 32-bit của vendor phải giữ
runtime32 = {}       # tên -> đường dẫn nguồn, lấy từ ROM gốc


def log(msg):
    print(f"  [vendor cũ] {msg}")


def die(msg):
    sys.exit(f"[LOI] legacy_vendor: {msg}")


def read(p):
    with open(p, encoding="utf-8", errors="surrogateescape") as f:
        return f.read()


def write(p, s):
    # ghi file mới rồi đổi tên: cây ROM có thể là hard link tới cache
    with open(p + ".tmp", "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(s)
    shutil.copymode(p, p + ".tmp")
    os.replace(p + ".tmp", p)


def append(p, s):
    write(p, read(p) + s)


def sub(p, pattern, repl, required=True):
    s, n = re.subn(pattern, repl, read(p), flags=re.M)
    if required and not n:
        die(f"không thấy /{pattern}/ trong {p}")
    write(p, s)
    return n


def add_meta(tree, rel, label, mode="0644", owner="0 0"):
    part = rel.split("/", 1)[0]
    append(f"{tree}/config/{part}_fs_config", f"{rel} {owner} {mode}\n")
    append(f"{tree}/config/{part}_file_contexts",
           "/" + rel.replace(".", "\\.") + f" {LABEL % label}\n")


def copy_new(src, tree, rel, label, mode="0644"):
    dst = f"{tree}/{rel}"
    if os.path.lexists(dst):
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    add_meta(tree, rel, label, mode)


def signer(apk):
    """Chứng thư ký APK, nằm nguyên trong khối PKCS7 của chữ ký v1."""
    with zipfile.ZipFile(apk) as z:
        n = [x for x in z.namelist() if re.fullmatch(r"META-INF/[^/]+\.(RSA|EC|DSA)", x)]
        blob = z.read(n[0]) if n else die(f"{apk} không có chữ ký v1")
    i = blob.index(b"\x30\x82", 40)
    return blob[i:i + 4 + int.from_bytes(blob[i + 2:i + 4], "big")]


def same_key(new, old):
    # khác khoá thì app không được dùng chung UID hệ thống
    if signer(new) != signer(old):
        die(f"{new} và {old} khác khoá ký")


def dex_has(apk, text):
    with zipfile.ZipFile(apk) as z:
        return any(text in z.read(n) for n in z.namelist() if n.endswith(".dex"))


def sepolicy():
    ver = read(f"{V}/etc/selinux/plat_sepolicy_vers.txt").strip()
    n = 0
    for part in ("system/system", "system_ext", "product"):
        for name in (f"{ver}.cil", f"{ver}.compat.cil"):
            rel = f"{part}/etc/selinux/mapping/{name}"
            if os.path.isfile(f"{B}/{rel}"):
                copy_new(f"{B}/{rel}", T, rel, "system_file")
                n += 1
    if n < 3:
        die(f"ROM gốc thiếu bảng ánh xạ sepolicy {ver}")
    log(f"đã thêm {n} bảng ánh xạ SELinux {ver}")

    # Android 17 tách vài nhãn cũ thành nhãn mới (platform_app -> platform_app_36,
    # sysfs -> sysfs_typec...). Bảng của ROM gốc không biết các nhãn đó nên luật của
    # vendor mất tác dụng, ví dụ app camera không gọi được misys. Lấy phần tách nhãn từ
    # chính bảng 34.0 của ROM nguồn: quyền như trước khi tách, không rộng hơn.
    def mapping(path, version):
        return {k: v.split() for k, v in re.findall(
            r"^\(typeattributeset (\S+)_%s \(([^)]*)\)" % re.escape(version.replace(".", "_")),
            read(path), re.M)}

    sel = f"{T}/system/system/etc/selinux"
    old = f"{sel}/mapping/{ver}.cil"
    have, later = mapping(old, ver), mapping(f"{sel}/mapping/34.0.cil", "34.0")
    used = {t for v in have.values() for t in v}
    split = []
    for k, v in sorted(have.items()):
        split += [(k, t) for t in later.get(k, []) if t not in v and t not in used]
    if ("platform_app", "platform_app_36") not in split:
        die("bảng ánh xạ 34.0 không còn dạng đã biết")
    append(old, "\n" + "".join(
        f"(typeattributeset {k}_{ver.replace('.', '_')} ({t}))\n" for k, t in split))
    log("nối nhãn SELinux mới: " + " ".join(t for _, t in split))

    # Android 17 bỏ nhãn và quyền của /dev/ion (đã thay bằng dma-buf heap), nhưng
    # HAL và kernel của cas vẫn dùng. Chép lại đúng những luật ROM gốc đang có cho
    # các HAL và dịch vụ hệ thống; không thêm quyền mới, không cấp cho app hay shell.
    ctx = f"{V}/etc/selinux/vendor_file_contexts"
    if "/dev/ion" not in read(f"{T}/system/system/etc/selinux/plat_file_contexts") + read(ctx):
        append(ctx, "\n/dev/ion u:object_r:ion_device:s0\n")
    new_cil = "".join(read(p) for p in (
        f"{T}/system/system/etc/selinux/plat_sepolicy.cil",
        f"{T}/system_ext/etc/selinux/system_ext_sepolicy.cil"))
    known = set(re.findall(r"^\(type(?:attribute)? (\S+)\)", new_cil, re.M))
    skip = {"adbd", "shell", "dumpstate"}
    rules = []
    for line in read(f"{B}/system/system/etc/selinux/plat_sepolicy.cil").splitlines():
        m = re.match(r"\(allow (\S+) ion_device ", line)
        if m and m[1] in known and m[1] not in skip and not m[1].startswith("base_typeattr"):
            if line not in new_cil:
                rules.append(line)
    if not rules:
        die("không lấy được luật ion_device từ ROM gốc")
    # driver Adreno của cas mở /dev/ion lúc khởi tạo, thiếu quyền là mất hẳn GPU.
    # graphicsengine là dịch vụ mới của HyperOS 4 dùng Vulkan: cho như surfaceflinger.
    if "graphicsengine" in known:
        sf = next((r for r in rules if r.startswith("(allow surfaceflinger ion_device ")), None)
        if not sf:
            die("ROM gốc không có luật ion cho surfaceflinger")
        rules.append(sf.replace("allow surfaceflinger", "allow graphicsengine"))
    append(f"{V}/etc/selinux/vendor_sepolicy.cil", "\n" + "\n".join(rules) + "\n")
    log(f"khôi phục nhãn /dev/ion và {len(rules)} luật của HAL")


def vndk():
    ver = ""
    for f in ("build.prop", "default.prop"):
        m = re.search(r"^ro\.vndk\.version=(\S+)", read(f"{V}/{f}"), re.M)
        ver = ver or (m[1] if m else "")
    if not ver:
        die("vendor không khai ro.vndk.version")
    m = f"{T}/system_ext/etc/vintf/manifest.xml"
    if f"<version>{ver}</version>\n    </vendor-ndk>" not in read(m):
        sub(m, r"</manifest>", f"    <vendor-ndk>\n        <version>{ver}</version>\n"
                               "    </vendor-ndk>\n</manifest>")
    log(f"khai báo VNDK {ver}")


def vintf():
    """Khai báo để Build.isBuildConsistent() khớp vendor cũ. Thiếu thì mỗi lần mở máy
    hiện "Đã xảy ra sự cố nội bộ với thiết bị của bạn"."""
    ver = read(f"{V}/etc/selinux/plat_sepolicy_vers.txt").strip()
    m = f"{T}/system/system/etc/vintf/compatibility_matrix.device.xml"
    # Bảng ánh xạ của phiên bản này đã được thêm trong sepolicy().
    if f"<sepolicy-version>{ver}</sepolicy-version>" not in read(m):
        sub(m, r"^( *)(</sepolicy>)",
            rf"\1    <sepolicy-version>{ver}</sepolicy-version>\n\1\2")
    # Android 17 đã bỏ dịch vụ này; không file nào trong vendor còn dùng tới.
    sub(f"{V}/etc/vintf/compatibility_matrix.xml",
        r'optional="false"(>\s*<name>android\.frameworks\.schedulerservice</name>)',
        r'optional="true"\1')
    log(f"khai báo VINTF: SELinux {ver}, schedulerservice không bắt buộc")


def needed(path):
    out = subprocess.run(["readelf", "-d", path], check=True, capture_output=True, text=True).stdout
    return re.findall(r"\(NEEDED\).*\[(.+)\]", out)


def miracast_libs(tmp):
    """Tìm đủ bộ thư viện 32-bit cho dịch vụ Miracast. Gọi trước only64()."""
    src = [f"{V}/lib"]
    for name, part in (("com.android.vndk.v30", "system_ext"), ("com.android.runtime", "system/system")):
        apex = f"{B}/{part}/apex/{name}.apex"
        img, out = f"{tmp}/{name}.img", f"{tmp}/{name}"
        os.makedirs(out)
        with zipfile.ZipFile(apex) as z, z.open("apex_payload.img") as i, open(img, "wb") as o:
            shutil.copyfileobj(i, o)
        subprocess.run(["debugfs", "-R", f"rdump /lib {out}", img], check=True, capture_output=True)
        if name.endswith("runtime"):
            subprocess.run(["debugfs", "-R", f"dump /bin/linker {out}/linker", img], check=True,
                           capture_output=True)
            runtime32["linker"] = f"{out}/linker"
            src.append(f"{out}/lib/bionic")
        else:
            src.append(f"{out}/lib")
        os.remove(img)
    src.append(f"{B}/system/system/lib")
    runtime32["libbinder_ndk.so"] = f"{LAUNCHERS}/libbinder_ndk32.so"

    extra = [f"{V}/{x}" for x in WFD_EXTRA if os.path.isfile(f"{V}/{x}")]
    keep32.update(os.path.basename(x) for x in extra)
    todo, seen = [f"{V}/{WFD}"] + extra, {"ld-android.so", "libbinder_ndk.so"}
    while todo:
        for lib in needed(todo.pop()):
            if lib in seen:
                continue
            seen.add(lib)
            p = next((f"{d}/{lib}" for d in src if os.path.isfile(f"{d}/{lib}")), None)
            if not p:
                die(f"Miracast: ROM gốc thiếu thư viện 32-bit {lib}")
            if p.startswith(f"{V}/lib/"):
                keep32.add(lib)
            else:
                runtime32[lib] = p
            todo.append(p)


def miracast():
    # Bộ nạp 32-bit nằm trong vendor vì /system/bin/linker không còn; hai đường dẫn dài bằng nhau
    p = f"{V}/{WFD}"
    with open(p, "rb") as f:
        elf = f.read()
    old, new = b"/system/bin/linker\0", b"/vendor/lib/linker\0"
    if elf[:5] != b"\x7fELF\x01" or elf.count(old) != 1:
        die("Miracast: không đọc được bộ nạp của dịch vụ")
    with open(p + ".tmp", "wb") as f:
        f.write(elf.replace(old, new))
    shutil.copymode(p, p + ".tmp")
    os.replace(p + ".tmp", p)
    for lib, path in sorted(runtime32.items()):
        copy_new(path, B, f"vendor/lib/{lib}", "vendor_file", "0755" if lib == "linker" else "0644")

    # Chỉ chạy khi đang chiếu, cùng lúc với wfdservice của hệ thống; bình thường không tốn RAM hay pin
    sub(f"{V}/{WFD_RC}", r"^(service wifidisplayhalservice .*)$", r"\1\n  disabled")
    rc = f"{T}/system_ext/etc/init/wfdservice.rc"
    for verb in ("start", "stop"):
        sub(rc, rf"^(    {verb} wfdservice64)$", rf"\1\n    {verb} wifidisplayhalservice")
    size = sum(os.path.getsize(f"{V}/lib/{x}") for x in runtime32)
    log(f"Miracast: giữ {len(keep32)} thư viện vendor, thêm {len(runtime32)} thư viện nền "
        f"32-bit ({size >> 20} MiB)")


def only64():
    for svc, binary in (("android.hardware.audio.service", "audio_service"),
                        ("vendor.qti.media.c2@1.0-service", "c2_service")):
        dst = f"{V}/bin/hw/{svc}"
        if not os.path.isfile(dst):
            die(f"vendor không có {svc}")
        os.remove(dst)
        shutil.copyfile(f"{LAUNCHERS}/{binary}", dst)
        log(f"{svc}: thay bằng bản 64-bit")
    for kind in ("base", "ext"):
        name = f"codec2.vendor.{kind}-arm64.policy"
        rel = f"vendor/etc/seccomp_policy/{name}"
        copy_new(f"{POLICY}/{name}", B, rel, "vendor_configs_file")

    for what, files in DROP.items():
        for f in files:
            if not os.path.lexists(f"{V}/{f}"):
                die(f"vendor không có {f}")
            os.remove(f"{V}/{f}")
        log(f"bỏ dịch vụ 32-bit: {what}")
    m = f"{V}/etc/vintf/manifest.xml"
    s = read(m)
    for hal in DROP_HALS:
        s, n = re.subn(r"    <hal [^>]*>\s*<name>" + re.escape(hal) + r"</name>.*?</hal>\n", "",
                       s, flags=re.S)
        if n != 1:
            die(f"manifest vendor: {hal} xuất hiện {n} lần")
    write(m, s)

    sub(f"{V}/default.prop", r"^ro\.zygote=zygote64_32$", "ro.zygote=zygote64")
    # Mặc định của mediaserver_dynamic_QCOM.rc là mediaserver32, file không có trong donor:
    # thiếu thuộc tính này thì media.player không bao giờ chạy, hỏng cả phát lẫn quay video.
    append(f"{V}/build.prop", "\nro.mediaserver.64b.enable=true\n")
    for f, part in ((f"{V}/build.prop", "vendor"), (f"{B}/odm/etc/build.prop", "odm")):
        sub(f, rf"^(ro\.{part}\.product\.cpu\.abilist)=.*$", r"\1=arm64-v8a")
        sub(f, rf"^(ro\.{part}\.product\.cpu\.abilist32)=.*$", r"\1=")
    rc = f"{V}/etc/init/boringssl_self_test.rc"
    sub(rc, r"^on early-init && property:ro\.product\.cpu\.abilist32=\*\n.*\n", "")
    sub(rc, r"^service boringssl_self_test32_vendor(?:.*\n)(?:[ \t]+.*\n)+", "")

    # Thư viện 32-bit giờ không ai nạp được. Giữ lib/rfsa (chạy trên DSP) và lib/modules.
    freed = 0
    for sub_dir in ("", "hw", "egl", "soundfx"):
        d = f"{V}/lib/{sub_dir}"
        for name in os.listdir(d) if os.path.isdir(d) else []:
            p = os.path.join(d, name)
            if name.endswith(".so") and not os.path.islink(p) and os.path.isfile(p):
                with open(p, "rb") as f:
                    if f.read(5) != b"\x7fELF\x01":
                        continue
                if name in keep32:
                    continue
                freed += os.path.getsize(p)
                os.remove(p)
    log(f"xoá thư viện 32-bit không còn dùng: {freed >> 20} MiB")


def ueventd():
    """Android 17 chỉ còn đọc /vendor/etc/ueventd.rc. Vendor của cas để file ở đường
    dẫn cũ /vendor/ueventd.rc nên mọi quyền /dev bị bỏ qua: keymaster không mở được
    /dev/qseecom, vold chờ khoá giải mã mãi và máy đứng ở logo Mi."""
    for part in ("vendor", "odm"):
        old, rel = f"{B}/{part}/ueventd.rc", f"{part}/etc/ueventd.rc"
        if not os.path.isfile(old):
            continue
        if os.path.lexists(f"{B}/{rel}"):
            die(f"{part} có cả hai file ueventd.rc, cần gộp tay")
        copy_new(old, B, rel, "vendor_configs_file")
        log(f"/{rel} <- /{part}/ueventd.rc")
    if "/dev/qseecom" not in read(f"{V}/etc/ueventd.rc"):
        die("ueventd.rc của vendor không có quyền /dev/qseecom")


def storage_key():
    """Keymaster 4.0 của Qualcomm chỉ cho xuất khoá mã hoá dữ liệu khi lúc tạo có nhãn
    riêng FBE_ICE (16201). vold của ROM gốc có gửi, vold của Android 17 chỉ gửi
    STORAGE_KEY (722) nên bước enablefilecrypto lỗi UNSUPPORTED_KEY_FORMAT và máy tự
    vào recovery. libkm_compat mới vẫn chuyển FBE_ICE xuống HAL, chỉ cần đổi nhãn."""
    storage, ice = 0x2D2, 0x3F49

    def movz(reg, imm):
        return (0x52800000 | imm << 5 | reg).to_bytes(4, "little")

    def tag_sites(data, tag):
        """Vị trí các lệnh mov wN, #tag mà ngay sau đó có movk wN, #0x7000, lsl #16."""
        out = []
        for reg in range(31):
            movk = (0x72A00000 | 0x7000 << 5 | reg).to_bytes(4, "little")
            i = data.find(movz(reg, tag))
            while i >= 0:
                if i % 4 == 0 and movk in (data[j:j + 4] for j in range(i + 4, i + 20, 4)):
                    out.append((i, reg))
                i = data.find(movz(reg, tag), i + 1)
        return out

    def load(path):
        with open(path, "rb") as f:
            return f.read()

    if not tag_sites(load(f"{B}/system/system/bin/vold"), ice):
        die("vold của ROM gốc không dùng FBE_ICE, cần xem lại cách vá khoá lưu trữ")
    if not tag_sites(load(f"{T}/system/system/lib64/libkm_compat.so"), ice):
        die("libkm_compat của ROM nguồn không còn hiểu FBE_ICE")
    path = f"{T}/system/system/bin/vold"
    data = load(path)
    if tag_sites(data, ice):
        log("vold của ROM nguồn đã có FBE_ICE")
        return
    sites = tag_sites(data, storage)
    if len(sites) != 1:
        die(f"vold: cần đúng 1 chỗ gán STORAGE_KEY, thấy {len(sites)}")
    off, reg = sites[0]
    with open(path + ".tmp", "wb") as f:
        f.write(data[:off] + movz(reg, ice) + data[off + 4:])
    shutil.copymode(path, path + ".tmp")
    os.replace(path + ".tmp", path)
    log("vold tạo khoá lưu trữ bằng nhãn FBE_ICE của Qualcomm")


def bootlog():
    """Lưu log khởi động vào phân vùng cache để còn đọc được khi máy không lên."""
    src = os.path.join(os.path.dirname(POLICY.rstrip("/")), "bootlog")
    copy_new(f"{src}/cas_bootlog.sh", T, "system_ext/bin/cas_bootlog.sh", "system_file")
    copy_new(f"{src}/cas_bootlog.rc", T, "system_ext/etc/init/cas_bootlog.rc", "system_file")
    sel = f"{T}/system_ext/etc/selinux"
    append(f"{sel}/system_ext_sepolicy.cil", "\n" + read(f"{src}/cas_bootlog.cil"))
    append(f"{sel}/system_ext_file_contexts",
           "\n/mnt/cas_log u:object_r:cache_file:s0\n"
           "/mnt/cas_log/bootlog(/.*)? u:object_r:cas_bootlog_file:s0\n")
    log("dịch vụ tự lưu log khởi động")


def fingerprint():
    """Dịch vụ vân tay dưới màn hình của ROM gốc: chạm vào vùng cảm biến thì chiếu
    đốm sáng rồi báo màn hình đã sẵn sàng. Nó chỉ chịu chạy trên SDK 35; các hàm hệ
    thống nó dùng còn nguyên trên SDK 37 nên chỉ cần đổi con số này."""
    jar = "system_ext/framework/cas-fod.jar"
    rc = "system_ext/etc/init/cas-fod.rc"
    if not os.path.isfile(f"{B}/{jar}"):
        log("ROM gốc không có dịch vụ vân tay cas-fod")
        return
    with zipfile.ZipFile(f"{B}/{jar}") as z:
        dex = bytearray(z.read("classes.dex"))
        names = [n for n in z.namelist() if n != "classes.dex" and not n.startswith("META-INF/")]
        if names:
            die(f"cas-fod.jar có nội dung lạ: {names}")
    sdk = int(re.search(r"^ro\.build\.version\.sdk=(\d+)", read(f"{T}/system/system/build.prop"),
                        re.M)[1])
    # const/16 v1, #35 ; if-ne v0, v1  (Build.VERSION.SDK_INT != 35)
    old = bytes.fromhex("130123003310")
    if dex.count(old) != 1:
        die("cas-fod.jar khác bản đã kiểm tra")
    dex[dex.index(old) + 2] = sdk
    # Lúc rảnh, dịch vụ thức dậy 20 lần mỗi giây chỉ để tắt đốm sáng đang tắt sẵn (đo được 3% một nhân
    # CPU suốt ngày). Đặt và nhấc ngón đi đường riêng, vòng này chỉ canh ngón giữ quá 3 giây.
    # const-wide/16 v2, #50 ; invoke-virtual {v0, v13, v2, v3}, Handler.postDelayed
    old = bytes.fromhex("160232006e40")
    if dex.count(old) != 1:
        die("cas-fod.jar khác bản đã kiểm tra (vòng canh)")
    i = dex.index(old) + 2
    dex[i:i + 2] = (500).to_bytes(2, "little")
    dex[12:32] = hashlib.sha1(dex[32:]).digest()
    dex[8:12] = zlib.adler32(dex[12:]).to_bytes(4, "little")
    os.makedirs(os.path.dirname(f"{T}/{jar}"), exist_ok=True)
    with zipfile.ZipFile(f"{T}/{jar}", "w", zipfile.ZIP_STORED) as z:
        # Máy lấy lớp ở file dex đứng trước: lớp đọc cảm ứng nhẹ hơn, xem devices/cas/fod
        src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "devices/cas/fod")
        with open(f"{src}/touchframes.dex", "rb") as f:
            z.writestr(zipfile.ZipInfo("classes.dex", (2009, 1, 1, 0, 0, 0)), f.read())
        z.writestr(zipfile.ZipInfo("classes2.dex", (2009, 1, 1, 0, 0, 0)), bytes(dex))
    add_meta(T, jar, "system_file")
    copy_new(f"{B}/{rc}", T, rc, "system_file")
    # ZygiskNext bám vào mọi app_process do init mở vì tưởng là zygote, làm dịch vụ sập 5 lần trong phút
    # đầu sau khi mở máy. Mở qua sh thì init không còn chạy thẳng app_process.
    sub(f"{T}/{rc}", r"^service cas-fod (/system/bin/app_process /system/bin [^\"\n]+)$",
        r'service cas-fod /system/bin/sh -c "exec \1"')

    # luật SELinux riêng của dịch vụ này, giữ nguyên như ROM gốc
    cil = read(f"{B}/system_ext/etc/selinux/system_ext_sepolicy.cil")
    lines = [ln.replace("(cas_fod cas_smooth)", "(cas_fod)") for ln in cil.splitlines()
             if re.search(r"\bcas_fod(_data_file)?\b", ln)]
    if len(lines) < 20:
        die("không lấy được luật SELinux của cas-fod")
    lines.append("(allow cas_fod shell_exec (file (entrypoint)))")
    append(f"{T}/system_ext/etc/selinux/system_ext_sepolicy.cil", "\n" + "\n".join(lines) + "\n")
    append(f"{T}/system_ext/etc/selinux/system_ext_file_contexts",
           "\n/data/misc/cas/fod(/.*)? u:object_r:cas_fod_data_file:s0\n")
    log(f"dịch vụ vân tay cas-fod chuyển sang SDK {sdk}, {len(lines)} luật SELinux")


def rename_strings(d, at, names):
    """Thay chuỗi trong một bảng chuỗi UTF-8 của resources.arsc, trả về bảng mới."""
    kind, head, size, count, styles, flags, start, _ = struct.unpack_from("<HHIIIIII", d, at)
    if kind != 1 or styles or not flags & 0x100:
        die("bảng chuỗi của overlay không đúng dạng đã kiểm tra")
    offsets, body, seen = [], bytearray(), set()
    for i in range(count):
        p = at + start + struct.unpack_from("<I", d, at + head + 4 * i)[0]
        p += 2 if d[p] & 0x80 else 1
        n = d[p]
        p += 1
        if n & 0x80:
            n = (n & 0x7f) << 8 | d[p]
            p += 1
        text = bytes(d[p:p + n]).decode()
        if text in names:
            seen.add(text)
            text = names[text]
        offsets.append(len(body))
        raw = text.encode()
        for n in (len(text.encode("utf-16-le")) // 2, len(raw)):
            body += bytes((n,)) if n < 0x80 else bytes((n >> 8 | 0x80, n & 0xff))
        body += raw + b"\0"
    if seen != set(names):
        die(f"overlay không có {set(names) - seen}")
    body += bytes(-len(body) % 4)
    table = struct.pack(f"<{count}I", *offsets)
    # cờ 1 = đã xếp theo thứ tự, không còn đúng sau khi đổi tên
    return struct.pack("<HHIIIIII", kind, head, head + len(table) + len(body), count, 0,
                       flags & ~1, head + len(table), 0) + table + body, size


def doze():
    """HyperOS 4 dùng MiuiDozeService để bật màn hình khi chạm vân tay lúc máy đang tắt, và khai tên
    nó trong DevicesAndroidOverlay của máy nguồn. File đó đã được thay bằng bản của cas (có tai thỏ,
    góc bo của cas) vốn còn ghi tên dịch vụ của HyperOS 3, nên chạm vào mà màn hình không sáng.
    Bản của cas cũng không khai cờ hình nền màn hình chờ vì HyperOS 3 để sẵn là bật, HyperOS 4 thì tắt;
    mượn chỗ của một mục thừa, FrameworksResCommon_Sys đã khai cùng giá trị."""
    old, new = "com.android.systemui.doze.DozeService", "com.android.keyguard.doze.MiuiDozeService"
    if not dex_has(f"{T}/system_ext/priv-app/MiuiSystemUI/MiuiSystemUI.apk",
                   f"L{new.replace('.', '/')};".encode()):
        die(f"SystemUI không có {new}")
    apk = f"{T}/product/overlay/DevicesAndroidOverlay.apk"
    with open(apk, "rb") as f:
        a = f.read()
    with zipfile.ZipFile(apk) as z:
        info = z.getinfo("resources.arsc")
        d = z.read(info)
    if info.compress_type != zipfile.ZIP_STORED or info.flag_bits & 8:
        die("resources.arsc của DevicesAndroidOverlay không còn nằm nguyên trong APK")
    # bảng chuỗi chung ngay sau phần đầu, rồi tới gói; trong gói có bảng tên riêng
    pool, size = rename_strings(d, 12, {f"com.android.systemui/{old}": f"com.android.systemui/{new}"})
    pkg = d[12 + size:]
    kind, _, length = struct.unpack_from("<HHI", pkg)
    if kind != 0x200 or length != len(pkg):
        die("DevicesAndroidOverlay có nhiều hơn một gói")
    at = struct.unpack_from("<I", pkg, 276)[0]
    keys, size = rename_strings(pkg, at, {"config_dozeAlwaysOnDisplayAvailable":
                                          "config_dozeSupportsAodWallpaper"})
    pkg = bytearray(pkg[:at] + keys + pkg[at + size:])
    struct.pack_into("<I", pkg, 4, len(pkg))
    d = d[:4] + struct.pack("<I", 12 + len(pool) + len(pkg)) + d[8:12] + pool + pkg

    name, extra = struct.unpack_from("<HH", a, info.header_offset + 26)
    start = info.header_offset + 30 + name + extra
    eocd = a.rfind(b"PK\5\6")
    directory = struct.unpack_from("<I", a, eocd + 16)[0]
    grow = len(d) - info.file_size
    out = bytearray(a[:start] + d + a[start + info.file_size:])
    struct.pack_into("<I", out, eocd + grow + 16, directory + grow)
    fields = struct.pack("<III", zlib.crc32(d), len(d), len(d))
    out[info.header_offset + 14:info.header_offset + 26] = fields
    p = directory + grow
    while out[p:p + 4] == b"PK\1\2":     # các file nằm sau bị đẩy lùi đúng phần tăng thêm
        offset = struct.unpack_from("<I", out, p + 42)[0]
        if offset == info.header_offset:
            out[p + 16:p + 28] = fields
        elif offset > info.header_offset:
            struct.pack_into("<I", out, p + 42, offset + grow)
        p += 46 + sum(struct.unpack_from("<HHH", out, p + 28))
    if start % 4 or grow % 4 or p != eocd + grow:
        die("DevicesAndroidOverlay không đúng dạng đã kiểm tra")
    with open(apk + ".tmp", "wb") as f:
        f.write(out)
    shutil.copymode(apk, apk + ".tmp")
    os.replace(apk + ".tmp", apk)
    with zipfile.ZipFile(apk) as z:
        if z.testzip() or z.read("resources.arsc") != d:
            die("DevicesAndroidOverlay sau khi vá không đọc lại được")
    log("vân tay khi màn hình tắt: dùng MiuiDozeService của HyperOS 4")


def camera():
    """Thư viện hệ thống mà app camera của ROM gốc cần nhưng HyperOS 4 đã bỏ."""
    for name in ("libmialgo_ai_vision.so", "libMNN.so"):
        rel = f"system_ext/lib64/{name}"
        if os.path.isfile(f"{B}/{rel}") and not os.path.exists(f"{T}/{rel}"):
            copy_new(f"{B}/{rel}", T, rel, "system_file")
            log(f"camera: thêm {name} từ ROM gốc")
    apk = f"{T}/product/priv-app/MiuiCamera/MiuiCamera.apk"
    patch_camera.main(apk, apk + ".tmp")
    shutil.copymode(apk, apk + ".tmp")
    os.replace(apk + ".tmp", apk)
    log("camera: vá hàm dựng StreamConfigurationMap cho Android 17")
    # Độ sâu và da của ảnh chụp: thư viện mới đứng trước bộ xoá phông gốc, bản gốc vẫn còn
    # nguyên bên dưới để dự phòng. Nhãn và quyền lấy theo thư viện cùng chỗ.
    src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "devices/cas/camera")
    lib = "vendor/lib64/libmiphone_bokeh_xi15.so"
    subprocess.run([sys.executable, "-B", f"{src}/make_depth.py", f"{AI}/depth.dlc",
                    f"{src}/prebuilt/{os.path.basename(lib)}", f"{AI}/{os.path.basename(lib)}"], check=True)
    copy_new(f"{AI}/{os.path.basename(lib)}", B, lib, "same_process_hal_file")
    copy_new(f"{src}/skin_touch.mnn", B, "vendor/lib64/cas_skin_touch.mnn", "same_process_hal_file")
    # bộ xoá phông của Xiaomi 15 (devices/cas/camera/xi15); nó tìm các tệp thông số cạnh nhau
    names = sorted(os.listdir(BLUR))
    if "libcas_dsp.so" not in names or "libmiphone_capture_bokeh.so" not in names:
        die(f"thiếu bộ xoá phông Xiaomi 15 trong {BLUR}")
    for name in names:
        if os.path.exists(f"{V}/lib64/{name}"):
            die(f"vendor của cas đã có {name}")
        copy_new(f"{BLUR}/{name}", B, f"vendor/lib64/{name}", "same_process_hal_file")
    engine = f"{V}/lib64/libmialgoengine.so"
    subprocess.run([sys.executable, "-B", f"{src}/patch_engine.py", engine, engine + ".new"], check=True)
    shutil.copymode(engine, engine + ".new")
    os.replace(engine + ".new", engine)
    log("camera: độ sâu chân dung dùng mạng Xiaomi 15 trên GPU, da xử lý theo mạng tách da, xoá phông Xiaomi 15")
    tune_video.main(f"{V}/lib64/camera")
    # ống 2x và 5x giữ màu trắng nhận từ ống trước đó (devices/cas/camera/white.c)
    awb = f"{V}/lib64/camera/components/com.qti.stats.awb.so"
    subprocess.run([sys.executable, "-B", f"{src}/patch_white.py", awb, awb + ".new"], check=True)
    os.chmod(awb + ".new", os.stat(awb).st_mode & 0o777)
    os.replace(awb + ".new", awb)


def vibrator():
    """Phần Java của Android 17 chỉ tìm motor rung ở IVibrator/default, còn dịch vụ của
    Xiaomi đăng ký IVibrator/vibratorfeature (thư viện native vẫn tìm tên này). Thêm một
    đoạn nhỏ vào cuối vùng mã để dịch vụ đăng ký cùng một đối tượng dưới cả hai tên."""
    name = "vendor.xiaomi.hardware.vibratorfeature.service"
    path = f"{V}/bin/hw/{name}"
    with open(path, "rb") as f:
        d = bytearray(f.read())
    phoff, = struct.unpack_from("<Q", d, 32)
    phnum, = struct.unpack_from("<H", d, 56)
    text = [phoff + 56 * i for i in range(phnum)
            if struct.unpack_from("<II", d, phoff + 56 * i) == (1, 5)]
    if len(text) != 1:
        die(f"{name}: cần đúng 1 vùng mã, thấy {len(text)}")
    ph = text[0]
    off, va, _, size, mem, align = struct.unpack_from("<6Q", d, ph + 8)
    cave, room = off + size, -(off + size) % align
    if off != va or size != mem or cave % 4 or any(d[cave:cave + room]):
        die(f"{name}: không có chỗ trống sau vùng mã")

    # ldrb w8; ldr x9; ldur x0; tst w8; csel x1: nạp tham số ngay trước bl addService
    pat = bytes.fromhex("e8034139e92b40f9a0035ef81f0100726102899a")
    site = d.find(pat, off, cave)
    if site < 0 or d.find(pat, site + 4, cave) >= 0:
        die(f"{name}: không thấy chỗ gọi AServiceManager_addService")
    call = site + len(pat)
    insn, = struct.unpack_from("<I", d, call)
    if insn >> 26 != 0x25:
        die(f"{name}: lệnh gọi addService không như dự kiến")
    rel = insn & 0x3FFFFFF
    target = call + 4 * (rel - (1 << 26) if rel >> 25 else rel)

    def bl(at, to):
        return 0x94000000 | ((to - at) >> 2 & 0x3FFFFFF)

    code = [0xA9BE7BFD,                 # stp x29, x30, [sp, #-32]!
            0x910003FD,                 # mov x29, sp
            0xF9000BE0,                 # str x0, [sp, #16]
            bl(cave + 12, target),      # addService(binder, ".../vibratorfeature")
            0xB9001BE0,                 # str w0, [sp, #24]
            0xF9400BE0,                 # ldr x0, [sp, #16]
            0x10000001 | (5 << 5),      # adr x1, chuỗi ở cave + 44
            bl(cave + 28, target),      # addService(binder, ".../default")
            0xB9401BE0,                 # ldr w0, [sp, #24]
            0xA8C27BFD,                 # ldp x29, x30, [sp], #32
            0xD65F03C0]                 # ret
    blob = struct.pack("<11I", *code) + b"android.hardware.vibrator.IVibrator/default\0"
    if len(blob) > room:
        die(f"{name}: chỗ trống không đủ")
    d[cave:cave + len(blob)] = blob
    struct.pack_into("<I", d, call, bl(call, cave))
    struct.pack_into("<QQ", d, ph + 32, size + len(blob), mem + len(blob))
    with open(path + ".tmp", "wb") as f:
        f.write(d)
    shutil.copymode(path, path + ".tmp")
    os.replace(path + ".tmp", path)
    sub(f"{V}/etc/vintf/manifest/{name}.xml",
        r"^(\s*)<fqname>IVibrator/vibratorfeature</fqname>",
        r"\g<0>\n\1<fqname>IVibrator/default</fqname>")
    log("motor rung có thêm tên IVibrator/default")


def vulkan():
    """Driver Vulkan 10/2021 của cas: framebuffer giữ con trỏ tới render pass lúc nó
    được tạo. Vulkan cho phép huỷ render pass đó rồi dùng một cái tương thích;
    launcher HyperOS 4 làm vậy, driver đọc vùng nhớ đã giải phóng và sập trong
    vkEndCommandBuffer. Cập nhật con trỏ mỗi lần bắt đầu một render pass.

    Không chuyển launcher sang OpenGL ES để né lỗi: hiệu ứng kính chỉ có trên Vulkan."""
    lib = f"{V}/lib64/hw/vulkan.adreno.so"
    with open(lib, "rb") as f:
        d = bytearray(f.read())
    # ldr w9, [x23, #0x20c]; str w9, [x19, #0x2d4]; cbnz w9, +12
    # ldr x10, [x23, #0x210]; str x10, [x19, #0x2c0]; ldr x12, [x19, #0x70]
    pat = struct.pack("<6I", 0xB9420EE9, 0xB902D669, 0x35000069,
                      0xF9410AEA, 0xF901626A, 0xF9403A6C)
    if d.count(pat) != 1:
        die(f"vulkan.adreno.so: thấy {d.count(pat)} chỗ cần vá, phải là 1")
    at = d.index(pat) + 16
    # Đặt đoạn thêm vào phần đệm sau đoạn mã (cùng trang nhớ, file cũng còn trống),
    # rồi nới đoạn mã ra để nó được nạp.
    load = [x for x in range(64, 64 + 56 * struct.unpack_from("<H", d, 56)[0], 56)
            if struct.unpack_from("<I", d, x)[0] == 1]
    ph = next(x for x in load if d[x + 4] & 1)
    off, va, _, fsz, msz = struct.unpack_from("<5Q", d, ph + 8)
    cave = off + fsz + 15 & ~15
    nxt = min(struct.unpack_from("<Q", d, x + 8)[0] for x in load
              if struct.unpack_from("<Q", d, x + 8)[0] > off)
    if off != va or fsz != msz or cave + 20 > min(nxt, (off + fsz + 4095) & ~4095) \
            or any(d[off + fsz:cave + 20]):
        die("vulkan.adreno.so: không còn chỗ trống cho bản vá")
    struct.pack_into("<2Q", d, ph + 32, cave + 20 - off, cave + 20 - off)

    def branch(src, dst):
        return 0x14000000 | ((dst - src) >> 2 & 0x3FFFFFF)

    d[cave:cave + 20] = struct.pack(
        "<5I",
        0xF901626A,                     # str  x10, [x19, #0x2c0]   (lệnh gốc)
        0xB400006A,                     # cbz  x10, +12
        0xB4000041,                     # cbz  x1, +8
        0xF9010141,                     # str  x1, [x10, #0x200]    (render pass hiện tại)
        branch(cave + 16, at + 4))
    d[at:at + 4] = struct.pack("<I", branch(at, cave))
    with open(lib + ".tmp", "wb") as f:   # không ghi đè tại chỗ, xem write()
        f.write(d)
    shutil.copymode(lib, lib + ".tmp")
    os.replace(lib + ".tmp", lib)
    log("vá driver Vulkan: framebuffer không còn giữ render pass đã huỷ")


def gpu():
    """Driver OpenGL ES và Vulkan 4/2025 nằm cạnh driver 2021 của cas; cas_gpu.rc chọn bản nào được nạp và tự
    quay về bản cũ khi máy không vẽ được màn hình. OpenCL, C2D, camera và video vẫn dùng bộ cũ."""
    names = sorted(os.path.relpath(os.path.join(d, f), GPU) for d, _, fs in os.walk(GPU) for f in fs)
    if len(names) != 9 or "egl/libEGL_adr819.so" not in names or "hw/vulkan.adr819.so" not in names:
        die(f"driver GPU mới không đủ file: {names}")
    for name in names:
        if os.path.lexists(f"{V}/lib64/{name}"):
            die(f"vendor đã có {name}")
        copy_new(f"{GPU}/{name}", B, f"vendor/lib64/{name}", "same_process_hal_file")
    append(f"{V}/etc/selinux/vendor_file_contexts",
           "\n" + "".join("/vendor/lib64/" + n.replace(".", r"\.") + f" {LABEL % 'same_process_hal_file'}\n"
                          for n in names))
    # init đặt hai giá trị này theo cas_gpu.rc, nên không được có sẵn trong build.prop
    for key in ("egl", "vulkan"):
        if sub(f"{V}/build.prop", rf"^ro\.hardware\.{key}=adreno\n", "") != 1:
            die(f"ro.hardware.{key} khai nhiều lần")
    for tree in (T, B):
        for part in ("system/system", "system/system/etc", "system_ext/etc", "product/etc", "mi_ext/etc", "vendor", "odm/etc"):
            path = f"{tree}/{part}/build.prop"
            if os.path.isfile(path) and re.search(r"^ro\.hardware\.(egl|vulkan)=", read(path), re.M):
                die(f"{path} đặt sẵn driver GPU")
    if "trigger load-bpf-programs" not in read(f"{T}/system/system/etc/init/hw/init.rc"):
        die("init.rc không còn sự kiện load-bpf-programs, driver GPU sẽ không được chọn")
    src = os.path.join(os.path.dirname(POLICY.rstrip("/")), "gpu819", "cas_gpu.rc")
    rc = "system_ext/etc/init/cas_gpu.rc"
    copy_new(src, T, rc, "system_file")
    if sub(f"{T}/{rc}", "@BUILD@", BUILD) != 9:
        die("cas_gpu.rc khác bản đã kiểm tra")
    log("driver GPU 0819.0, giữ driver gốc để tự quay về")


def bit_perfect():
    """Công tắc phát nhạc bit-perfect qua DAC USB-C, xem usb_audio.py và cas_audio.rc. Tắt thì không đổi gì."""
    name, link = "audio_policy_configuration.xml", "/dev/cas_audio_policy.xml"
    base = read(f"{V}/etc/audio/{name}")
    if not os.path.isfile(f"{V}/lib64/hw/audio.usb.default.so"):
        die("vendor không có audio.usb.default 64-bit")
    with open(f"{T}/system/system/lib64/libaudiopolicycomponents.so", "rb") as f:
        if b"AUDIO_OUTPUT_FLAG_BIT_PERFECT\0" not in f.read():
            die("hệ thống không biết cờ bit-perfect")
    if re.search(r"^ro\.boot\.product\.vendor\.sku=", read(f"{V}/build.prop"), re.M):
        die("vendor đặt sku, thứ tự tìm cấu hình âm thanh khác bản đã kiểm tra")
    rel = "odm/etc/cas_usb_audio_policy.xml"
    if os.path.lexists(f"{B}/{rel}") or os.path.lexists(f"{B}/odm/etc/{name}"):
        die("odm đã có cấu hình âm thanh")
    with open(f"{B}/{rel}", "w", encoding="utf-8") as f:
        f.write(usb_audio.bit_perfect(base))
    os.chmod(f"{B}/{rel}", 0o644)
    add_meta(B, rel, "vendor_configs_file")
    os.symlink(link, f"{B}/odm/etc/{name}")
    add_meta(B, f"odm/etc/{name}", "vendor_configs_file")
    src = os.path.join(os.path.dirname(POLICY.rstrip("/")), "audio", "cas_audio.rc")
    if f"symlink /{rel} {link}\n" not in read(src):
        die("cas_audio.rc trỏ sai chỗ")
    copy_new(src, T, "system_ext/etc/init/cas_audio.rc", "system_file")
    log("công tắc bit-perfect cho DAC USB-C (mặc định tắt)")


def speaker():
    """Thêm bản chỉnh loa ngoài của Mi 10S bên cạnh bản gốc; cas_speaker.rc chọn bản nào."""
    folder, name, link = "vendor/lib/rfsa/adsp", "misound_res.bin", "/dev/cas_misound.bin"
    old, new = "misound_res_cas.bin", "misound_res_10s.bin"
    src = os.path.join(os.path.dirname(POLICY.rstrip("/")), "audio", "cas_speaker.rc")
    rc = read(src)
    if any(f"symlink /{folder}/{x} {link}\n" not in rc for x in (old, new)):
        die("cas_speaker.rc trỏ sai chỗ")
    if os.path.islink(f"{B}/{folder}/{name}"):
        die(f"{name} đã là liên kết")
    data = fetch_speaker.merge(fetch_speaker.load(SPEAKER, fetch_speaker.THYME),
                               fetch_speaker.load(f"{B}/{folder}/{name}", fetch_speaker.CAS))
    if hashlib.sha256(data).hexdigest() != fetch_speaker.OUT:
        die("bản chỉnh loa ghép ra khác bản đã kiểm tra")
    os.replace(f"{B}/{folder}/{name}", f"{B}/{folder}/{old}")
    with open(f"{B}/{folder}/{new}", "wb") as f:
        f.write(data)
    for x in (old, new):
        os.chmod(f"{B}/{folder}/{x}", 0o644)
        add_meta(B, f"{folder}/{x}", "same_process_hal_file")
    os.symlink(link, f"{B}/{folder}/{name}")
    copy_new(src, T, "system_ext/etc/init/cas_speaker.rc", "system_file")
    # dịch vụ báo âm lượng cho DSP
    jar = "system_ext/framework/cas-loa.jar"
    if f"CLASSPATH /{jar}\n" not in rc:
        die("cas_speaker.rc trỏ sai jar")
    with zipfile.ZipFile(f"{T}/{jar}", "w", zipfile.ZIP_STORED) as z, \
            open(f"{os.path.dirname(src)}/speakerstep.dex", "rb") as f:
        z.writestr(zipfile.ZipInfo("classes.dex", (2009, 1, 1, 0, 0, 0)), f.read())
    os.chmod(f"{T}/{jar}", 0o644)
    add_meta(T, jar, "system_file")
    append(f"{T}/system_ext/etc/selinux/system_ext_sepolicy.cil",
           "\n" + read(f"{os.path.dirname(src)}/cas_loa.cil"))
    log("loa ngoài theo bộ Harman Kardon của Mi 10S, giữ bản gốc để chuyển lại")


def codecs():
    """Bảng codec của cas chỉ khai bộ giải mã phần cứng bằng tên OMX. Android 17 bỏ OMX
    nên cả bộ c2.qti.* bị ẩn ("not found in xml") và mọi video chạy bằng CPU. Khai
    lại chúng bằng tên Codec2, giữ thông số của Xiaomi; tên OMX cũ còn lại làm bí danh."""
    with open(f"{V}/lib64/libqcodec2_v4l2codec.so", "rb") as f:
        blob = f.read()
    have = {m.decode() for m in re.findall(rb"\0(c2\.qti\.[a-z0-9.]+)(?=\0)", blob)}
    path = f"{V}/etc/media_codecs_c2.xml"
    s = read(path)
    block = re.compile(r' *<MediaCodec name="(OMX\.qcom\.video\.(de|en)coder\.([\w.]+))".*?</MediaCodec>\n', re.S)
    done = set()

    def convert(m):
        omx, kind, fmt = m.groups()
        fmt, _, tail = fmt.partition(".")
        name = f"c2.qti.{fmt}.{kind}coder" + (f".{tail}" if tail else "")
        if name not in have:
            die(f"thư viện Codec2 không có {name}")
        done.add(name)
        head, rest = m.group(0).replace(omx, name, 1).split("\n", 1)
        rest = re.sub(r" *<Quirk [^>]*>\n", "", rest)
        return f'{head}\n            <Alias name="{omx}" />\n{rest}'

    s = block.sub(convert, s)
    # hai bộ mã hoá ảnh HEIC chỉ có trong bảng OMX của kona
    kona = {m.group(1): m for m in block.finditer(read(f"{V}/etc/media_codecs_kona.xml"))}
    extra = "".join(convert(kona[f"OMX.qcom.video.encoder.{n}"]) for n in ("hevc.cq", "heic"))
    s, n = re.subn(r"( *</Encoders>\n)", lambda m: extra + m.group(1), s)
    if n != 1 or done != have:
        die(f"bảng codec chưa đủ: thiếu {sorted(have - done)}")
    write(path, s)
    # dịch vụ Codec2 của vendor là HIDL: không có -1 thì mặt phẳng đầu vào của bộ mã hoá
    # vẫn đi tìm OMX, hỏng quay video và quay màn hình
    append(f"{V}/build.prop", "\ndebug.stagefright.c2inputsurface=-1\n")
    # mức 1 (thời còn OMX) chỉ cho qua avc.decoder/avc.encoder, bỏ HEVC, VP9 và bản secure
    sub(f"{V}/build.prop", r"^debug\.stagefright\.ccodec=1$", "debug.stagefright.ccodec=4")
    log(f"khai {len(done)} bộ mã hoá/giải mã phần cứng cho Codec2")


def wakelock():
    """Android 17 bỏ dịch vụ HIDL giữ máy thức; xem launchers/wakelock.c."""
    copy_new(f"{LAUNCHERS}/libhardware_legacy.so", B, "vendor/lib64/libhardware_legacy.so",
             "vendor_file")
    if not filecmp.cmp(f"{LAUNCHERS}/libhardware_legacy.so",
                       f"{V}/lib64/libhardware_legacy.so", shallow=False):
        die("vendor đã có sẵn libhardware_legacy.so khác")
    log("modem, âm thanh, mạng: giữ khoá chống ngủ trực tiếp qua kernel")

    # system_suspend đọc thống kê từng nguồn đánh thức nhưng nhãn của ROM gốc không phủ các
    # nút này, nên thống kê pin thiếu và log bị chặn liên tục. Chỉ đổi nhãn đúng các nút đó.
    cil = f"{V}/etc/selinux/vendor_sepolicy.cil"
    s = read(cil)
    paths = [x for x in read(f"{POLICY}/../wakeup_paths.txt").splitlines()
             if x and not x.startswith("#") and f"(genfscon sysfs {x} " not in s
             and f'(genfscon sysfs "{x}" ' not in s]
    append(cil, "\n" + "".join(
        f'(genfscon sysfs "{x}" (u object_r sysfs_wakeup ((s0) (s0))))\n' for x in paths))
    log(f"nhãn cho {len(paths)} nguồn đánh thức")


def atfwd():
    # thư viện của Android 17 gọi gettid khi ghi log; thiếu dòng này dịch vụ chết mỗi 5 giây
    p = f"{V}/etc/seccomp_policy/atfwd@2.0.policy"
    if not re.search(r"^gettid:", read(p), re.M):
        append(p, "\ngettid: 1\n")
    log("atfwd: cho phép gettid")


def ims():
    """ims.apk của HyperOS 4 chỉ còn AIDL, modem của cas chỉ có HIDL: mất VoLTE."""
    d = "system_ext/priv-app/ims"
    if not dex_has(f"{B}/{d}/ims.apk", b"vendor.qti.hardware.radio.ims@1."):
        die("ims.apk của ROM gốc không có HIDL")

    same_key(f"{B}/{d}/ims.apk", f"{T}/{d}/ims.apk")
    shutil.rmtree(f"{T}/{d}")
    for part in ("fs_config", "file_contexts"):  # copy_new khai lại bên dưới
        p = f"{T}/config/system_ext_{part}"
        write(p, "".join(x for x in read(p).splitlines(True)
                         if not re.match(rf"/?{d}/(?:ims\\?\.apk|oat|lib/arm64/)", x)))
    copy_new(f"{B}/{d}/ims.apk", T, f"{d}/ims.apk", "system_file")
    for lib in ("libimscamera_jni.so", "libimsmedia_jni.so"):
        copy_new(f"{B}/system_ext/lib64/{lib}", T, f"{d}/lib/arm64/{lib}", "system_file")
    log("VoLTE: dùng ims.apk của ROM gốc")


def nfc():
    """App NFC của Xiaomi 15 chỉ nhận chip ST (/dev/st21nfc); cas dùng chip NXP."""
    old, new = "product/pangu/system/app/Nfc_st", "product/pangu/system/app/NQNfcNci"
    if not dex_has(NFC_APK, b"/dev/nq-nci") or not os.path.isfile(
            f"{V}/bin/hw/vendor.nxp.hardware.nfc@2.0-service"):
        die("app NFC và chip NFC của vendor không khớp")
    same_key(NFC_APK, f"{T}/{old}/Nfc_st.apk")
    shutil.rmtree(f"{T}/{old}")
    for part in ("fs_config", "file_contexts"):
        p = f"{T}/config/product_{part}"
        write(p, "".join(x for x in read(p).splitlines(True) if not re.match(rf"/?{old}[/ ]", x)))
    add_meta(T, new, "system_file", "0755")
    copy_new(NFC_APK, T, f"{new}/NQNfcNci.apk", "system_file")
    log("NFC: dùng app cho chip NXP")


def face():
    """Xiaomi 15 mở khoá khuôn mặt bằng cách khác nên ROM nguồn không kèm app này."""
    d = "product/app/Biometric"
    if os.path.exists(f"{T}/{d}"):
        die("ROM nguồn đã có app khuôn mặt, xem lại face()")
    same_key(f"{B}/{d}/Biometric.apk", f"{T}/system_ext/priv-app/Settings/Settings.apk")
    if "miui_face_service" not in read(f"{T}/system_ext/etc/selinux/system_ext_sepolicy.cil"):
        die("ROM nguồn không còn luật SELinux cho dịch vụ khuôn mặt")
    add_meta(T, d, "system_file", "0755")
    copy_new(f"{B}/{d}/Biometric.apk", T, f"{d}/Biometric.apk", "system_file")
    log("mở khoá khuôn mặt: dùng app của ROM gốc")


def photo():
    """Chỉnh sửa ảnh: đổi nét và độ mờ của ảnh chân dung sau khi chụp, tăng cường HDR."""
    # App của HyperOS 4 không còn nhận ra cas; bản của ROM gốc có đủ ba bộ xoá phông mà
    # camera của cas ghi vào ảnh. Cùng tên gói và cùng cách gọi từ Thư viện.
    old, new = "product/priv-app/MiuiExtraPhoto", "product/priv-app/ExtraPhotoGlobal"
    apk = f"{new}/ExtraPhotoGlobal.apk"
    same_key(f"{B}/{apk}", f"{T}/{old}/MiuiExtraPhoto.apk")
    if not dex_has(f"{B}/{apk}", b"refocus_support"):
        die("app xoá phông của ROM gốc không còn cách gọi mà Thư viện dùng")
    drop(T, old)
    add_meta(T, new, "system_file", "0755")
    copy_new(f"{B}/{apk}", T, apk, "system_file")
    log("xoá phông ảnh chân dung: dùng app của ROM gốc")

    # Thư viện của HyperOS 4 chỉ bật các mục này khi máy khai có. Bảng dựng sẵn của nó đã có
    # máy SM8250 khác (pipa) cho HDR.
    names = ("support_hdr_enhance", "gallery_support_print", "gallery_support_time_burst_video")
    p = f"{T}/product/etc/device_features/cas.xml"
    if any(f'"{n}"' in read(p) for n in names):
        die("cas.xml đã khai tính năng Thư viện, xem lại photo()")
    sub(p, r"^</features>", "".join(f'    <bool name="{n}">true</bool>\n' for n in names) + "</features>")
    log("Thư viện: bật tăng cường HDR, in ảnh, video hẹn giờ")


def props():
    """Bỏ thông số riêng của Xiaomi 15, xem devices/cas/props.txt."""
    n = 0
    for line in read(f"{POLICY}/../props.txt").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        part, item = line.split(": ", 1)
        key, eq, _ = item.lstrip("-").partition("=")
        if bool(eq) == item.startswith("-"):
            die(f"props.txt sai dòng: {line}")
        sub(f"{T}/{part}/etc/build.prop", rf"^{re.escape(key)}=.*\n", f"{item}\n" if eq else "")
        n += 1
    log(f"chỉnh {n} thuộc tính riêng của máy nguồn")

    # Tấm nền của cas chỉ có hai chế độ 60 và 120 Hz (dsi-panel-j1s), nhưng ROM gốc khai năm mức,
    # nên Cài đặt hiện cả những mức chọn vào không có tác dụng.
    sub(f"{T}/product/etc/device_features/cas.xml",
        r'(<integer-array name="fpsList">\n)(?:\s*<item>\d+</item>\n)+',
        r"\g<1>        <item>120</item>\n        <item>60</item>\n")
    log("tần số quét: chỉ khai 120 và 60 Hz")

    # Vendor của cas tắt cách đổi tần số quét mới. Khi đó gạt 120 -> 60 -> 120 trong Cài đặt chỉ ép
    # SurfaceFlinger lên 120 một lần, còn miui_refresh_rate (mức trần được lưu lại) kẹt ở 60, nên cứ
    # khởi động lại là về 60 Hz. switch.thermal đi kèm để việc giảm tần số khi máy nóng vẫn chạy.
    if sub(f"{V}/build.prop", r"^#?ro\.vendor\.fps\.switch\.default=.*\n",
           "ro.vendor.fps.switch.default=true\nro.vendor.fps.switch.thermal=true\n") != 1:
        die("vendor/build.prop: ro.vendor.fps.switch.default không còn đúng một dòng")
    log("tần số quét: lưu đúng mức đã chọn, không về 60 Hz sau khi khởi động")


def boot():
    """Bỏ các bước khởi động chắc chắn hỏng trên cas."""
    # phân vùng opconfig chỉ có ở máy nguồn: init đứng chờ đủ 5 giây mỗi lần mở máy
    sub(f"{T}/product/etc/init/init.miui.opconfig.rc", r"^\s+(wait|mount ext4) .*/opconfig\b.*\n", "")
    # công cụ gỡ lỗi của Qualcomm, nhãn SELinux không có trong bản user: init con abort
    sub(f"{V}/etc/init/hw/init.qti.ufs.rc", r"^on init\n\s+exec u:r:vendor-qti-testscripts:s0 .*\n?", "")
    sub(f"{V}/etc/init/minidump.rc", r"^on charger\n\s+start poweroffm64\n", "")
    sub(f"{V}/etc/init/minidump.rc", r"^service poweroffm64 .*\n(?:[ \t]+.*\n?)+", "")
    log("bỏ chờ opconfig 5 giây và 2 công cụ gỡ lỗi hỏng nhãn")


def patch_aiservice(apk):
    """AIService chỉ đọc lại plugin trong ROM khi ro.build.version.incremental đổi, mà hai bản
    port cùng nguồn có giá trị này giống nhau: flash đè thì vẫn dùng plugin cũ. Cho nó đọc
    ro.build.display.id, thuộc tính có mã bản dựng (xem framework()). Dex nằm nguyên không nén
    nên sửa tại chỗ, khối chữ ký và căn lề giữ nguyên."""
    with open(apk, "rb") as f:
        a = bytearray(f.read())
    with zipfile.ZipFile(apk) as z:
        info = z.getinfo("classes.dex")
        d = bytearray(z.read(info))
    if info.compress_type != zipfile.ZIP_STORED or info.flag_bits & 8:
        die("classes.dex của AIService không còn nằm nguyên trong APK")
    count, table = struct.unpack_from("<II", d, 0x38)

    def index(text):
        lo, hi = 0, count
        while lo < hi:
            mid = (lo + hi) // 2
            at = struct.unpack_from("<I", d, table + 4 * mid)[0]
            while d[at] & 0x80:
                at += 1
            found = bytes(d[at + 1:d.index(0, at + 1)])
            if found == text:
                return mid
            lo, hi = (mid + 1, hi) if found < text else (lo, mid)
        die(f"AIService không có chuỗi {text.decode()}")

    old, new = (struct.pack("<H", index(x)) for x in
                (b"ro.build.version.incremental", b"ro.build.display.id"))
    hits = [m.start() for m in re.finditer(rb"\x1a[\x00-\xff]" + re.escape(old), d) if m.start() % 2 == 0]
    if len(hits) != 1:   # const-string vN
        die(f"AIService đọc phiên bản ROM ở {len(hits)} chỗ, cần đúng 1")
    d[hits[0] + 2:hits[0] + 4] = new
    d[12:32] = hashlib.sha1(d[32:]).digest()
    d[8:12] = zlib.adler32(d[12:]).to_bytes(4, "little")
    name, extra = struct.unpack_from("<HH", a, info.header_offset + 26)
    at = info.header_offset + 30 + name + extra
    a[at:at + len(d)] = d
    crc = struct.pack("<I", zlib.crc32(d))
    a[info.header_offset + 14:info.header_offset + 18] = crc
    entry = a.index(b"classes.dex", struct.unpack_from("<I", a, a.rfind(b"PK\5\6") + 16)[0]) - 46
    if a[entry:entry + 4] != b"PK\1\2":
        die("không thấy classes.dex trong mục lục APK của AIService")
    a[entry + 16:entry + 20] = crc
    with open(apk + ".tmp", "wb") as f:
        f.write(a)
    shutil.copymode(apk, apk + ".tmp")
    os.replace(apk + ".tmp", apk)
    with zipfile.ZipFile(apk) as z:
        if z.read("classes.dex") != d:
            die("AIService sau khi vá không đọc lại được")


def drop(tree, rel):
    """Xoá file hoặc thư mục cùng dòng khai quyền và nhãn."""
    p = f"{tree}/{rel}"
    if os.path.isdir(p):
        shutil.rmtree(p)
    else:
        os.remove(p)
    part = rel.split("/", 1)[0]
    for kind, text in (("fs_config", rel), ("file_contexts", "/" + rel.replace(".", "\\."))):
        p = f"{tree}/config/{part}_{kind}"
        write(p, "".join(x for x in read(p).splitlines(True)
                         if not x.startswith((text + " ", text + "/"))))


def ai():
    """Hiệu ứng chiều sâu và nhận chữ: mô hình của Xiaomi 15 chỉ chạy trên NPU của SM8750."""
    d = "mi_ext/product/ai/taiyi"
    npu = []
    with tempfile.NamedTemporaryFile(delete=False) as f:
        video = f.name   # phần Java và trình phát còn dùng, xem make_video.py
    shutil.copyfile(f"{T}/{d}/plugin/video_segment_qcom/5/"
                    "plugin-video_segment-video_segment_qcom-1.taiyi", video)
    for name in sorted(os.listdir(f"{T}/{d}/config")):
        c = json.loads(read(f"{T}/{d}/config/{name}"))
        if "qnn" in f"{name} {c.get('parent')}":
            npu.append(c["api"])
            drop(T, f"{d}/config/{name}")
            for kind, x in [("plugin", c["plugin"])] + [("model", m) for m in c.get("models", [])]:
                if os.path.isdir(f"{T}/{d}/{kind}/{x['id']}"):
                    drop(T, f"{d}/{kind}/{x['id']}")
    if not {"segment", "ocr", "video_segment"} <= set(npu):
        die(f"ROM nguồn đổi cách khai mô hình AI, xem lại ai(): {npu}")
    plugin = "com.xiaomi.taiyi.plugin"
    for name, cfg in (
        ("segment_gpu", {"parent": "framework_compat", "api": "segment", "version": 9,
                         "models": [{"id": "segment_model_gpu", "version": 1, "required": True}],
                         "plugin": {"id": "segment_v3_gpu", "version": 4,
                                    "entry": f"{plugin}.segment.SegmentPlugin"}}),
        ("video_segment_v66", {"parent": "framework_compat", "api": "video_segment", "version": 8,
                               "models": [{"id": "segment_model_gpu", "version": 1, "required": True}],
                               "plugin": {"id": "video_segment_qcom", "version": 6,
                                          "entry": f"{plugin}.videosegment.VideoSegmentPlugin"}}),
        ("ocr", {"api": "ocr", "version": 5,
                 "plugin": {"id": "ocr", "version": 1, "entry": f"{plugin}.ocr.OcrPlugin"}})):
        cfg = {"name": name, **cfg, "isLLM": False, "disabled": False, "type": 0}
        with open(f"{AI}/{name}.json", "w") as f:
            json.dump(cfg, f, indent=2)
        copy_new(f"{AI}/{name}.json", T, f"{d}/config/{name}.json", "system_file")
    # cùng plugin của Xiaomi, thêm đường chạy trên NPU V66 của SM8250; lỗi thì về GPU
    src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                       "devices/cas/segment")
    subprocess.run([sys.executable, "-B", f"{src}/make_model.py", f"{AI}/plugin-segment-segment_v3_gpu-3.taiyi",
                    f"{AI}/segment_model_gpu-1.taiyi.model",
                    f"{AI}/plugin-segment-segment_v3_gpu-4.taiyi"], check=True)
    subprocess.run([sys.executable, "-B", f"{src}/make_video.py", video,
                    f"{AI}/plugin-segment-segment_v3_gpu-4.taiyi",
                    f"{AI}/plugin-video_segment-video_segment_qcom-6.taiyi"], check=True)
    os.unlink(video)
    for rel in ("plugin/segment_v3_gpu/4/plugin-segment-segment_v3_gpu-4.taiyi",
                "plugin/video_segment_qcom/6/plugin-video_segment-video_segment_qcom-6.taiyi",
                "model/segment_model_gpu/1/segment_model_gpu-1.taiyi.model",
                "plugin/ocr/1/plugin-ocr-ocr-1.taiyi"):
        for up in (2, 1):
            add_meta(T, f"{d}/" + rel.rsplit("/", up)[0], "system_file", "0755")
        copy_new(f"{AI}/{os.path.basename(rel)}", T, f"{d}/{rel}", "system_file")
    app = "product/priv-app/AIService"
    patch_aiservice(f"{T}/{app}/AIService.apk")
    drop(T, f"{app}/oat")   # mã dịch sẵn của dex cũ
    log(f"AI: bỏ mô hình NPU SM8750 ({', '.join(npu)}), tách nền ảnh và video chạy NPU V66 (dự phòng GPU), nhận chữ chạy CPU")


def other_chips():
    """Bỏ thứ chỉ chạy trên phần cứng của máy nguồn. Tìm không thấy thì dừng để xem lại danh sách."""
    # Ảnh máy ảo Gunyah của SM8750: vendor của cas không có dịch vụ nào mở nó, kernel không có trình ảo hoá.
    drop(T, "product/firmware/vm-system")
    # Thư viện QNN cho Hexagon V68 trở lên. NPU của SM8250 là V66: dịch vụ LiteRT thử, báo không hỗ trợ
    # rồi chuyển sang GPU/CPU. Giữ bản cho V66 (libQnnDsp*), GPU và phần chung.
    n = 0
    for d in ("system_ext/lib64/litert", "system_ext/priv-app/MiLiteRTServiceStub/lib/arm64"):
        for f in sorted(os.listdir(f"{T}/{d}")):
            if f.startswith("libQnnHtp"):
                drop(T, f"{d}/{f}")
                n += 1
    if not n:
        die("không thấy thư viện QNN HTP, xem lại other_chips()")
    # Khai với Google Play là máy có NPU của SM8750 (AICore sẽ tìm tải Gemini Nano cho chip đó) và có
    # trình ảo hoá pKVM. cas không có cả hai.
    drop(T, "product/etc/sysconfig/google_aicore.xml")
    drop(T, "product/etc/permissions/features_com.android.virt.xml")
    # VNDK của phiên bản khác với vendor này không ai nạp, chỉ tốn một ổ loop lúc mở máy.
    ver = re.search(r"^ro\.vndk\.version=(\S+)", read(f"{V}/build.prop") + "\n" + read(f"{V}/default.prop"), re.M)[1]
    old = [f for f in sorted(os.listdir(f"{T}/system_ext/apex"))
           if f.startswith("com.android.vndk.v") and not f.startswith(f"com.android.vndk.v{ver}.")]
    for f in old:
        drop(T, f"system_ext/apex/{f}")
    log(f"bỏ thứ của chip khác: ảnh máy ảo SM8750, khai báo AICore và pKVM, {n} tệp QNN cho Hexagon V68+, {', '.join(old) or 'không có VNDK thừa'}")


def compositor():
    """Xiaomi 15 có phần mở rộng HWC (IMiHwcExtension) để che màn hình khi app cấm chụp. Vendor của cas
    không có, nên mỗi khung hình SurfaceFlinger lại thử, không được, ghi hai dòng log (120 dòng mỗi giây)
    và không nhớ kết quả. Cho setPrivacyMode thoát ngay ở chỗ nó vẫn thoát khi không có màn hình."""
    lib = f"{T}/system_ext/lib64/libmisurfaceflinger.so"
    with open(lib, "rb") as f:
        d = bytearray(f.read())
    if b"MiHwcExtension" not in d:
        die("libmisurfaceflinger.so không còn gọi MiHwcExtension, xem lại compositor()")
    if subprocess.run(["grep", "-rqi", "hwcext", f"{V}/etc/vintf"]).returncode != 1:
        die("vendor có MiHwcExtension, không được tắt setPrivacyMode")
    shoff, = struct.unpack_from("<Q", d, 40)
    size, count = struct.unpack_from("<HH", d, 58)
    sections = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * size) for i in range(count)]
    dynsym = next(s for s in sections if s[1] == 11)
    names = sections[dynsym[6]][4]
    want = b"_ZN7android20MiSurfaceFlingerImpl14setPrivacyModeEPKNS_17compositionengine6OutputE\0"
    at = None
    for o in range(dynsym[4], dynsym[4] + dynsym[5], 24):
        name, _, _, shndx, value, length = struct.unpack_from("<IBBHQQ", d, o)
        if shndx and d.startswith(want, names + name):
            text = sections[shndx]
            at, end = value - text[3] + text[4], value - text[3] + text[4] + length
    if at is None:
        die("libmisurfaceflinger.so không còn setPrivacyMode")
    # cbz x1, <đoạn trả thanh ghi> -> b <đoạn trả thanh ghi>
    hits = [o for o in range(at, at + 48, 4) if struct.unpack_from("<I", d, o)[0] & 0xFF80001F == 0xB4000001]
    if len(hits) != 1:
        die(f"setPrivacyMode có {len(hits)} chỗ kiểm tra màn hình, phải là 1")
    step = struct.unpack_from("<I", d, hits[0])[0] >> 5 & 0x3FFFF
    if hits[0] + step * 4 >= end:
        die("setPrivacyMode nhảy ra ngoài hàm")
    struct.pack_into("<I", d, hits[0], 0x14000000 | step)
    with open(lib + ".tmp", "wb") as f:   # không ghi đè tại chỗ, xem write()
        f.write(d)
    shutil.copymode(lib, lib + ".tmp")
    os.replace(lib + ".tmp", lib)
    log("SurfaceFlinger không còn gọi phần mở rộng HWC của Xiaomi 15 ở mỗi khung hình")


def elf_sections(d):
    shoff, = struct.unpack_from("<Q", d, 40)
    size, count, names = struct.unpack_from("<HHH", d, 58)
    s = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * size) for i in range(count)]
    at = s[names][4]
    return s, [bytes(d[at + x[0]:d.index(0, at + x[0])]).decode() for x in s]


def lock_dim():
    """Màn hình khoá bật chế độ siêu sáng cho vân tay rồi phủ lớp đen để bù. Lớp đen lấy độ sáng từ
    /dev/mi_display/disp_feature mà kernel của cas không có, nên đứng yên một mức và thanh kéo độ sáng không
    tác dụng. Thay hai hàm của FodMonitorThread bằng bản đọc sysfs, xem devices/cas/fod/lockdim.c."""
    lib = f"{T}/system_ext/lib64/libmisurfaceflinger.so"
    with open(lib, "rb") as f:
        d = bytearray(f.read())
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(f"{root}/devices/cas/fod/lockdim.o", "rb") as f:
        o = f.read()
    sec, name = elf_sections(d)
    dynsym = next(s for s in sec if s[1] == 11)
    text, plt = sec[name.index(".text")], sec[name.index(".plt")]
    strings = sec[dynsym[6]][4]
    symbols = [struct.unpack_from("<IBBHQQ", d, x) for x in range(dynsym[4], dynsym[4] + dynsym[5], 24)]

    def symname(i):
        x = strings + symbols[i][0]
        return bytes(d[x:d.index(0, x)]).decode()

    where = {symname(i): s for i, s in enumerate(symbols) if s[3]}
    thread, impl = "_ZN7android16FodMonitorThread", "_ZN7android20MiSurfaceFlingerImpl"
    spots = {}
    for section, func in ((".text.ready", "10readyToRunEv"), (".text.loop", "10threadLoopEv")):
        if thread + func not in where:
            die(f"libmisurfaceflinger.so không còn FodMonitorThread {func}")
        spots[section] = where[thread + func][4:6]
    # Vị trí các biến trong đối tượng phải đúng như lockdim.c dùng
    for func, code in ((thread + "20getCurrentBrightnessEv", 0xB940B800),            # ldr w0, [x0, #0xb8]
                       (impl + "20getCurrentBrightnessEv", 0xF942CC08),              # ldr x8, [x0, #0x598]
                       (impl + "27updateHBMOverlayAlphaLockedEi", 0x52824C08)):      # mov w8, #0x1260
        at = where[func][4] - text[3] + text[4] if func in where else 0
        if not at or code not in struct.unpack_from("<32I", d, at):
            die(f"libmisurfaceflinger.so: {func} khác bản đã kiểm tra")
    ready, size = spots[".text.ready"]
    body = bytes(d[ready - text[3] + text[4]:ready - text[3] + text[4] + size])
    call = struct.pack("<2I", 0xF942C116, 0x910482C0)   # ldr x22, [x8, #0x580] ; add x0, x22, #0x120
    if call not in body or struct.pack("<I", 0xF9405268) not in body or struct.pack("<I", 0xB9008E60) not in body:
        die("libmisurfaceflinger.so: readyToRun khác bản đã kiểm tra")

    # hàm thư viện: ô GOT của từng mục PLT -> tên
    rela = sec[name.index(".rela.plt")]
    got = {}
    for x in range(rela[4], rela[4] + rela[5], 24):
        slot, info, _ = struct.unpack_from("<QQq", d, x)
        got[slot] = symname(info >> 32)
    imports, start = {}, None
    for x in range(plt[4], plt[4] + plt[5], 4):
        insn, = struct.unpack_from("<I", d, x)
        va = x - plt[4] + plt[3]
        if insn & 0x9F00001F == 0x90000010:                      # adrp x16
            start = va
            page = (insn >> 5 & 0x7FFFF) << 2 | insn >> 29 & 3
            page = (va >> 12) + (page - (1 << 21) if page >> 20 else page) << 12
        elif start and insn & 0xFFC003FF == 0xF9400211:          # ldr x17, [x16, #n]
            slot = page + (insn >> 10 & 0xFFF) * 8
            if slot in got:
                prev, = struct.unpack_from("<I", d, x - 8)
                imports[got[slot]] = start - 4 if prev == 0xD503245F else start   # bti c
            start = None

    # xếp các phần của lockdim.o vào đúng chỗ hai hàm cũ
    osec, oname = elf_sections(o)
    place, room = {}, {k: [va, va + n] for k, (va, n) in spots.items()}
    for section, home in ((".text.ready", ".text.ready"), (".text.loop", ".text.loop"), (".text", ".text.ready"),
                          (".rodata", ".text.ready"), (".rodata.str1.1", ".text.ready")):
        i = oname.index(section)
        va = room[home][0] + 3 & ~3
        place[i], room[home][0] = va, va + osec[i][5]
        if room[home][0] > room[home][1]:
            die("lockdim.o to hơn hàm nó thay")
    if any(s[2] & 2 and s[5] and i not in place and oname[i] != ".note.gnu.property" for i, s in enumerate(osec)):
        die("lockdim.o có phần chưa được xếp chỗ")
    for va, n in spots.values():        # phần mã cũ không dùng nữa: brk #1
        at = va - text[3] + text[4]
        d[at:at + n] = struct.pack("<I", 0xD4200020) * (n // 4)
    for i, va in place.items():
        at = va - text[3] + text[4]
        d[at:at + osec[i][5]] = o[osec[i][4]:osec[i][4] + osec[i][5]]
    symtab = next(s for s in osec if s[1] == 2)
    names = osec[symtab[6]][4]
    for s in osec:
        if s[1] != 4:
            continue
        for x in range(s[4], s[4] + s[5], 24):
            off, info, add = struct.unpack_from("<QQq", o, x)
            n, _, _, shndx, value, _ = struct.unpack_from("<IBBHQQ", o, symtab[4] + 24 * (info >> 32))
            if shndx:
                to = place[shndx] + value + add
            else:
                want = o[names + n:o.index(0, names + n)].decode()
                if want not in imports:
                    die(f"libmisurfaceflinger.so không gọi {want}")
                to = imports[want] + add
            va = place[s[7]] + off
            at, kind, step = va - text[3] + text[4], info & 0xFFFFFFFF, to - va
            insn, = struct.unpack_from("<I", d, at)
            if kind in (282, 283) and not step & 3 and abs(step) < 1 << 27:      # JUMP26, CALL26
                insn |= step >> 2 & 0x3FFFFFF
            elif kind == 274 and abs(step) < 1 << 20:                             # ADR_PREL_LO21
                insn |= (step & 3) << 29 | (step >> 2 & 0x7FFFF) << 5
            else:
                die(f"lockdim.o có kiểu nối {kind} chưa hỗ trợ")
            struct.pack_into("<I", d, at, insn)
    with open(lib + ".tmp", "wb") as f:
        f.write(d)
    shutil.copymode(lib, lib + ".tmp")
    os.replace(lib + ".tmp", lib)
    log("màn hình khoá: độ sáng theo đúng thanh kéo")


def brightness_scale():
    """HyperOS 4 chia thanh độ sáng thành 16383 nấc, overlay của HyperOS 3 còn ghi 4095. Thanh trong Cài đặt
    vì thế chỉ chạy được một phần tư đầu và đứng ở mức tối đa khi trung tâm điều khiển mới ở giữa."""
    apk = f"{T}/product/overlay/CasAndroidHardware.apk"
    with open(apk, "rb") as f:
        a = bytearray(f.read())
    with zipfile.ZipFile(apk) as z:
        info = z.getinfo("resources.arsc")
        d = bytearray(z.read(info))
    if info.compress_type != zipfile.ZIP_STORED or info.flag_bits & 8:
        die("resources.arsc của CasAndroidHardware không còn nằm nguyên trong APK")
    name = "config_screenBrightnessSetting{}_hyper"
    want = {name.format("Maximum"): (4095, 16383), name.format("Default"): (615, 2460),
            name.format("Minimum"): (8, 32), "config_screenBrightnessDim_hyper": (8, 32)}
    at = 12 + struct.unpack_from("<I", d, 16)[0]
    if struct.unpack_from("<H", d, at)[0] != 0x200:
        die("CasAndroidHardware không đúng dạng đã kiểm tra")
    keys = at + struct.unpack_from("<I", d, at + 276)[0]
    head, _, count = struct.unpack_from("<HII", d, keys + 2)
    flags, start = struct.unpack_from("<II", d, keys + 16)
    if not flags & 0x100:
        die("CasAndroidHardware: bảng tên không phải UTF-8")
    index = {}
    for i in range(count):
        p = keys + start + struct.unpack_from("<I", d, keys + head + 4 * i)[0]
        index[bytes(d[p + 2:p + 2 + d[p + 1]]).decode()] = i     # tên nào cũng ngắn hơn 128 ký tự
    for key, (old, new) in want.items():
        # mục số nguyên: cỡ 8, cờ, tên, cỡ 8, 0, kiểu 0x10 (hệ mười), giá trị
        hits = [m.start() for flag in range(8) for m in re.finditer(
            re.escape(struct.pack("<HHIHBBI", 8, flag, index.get(key, 1 << 31), 8, 0, 0x10, old)), d)]
        if len(hits) != 1:
            die(f"CasAndroidHardware: {key} có {len(hits)} chỗ bằng {old}, phải là 1")
        struct.pack_into("<I", d, hits[0] + 12, new)
    extra = sum(struct.unpack_from("<HH", a, info.header_offset + 26))
    begin = info.header_offset + 30 + extra
    a[begin:begin + len(d)] = d
    crc = struct.pack("<I", zlib.crc32(d))
    a[info.header_offset + 14:info.header_offset + 18] = crc
    p = struct.unpack_from("<I", a, a.rfind(b"PK\5\6") + 16)[0]
    while a[p:p + 4] == b"PK\1\2":
        if struct.unpack_from("<I", a, p + 42)[0] == info.header_offset:
            a[p + 16:p + 20] = crc
        p += 46 + sum(struct.unpack_from("<HHH", a, p + 28))
    with open(apk + ".tmp", "wb") as f:
        f.write(a)
    shutil.copymode(apk, apk + ".tmp")
    os.replace(apk + ".tmp", apk)
    # Driver đèn nền của cas chỉ giữ 13 bit cuối nên quá nửa thanh là quay về tối. Đổi về thang 4095 cũ tại đó.
    lib = f"{V}/lib64/hw/lights.kona.so"
    with open(lib, "rb") as f:
        d = bytearray(f.read())
    for mask in (0x12003114, 0x12002D14):               # and w20, w8, #0x1fff ; and w20, w8, #0xfff
        code = struct.pack("<I", mask)
        if d.count(code) != 1:
            die("lights.kona.so khác bản đã kiểm tra")
        at = d.index(code)
        d[at:at + 4] = struct.pack("<I", 0x53023514)    # ubfx w20, w8, #2, #12
    with open(lib + ".tmp", "wb") as f:
        f.write(d)
    shutil.copymode(lib, lib + ".tmp")
    os.replace(lib + ".tmp", lib)
    log("thanh độ sáng trong Cài đặt dùng cùng thang với trung tâm điều khiển")


def framework():
    # Vendor đặt biến thể codec trong init.qcom.early_boot.sh, lúc zygote đã chạy.
    # Đặt sẵn đúng giá trị đó để không phụ thuộc thứ tự: zygote dừng nếu
    # media_profiles<biến thể>.xml không tồn tại.
    prop = f"{T}/system/system/build.prop"
    m = re.search(r'"kona"\)(?:(?!;;\s*\n\s*"\w+"\)).)*?vendor\.media\.target_variant "(\w+)"',
                  read(f"{V}/bin/init.qcom.early_boot.sh"), re.S)
    variant = m.group(1) if m else die("không thấy biến thể codec của kona trong vendor")
    for name in ("media_profiles", "media_codecs", "media_codecs_performance"):
        if not os.path.isfile(f"{V}/etc/{name}{variant}.xml"):
            die(f"vendor thiếu {name}{variant}.xml")
    append(prop, f"\nro.media.xml_variant.codecs={variant}\n"
                 f"ro.media.xml_variant.codecs_performance={variant}\n")
    log(f"biến thể codec: {variant}")

    # HyperOS 4 đòi độ sáng thấp nhất của panel <= 0.000854597, nếu không
    # system_server dừng ở DisplayDeviceConfig (đã gặp trên Mi 10S).
    d = f"{T}/product/etc/displayconfig"
    n = 0
    for f in sorted(os.listdir(d)):
        if f.startswith("display_id_"):
            n += sub(f"{d}/{f}", r"<value>0\.001709819</value>", "<value>0.000854597</value>",
                     required=False)
    log(f"hạ mức sáng tối thiểu trong {n} cấu hình màn hình")

    # loc_sys_service chỉ nói chuyện với GPS kiểu AIDL; trên cas nó chờ mãi, mỗi giây một lần
    if "ro.gps.loc_sys_service.skip=" not in read(f"{T}/system_ext/etc/init/loc_sys_service.rc"):
        die("loc_sys_service.rc đã đổi cách tắt")
    append(prop, "ro.gps.loc_sys_service.skip=true\n")

    # Nhật ký thường lệ ghi theo từng lần chạm, từng khung cuộn và mỗi lần mở tiếng (đo trong log của máy).
    # Cảnh báo và lỗi vẫn ghi; muốn xem lại thì setprop log.tag.<tên> V.
    append(prop, "".join(f"log.tag.{t}=W\n" for t in (
        "SchedBoost", "SchedBoostThread", "SchedBoostAffinity", "QcomSchedBoost", "ProcessManager",
        "MIUIInput", "MiInputBoostRt", "EffectMiSound", "audio_hw_hfp", "audio_hw_primary",
        "audio_hw_extn", "audio_hw_cspl_cal", "msm8974_platform", "hyper_launcher_app", "SkJpegCodec",
        "MiuiSplitInputMethodImpl", "sensors-hal", "flutter", "android_os_HwBinder",
        "vendor.xiaomi.hardware.micharge@1.0-service", "vendor.hardware.vibratorfeature",
        "vendor.qti.bluetooth@1.0-ibs_handler", "vendor.qti.bluetooth@1.0-wake_lock",
        "DisplayPolicyStubImpl", "UsageStatsService")))
    # hyos_spawner ghi ở từng khung hình của màn hình chính; giữ mức thông tin để còn tra lỗi
    append(prop, "".join(f"log.tag.{t}=I\n" for t in (
        "hyos_spawner", "EventBus", "MI-SF", "VibratorManagerService", "MiuiRefreshRatePolicy",
        "DisplayContentStubImpl", "MulWinSwitchEventController", "MulWinSwitchEventHandler",
        "MulWinSwitchDecorViewModel", "MiuiDecorationDot", "MiuiDecorationController",
        "MiuiFreeformModeGestureHandler", "ActionExecute", "ScrollScenario", "ViewRootImplStubImpl",
        "UltraFrameworkServiceFactory",
        "WindowManager", "PowerManagerService", "GreezeManager", "AlarmManager",
        "ExternalInterface")))
    # Ba bộ này báo cùng một cảnh báo vô hại vài lần mỗi giây: nút devfreq chỉ kernel Xiaomi 15 cho
    # system_server đọc (dùng để gửi thống kê), chính sách AI không có việc gì để làm, và bộ xếp hạng
    # tiến trình nói nó dùng cách của AOSP (bản Global không có phần riêng của Xiaomi)
    append(prop, "".join(f"log.tag.{t}=E\n" for t in (
        "SceneContextCollector", "AiPolicyService", "OomAdjuster")))
    # Lỗi có sẵn trong app Xiaomi, lặp cả nghìn lần: XmsCore in nguyên vết lỗi mỗi khi đổi màn hình vì
    # mẫu tên tải từ máy chủ viết sai; ba bộ kia ghi thông tin thường bằng mức lỗi
    append(prop, "".join(f"log.tag.{t}=F\n" for t in (
        "captain", "PowerInsight_CpuProcessor", "VibratorManagerServiceImpl", "MiuiBatteryStatsService")))

    # Android nhớ khai báo của app theo fingerprint các phân vùng. Mọi file trong ROM cùng
    # ngày 2009, nên khi flash đè mà mã không đổi, app đã thay vẫn chạy bằng khai báo cũ.
    sub(f"{T}/system_ext/etc/build.prop",
        r"^(ro\.system_ext\.build\.fingerprint=[^:\n]+:[^:\n]+):(user/)", rf"\1.{BUILD}:\2")
    for part in ("system/system/build.prop", "product/etc/build.prop"):   # cho AIService, xem ai()
        sub(f"{T}/{part}", r"^(ro\.build\.display\.id=.+)$", rf"\1.{BUILD}")
    log(f"mã bản dựng: {BUILD}")


sepolicy()
vndk()
vintf()
with tempfile.TemporaryDirectory() as tmp:
    miracast_libs(tmp)
    only64()
    miracast()
ueventd()
storage_key()
bootlog()
fingerprint()
doze()
camera()
vibrator()
vulkan()
gpu()
bit_perfect()
speaker()
codecs()
wakelock()
atfwd()
ims()
nfc()
face()
photo()
props()
boot()
ai()
other_chips()
compositor()
lock_dim()
brightness_scale()
framework()
