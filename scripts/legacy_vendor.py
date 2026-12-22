#!/usr/bin/env python3
"""Ghép system Android 17 (chỉ 64-bit) với vendor gốc Xiaomi đời cũ của cas.

legacy_vendor.py <cây ROM nguồn> <cây ROM gốc> <thư mục launcher đã build> <thư mục policy>
Cây có dạng <cây>/<phân vùng>/... và <cây>/config/<phân vùng>_{fs_config,file_contexts}.
Mỗi bước dừng build nếu không tìm thấy thứ cần sửa, để không ra ROM sửa dở.
"""
import hashlib
import os
import re
import shutil
import struct
import sys
import zipfile
import zlib

import patch_camera

T, B, LAUNCHERS, POLICY = sys.argv[1:5]
V = f"{B}/vendor"
LABEL = "u:object_r:%s:s0"

# Dịch vụ 32-bit không có bản 64-bit. Tắt cả file init lẫn khai báo VINTF: để
# sót khai báo thì system_server sẽ chờ mãi một dịch vụ không bao giờ chạy.
DROP = {
    "phát DRM truyền hình (MediaCas)": ["bin/hw/android.hardware.cas@1.2-service",
                           "etc/init/android.hardware.cas@1.2-service.rc",
                           "etc/vintf/manifest/android.hardware.cas@1.2-service.xml"],
    "OMX (codec đời cũ, đã có Codec2 thay)": ["bin/hw/android.hardware.media.omx@1.0-service",
                           "etc/init/android.hardware.media.omx@1.0-service.rc"],
    "chiếu màn hình Miracast": ["bin/wifidisplayhalservice",
                           "etc/init/com.qualcomm.qti.wifidisplayhal@1.0-service.rc"],
    "SIM ảo Xiaomi": ["bin/vsimd", "etc/init/vendor.xiaomi.hardware.vsimapp@1.0-service.rc",
                      "etc/vintf/manifest/manifest_vendor.xiaomi.hardware.vsimapp.xml"],
    "antdtx": ["bin/antdtx", "etc/init/vendor.xiaomi.hardware.antdtx@1.0-service.rc",
               "etc/vintf/manifest/manifest_vendor.xiaomi.hardware.antdtx.xml"],
    "tự kiểm tra boringssl 32-bit": ["bin/boringssl_self_test32", "bin/mm-vidc-omx-test"],
}
DROP_HALS = ("android.hardware.media.omx", "vendor.qti.hardware.wifidisplaysession")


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


def copy_new(src, tree, rel, label):
    dst = f"{tree}/{rel}"
    if os.path.lexists(dst):
        return
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    add_meta(tree, rel, label)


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
    dex[12:32] = hashlib.sha1(dex[32:]).digest()
    dex[8:12] = zlib.adler32(dex[12:]).to_bytes(4, "little")
    os.makedirs(os.path.dirname(f"{T}/{jar}"), exist_ok=True)
    with zipfile.ZipFile(f"{T}/{jar}", "w", zipfile.ZIP_STORED) as z:
        z.writestr(zipfile.ZipInfo("classes.dex", (2009, 1, 1, 0, 0, 0)), bytes(dex))
    add_meta(T, jar, "system_file")
    copy_new(f"{B}/{rc}", T, rc, "system_file")

    # luật SELinux riêng của dịch vụ này, giữ nguyên như ROM gốc
    cil = read(f"{B}/system_ext/etc/selinux/system_ext_sepolicy.cil")
    lines = [ln.replace("(cas_fod cas_smooth)", "(cas_fod)") for ln in cil.splitlines()
             if re.search(r"\bcas_fod(_data_file)?\b", ln)]
    if len(lines) < 20:
        die("không lấy được luật SELinux của cas-fod")
    append(f"{T}/system_ext/etc/selinux/system_ext_sepolicy.cil", "\n" + "\n".join(lines) + "\n")
    append(f"{T}/system_ext/etc/selinux/system_ext_file_contexts",
           "\n/data/misc/cas/fod(/.*)? u:object_r:cas_fod_data_file:s0\n")
    log(f"dịch vụ vân tay cas-fod chuyển sang SDK {sdk}, {len(lines)} luật SELinux")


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


def launcher():
    """Launcher HyperOS 4 vẽ bằng Vulkan; driver Adreno 10/2021 của cas sập trong
    vkEndCommandBuffer. Dùng nhánh OpenGL ES có sẵn trong libhyper_os_flutter.

    Hiệu ứng kính (bộ lọc loại 10) chỉ vẽ được bằng Vulkan. Trên OpenGL,
    FilterContents trả về con trỏ rỗng cho nó và Canvas::SaveLayer sập ngay sau đó
    (SIGSEGV 0x28). Cho loại này đi vào nhánh làm mờ Gaussian của chính hàm đó."""
    lib = f"{T}/system_ext/lib64/libhyper_os_flutter.so"
    with open(lib, "rb") as f:
        d = bytearray(f.read())
    if b"Force ImpellerOpenGLES (debug.flutter.renderer=" not in d:
        die("libhyper_os_flutter không còn nhánh OpenGL ES")

    def words(*w):
        return struct.pack(f"<{len(w)}I", *w)

    def once(pat, what):
        n = d.count(pat)
        if n != 1:
            die(f"libhyper_os_flutter: {what} xuất hiện {n} lần, cần xem lại bản vá")
        return d.index(pat)

    def branch(src, dst, op=0x14000000):
        return op | ((dst - src) >> 2 & 0x3FFFFFF)

    # Mọi vị trí dưới đây nằm trong cùng đoạn .text nên khoảng cách theo file
    # cũng là khoảng cách trong bộ nhớ.
    # stp xzr, xzr, [x29]; b <hết hàm>; ldr x8, [x26]; mov x0, x26; str w27, [sp, #0xc0]
    null = once(words(0xA9007FBF, 0x1400056A, 0xF9400348, 0xAA1A03E0, 0xB900C3FB),
                "nhánh trả về rỗng")
    end = null + 4 + 0x56A * 4
    # ldp s0, s1, [x0, #0x28]; ldp w2, w7, [x0, #0x30]; ldr w8, [x0, #0x44];
    # movi d2, #0; movi d4, #0
    blur = once(words(0x2D450400, 0x29461C02, 0xB9404408, 0x2F00E402, 0x2F00E404),
                "nhánh làm mờ Gaussian") + 12
    # cmp w0, #0xa; b.eq <nhánh trả về rỗng>
    glass = once(words(0x7100281F, 0x54000000 | ((null - (blur + 0xD0)) >> 2 & 0x7FFFF) << 5),
                 "phép so loại kính")
    if glass + 4 != blur + 0xD0:
        die("libhyper_os_flutter: bố cục hàm tạo bộ lọc đã đổi")

    cave_words = 11
    # Khoảng đệm giữa hai hàm: ret, rồi toàn số 0 tới mốc 64 byte tiếp theo.
    text, size = next((o, n) for t, fl, o, n in
                      (struct.unpack_from("<II", d, x) + (struct.unpack_from("<Q", d, x + 8)[0],
                                                          struct.unpack_from("<Q", d, x + 32)[0])
                       for x in range(64, 64 + 56 * struct.unpack_from("<H", d, 56)[0], 56))
                      if t == 1 and fl & 1)
    cave = d.find(words(0xD65F03C0) + bytes(cave_words * 4), text, text + size) + 4
    if cave < text or cave % 4:
        die("libhyper_os_flutter: không còn chỗ trống cho bản vá")

    code = words(
        0x7100281F,                         # cmp  w0, #10
        0x54000101,                         # b.ne +8 lệnh (trả về rỗng như cũ)
        0x6F00E403,                         # movi v3.2d, #0
        0x1E251000,                         # fmov s0, #12.0  (sigma x)
        0x1E251001,                         # fmov s1, #12.0  (sigma y)
        0x2A1F03E2,                         # mov  w2, wzr    (tile mode: clamp)
        0x2A1F03E7,                         # mov  w7, wzr
        0x2A1F03E8,                         # mov  w8, wzr
        branch(cave + 32, blur),            # b    <nhánh Gaussian>
        0xA9007FBF,                         # stp  xzr, xzr, [x29]
        branch(cave + 40, end))             # b    <hết hàm>
    d[cave:cave + len(code)] = code
    d[null:null + 4] = words(branch(null, cave))
    with open(lib, "r+b") as f:
        f.write(d)
    append(f"{T}/system/system/build.prop", "\ndebug.flutter.renderer=impelleropengl\n")
    log("launcher vẽ bằng OpenGL ES, hiệu ứng kính thay bằng làm mờ")


def vulkan():
    """Driver Vulkan 10/2021 của cas: framebuffer giữ con trỏ tới render pass lúc nó
    được tạo. Vulkan cho phép huỷ render pass đó rồi dùng một cái tương thích;
    launcher HyperOS 4 làm vậy, driver đọc vùng nhớ đã giải phóng và sập trong
    vkEndCommandBuffer. Cập nhật con trỏ mỗi lần bắt đầu một render pass."""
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
    with open(lib, "r+b") as f:
        f.write(d)
    log("vá driver Vulkan: framebuffer không còn giữ render pass đã huỷ")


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


sepolicy()
vndk()
only64()
ueventd()
storage_key()
bootlog()
fingerprint()
camera()
vibrator()
launcher()
vulkan()
framework()
