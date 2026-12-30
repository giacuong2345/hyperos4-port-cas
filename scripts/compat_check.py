#!/usr/bin/env python3
"""Dừng build khi system của máy nguồn chắc chắn không chạy được trên vendor của cas.

compat_check.py <cây system/system_ext/product> <thư mục vendor> <1 nếu kernel giả phiên bản cho netbpfload>
Lỗi (thoát 1): thiếu VNDK, thiếu ánh xạ SELinux, thiếu runtime 32-bit, kernel không qua được
mức phiên bản của netbpfload (mất hết mạng).
Ghép và biên dịch luật SELinux đúng như init làm lúc khởi động (cần secilc).
Cảnh báo: VINTF level cũ.
"""
import glob
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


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


def dex_has(apk, text):
    if not os.path.isfile(apk):
        return False
    with zipfile.ZipFile(apk) as z:
        return any(text in z.read(n) for n in z.namelist() if n.endswith(".dex"))


def bundled_32bit(vendor, path):
    """Dịch vụ 32-bit mang theo bộ nạp riêng trong vendor/lib. Trả về thứ còn thiếu, None nếu không."""
    with open(path, "rb") as f:
        if b"/vendor/lib/linker\0" not in f.read():
            return None
    missing, seen, todo = [], {"ld-android.so"}, [path]
    if not os.path.isfile(f"{vendor}/lib/linker"):
        missing.append("linker")
    while todo:
        out = subprocess.run(["readelf", "-d", todo.pop()], capture_output=True, text=True).stdout
        for lib in re.findall(r"\(NEEDED\).*\[(.+)\]", out):
            if lib in seen:
                continue
            seen.add(lib)
            if os.path.isfile(f"{vendor}/lib/{lib}"):
                todo.append(f"{vendor}/lib/{lib}")
            else:
                missing.append(lib)
    return missing


def services_32bit(vendor):
    out = []
    for sub in ("bin", "bin/hw"):
        d = os.path.join(vendor, sub)
        for name in sorted(os.listdir(d)) if os.path.isdir(d) else []:
            p = os.path.join(d, name)
            if os.path.isfile(p) and not os.path.islink(p):
                with open(p, "rb") as f:
                    if f.read(5) != b"\x7fELF\x01":
                        continue
                missing = bundled_32bit(vendor, p)
                if missing is None:
                    out.append(name)
                elif missing:
                    out.append(f"{name} (thiếu {', '.join(missing)})")
    return out


def compile_policy(tree, vendor, ver):
    """Cùng danh sách file và tham số với init (LoadSplitPolicy)."""
    files = [f"{tree}/system/system/etc/selinux/plat_sepolicy.cil"]
    for part in ("system/system", "system_ext", "product"):
        d = f"{tree}/{part}/etc/selinux"
        files += [f"{d}/mapping/{ver}.cil", f"{d}/mapping/{ver}.compat.cil",
                  f"{d}/{part}_sepolicy.cil"]
    files += [f"{vendor}/etc/selinux/plat_pub_versioned.cil",
              f"{vendor}/etc/selinux/vendor_sepolicy.cil"]
    with tempfile.NamedTemporaryFile() as out:
        r = subprocess.run(["secilc", *[f for f in files if os.path.isfile(f)], "-m", "-M", "true",
                            "-G", "-N", "-c", "30", "-o", out.name, "-f", "/dev/null"],
                           capture_output=True, text=True)
    return "" if r.returncode == 0 else (r.stderr + r.stdout)[-800:]


def missing_framework_hals(tree, vendor):
    """HAL khung mà vendor bắt buộc phải có nhưng system không khai báo."""
    have = ""
    for part in ("system/system", "system_ext", "product"):
        d = f"{tree}/{part}/etc/vintf"
        have += read(f"{d}/manifest.xml")
        for f in os.listdir(f"{d}/manifest") if os.path.isdir(f"{d}/manifest") else []:
            have += read(f"{d}/manifest/{f}")
    need = re.findall(r'<hal[^>]*optional="false"[^>]*>\s*<name>([^<]+)</name>',
                      read(f"{vendor}/etc/vintf/compatibility_matrix.xml"))
    return [n for n in need if f"<name>{n}</name>" not in have]


def main():
    tree, vendor, bpf_ok = sys.argv[1:4]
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

    # Build.isBuildConsistent(): sai thì máy báo "sự cố nội bộ" mỗi lần khởi động
    if ver and f"<sepolicy-version>{ver}</sepolicy-version>" not in \
            read(f"{system}/etc/vintf/compatibility_matrix.device.xml"):
        errors.append(f"VINTF của system không nhận sepolicy {ver}")
    for hal in missing_framework_hals(tree, vendor):
        errors.append(f"vendor bắt buộc có {hal} nhưng system không khai báo")

    # Android 17 bỏ đường dẫn cũ /vendor/ueventd.rc; thiếu quyền /dev là treo ở logo
    for part in (vendor, f"{os.path.dirname(vendor)}/odm"):
        if os.path.isfile(f"{part}/ueventd.rc") and not os.path.isfile(f"{part}/etc/ueventd.rc"):
            errors.append(f"{part}/ueventd.rc nằm ở đường dẫn cũ, ueventd mới sẽ không đọc")

    # libmedia: thiếu file này thì zygote sập ngay khi nạp lớp, máy treo logo
    variant = prop(f"{system}/build.prop", "ro.media.xml_variant.codecs")
    if not variant or not os.path.isfile(f"{vendor}/etc/media_profiles{variant}.xml"):
        errors.append(f"vendor không có media_profiles{variant or ''}.xml cho zygote")

    # không khai c2.qti.* thì Android 17 giấu bộ giải mã phần cứng, video chạy bằng CPU
    xml = f"{vendor}/etc/media_codecs_c2.xml"
    names = set(re.findall(r'<MediaCodec name="([^"]+)"', read(xml))) if os.path.isfile(xml) else set()
    for name in ("c2.qti.avc.decoder", "c2.qti.hevc.decoder", "c2.qti.vp9.decoder",
                 "c2.qti.avc.encoder", "c2.qti.hevc.encoder"):
        if name not in names:
            errors.append(f"media_codecs_c2.xml không khai {name}: video sẽ không có tăng tốc phần cứng")

    if prop(f"{vendor}/build.prop", "debug.stagefright.c2inputsurface") != "-1":
        errors.append("thiếu debug.stagefright.c2inputsurface=-1: quay video sẽ tìm OMX đã bị bỏ")

    level = prop(f"{vendor}/build.prop", "debug.stagefright.ccodec") or "4"
    if level != "4":
        errors.append(f"debug.stagefright.ccodec={level}: HEVC và VP9 phần cứng sẽ bị ẩn")

    # init chọn mediaserver32/64 theo thuộc tính này; trỏ vào file không có thì media.player chết
    use64 = prop(f"{vendor}/build.prop", "ro.mediaserver.64b.enable") or "false"
    rc = f"{system}/etc/init/hw/mediaserver.64bit_{use64}.rc"
    m = re.search(r"^service media /system/(\S+)", read(rc), re.M) if os.path.isfile(rc) else None
    if not m or not os.path.isfile(f"{system}/{m.group(1)}"):
        errors.append(f"dịch vụ media trỏ vào file không tồn tại ({m.group(1) if m else rc}): "
                      "không phát và không quay được video")

    # Android 17 không còn HIDL ISystemSuspend mà bản VNDK 30 của thư viện này cần
    lib = f"{vendor}/lib64/libhardware_legacy.so"
    if not os.path.isfile(lib) or b"/sys/power/wake_lock" not in Path(lib).read_bytes():
        errors.append("vendor không giữ được khoá chống ngủ: modem và âm thanh có thể ngủ giữa chừng")

    # modem của cas chỉ có HIDL; ims.apk chỉ biết AIDL thì không có VoLTE
    apk = f"{tree}/system_ext/priv-app/ims/ims.apk"
    if "vendor.qti.hardware.radio.ims" in read(f"{vendor}/etc/vintf/manifest.xml"):
        if not dex_has(apk, b"vendor.qti.hardware.radio.ims@1."):
            errors.append("ims.apk không nói chuyện được với modem HIDL của vendor: mất VoLTE")

    # mỗi app NFC chỉ nhận chip của đúng một hãng
    if os.path.isfile(f"{vendor}/bin/hw/vendor.nxp.hardware.nfc@2.0-service"):
        apps = f"{tree}/product/pangu/system/app"
        found = [n for n in os.listdir(apps) if dex_has(f"{apps}/{n}/{n}.apk", b"com.android.nfc")]
        if [n for n in found if dex_has(f"{apps}/{n}/{n}.apk", b"/dev/nq-nci")] != found or not found:
            errors.append(f"app NFC không dùng cho chip NXP: {found}")

    if not dex_has(f"{tree}/product/app/Biometric/Biometric.apk", b"miui.face.FaceService"):
        errors.append("thiếu app mở khoá khuôn mặt")

    # thông số ghim theo chip của máy nguồn, xem devices/cas/props.txt
    props = f"{tree}/product/etc/build.prop"
    if prop(props, "ro.millet.netlink") != "29":
        errors.append("ro.millet.netlink khác 29: không đóng băng được app nền")
    if prop(props, "debug.config.media.video.server.support") == "true":
        errors.append("hộp công cụ video chờ dịch vụ vendor không có: nút tăng cường không tác dụng")
    if prop(props, "persist.sys.stability.SmartCacheEnable") == "true":
        errors.append("SmartCache bật: init tắt MGLRU của kernel Streak lúc mở máy")
    for key in ("ro.miui.affinity.sfui", "ro.miui.affinity.sfre", "debug.media.video.chipset",
                "aaudio.mmap_policy", "ro.odm.build.media_performance_class"):
        if prop(props, key):
            errors.append(f"{key} vẫn là giá trị của máy nguồn")

    if re.search(r"^\s+wait .*/opconfig", read(f"{tree}/product/etc/init/init.miui.opconfig.rc"), re.M):
        errors.append("init chờ phân vùng opconfig không có: mở máy chậm thêm 5 giây")

    # mô hình AI phải chạy được trên cas và đủ file, nếu không hiệu ứng chiều sâu sẽ hỏng
    ai, apis = f"{tree}/mi_ext/product/ai/taiyi", {}
    configs = {n: json.loads(read(f"{ai}/config/{n}")) for n in os.listdir(f"{ai}/config")}
    for name, c in configs.items():
        apis.setdefault(c["api"], []).append(name)
        for kind, x in [("plugin", c["plugin"])] + [("model", m) for m in c.get("models", [])]:
            if not glob.glob(f"{ai}/{kind}/{x['id']}/{x['version']}/*.taiyi*"):
                errors.append(f"AI: {name} thiếu {kind} {x['id']}")
        if c.get("parent") and c["parent"] not in {x["name"] for x in configs.values()}:
            errors.append(f"AI: {name} thiếu cấu hình cha {c['parent']}")
        if re.search(r"qnn|mtk|xring|_8\d50", read(f"{ai}/config/{name}")):
            errors.append(f"AI: {name} dành cho NPU của máy khác")
    for api in ("segment", "ocr", "video_segment"):
        if len(apis.get(api, [])) != 1:
            errors.append(f"AI: cần đúng một cấu hình {api}, thấy {apis.get(api)}")
    for path in glob.glob(f"{ai}/plugin/segment_v3_gpu/*/*.taiyi") + \
            glob.glob(f"{ai}/plugin/video_segment_qcom/*/*.taiyi"):
        with zipfile.ZipFile(path) as z:
            lib = "lib/arm64-v8a/libmace_%s.so"
            if lib % "gpu" not in z.namelist() or b"MV66\1\0\0\0" not in z.read(lib % "wrapper"):
                errors.append("AI: plugin tách nền thiếu mô hình NPU hoặc thư viện GPU dự phòng")
            core = "lib/arm64-v8a/libSEGModel.so"
            if core in z.namelist() and b"libmiaimatting_v3_nova.so" not in z.read(core):
                errors.append("AI: tách nền video vẫn dùng lõi của SM8750")
    # bộ camera gọi qua thư viện mới: thiếu một trong hai, hoặc chưa điền mạng, là hỏng camera
    engine, front = f"{vendor}/lib64/libmialgoengine.so", f"{vendor}/lib64/libmiphone_bokeh_xi15.so"
    with open(engine, "rb") as f:
        hooked = b"libmiphone_bokeh_xi15.so\0" in f.read()
    if hooked != os.path.isfile(front):
        errors.append("camera: libmialgoengine.so và libmiphone_bokeh_xi15.so không đi cùng nhau")
    elif hooked:
        with open(front, "rb") as f:
            if b"MNNDEPTHSLOT0001" in f.read():
                errors.append("camera: mạng độ sâu chưa có trọng số")
        need = ["libmiphone_capture_bokeh.so", "libcas_dsp.so", "dualcam_prebokeh_params_pro.json", "norm_circle.bin", "mdbokeh_ngt.bin",
                "NGT_compressed.bin", *(f"cas_bokeh_{n}.json" for n in range(24, 81, 8))]
        lost = [n for n in need if not os.path.isfile(f"{vendor}/lib64/{n}")]
        if lost:
            errors.append(f"camera: bộ xoá phông Xiaomi 15 thiếu {', '.join(lost)}")
    for part in ("product", "system_ext", "system/system", "mi_ext"):
        for f in glob.glob(f"{tree}/{part}/etc/permissions/*.xml") + glob.glob(f"{tree}/{part}/etc/sysconfig/*.xml"):
            if re.search(r'"(com\.google\.android\.feature\.AICORE_QC\w*|android\.software\.virtualization_framework)"', read(f)):
                errors.append(f"{os.path.basename(f)} khai phần cứng cas không có")
    if '"support_hdr_enhance">true' not in read(f"{tree}/product/etc/device_features/cas.xml"):
        errors.append("Thư viện ảnh mất tăng cường HDR")
    fps = re.search(r'name="fpsList">(.*?)</integer-array>', read(f"{tree}/product/etc/device_features/cas.xml"), re.S)
    if not fps or re.findall(r"\d+", fps[1]) != ["120", "60"]:
        errors.append("danh sách tần số quét phải đúng hai mức màn hình có: 120 và 60 Hz")
    for key in ("default", "thermal"):
        if prop(f"{vendor}/build.prop", f"ro.vendor.fps.switch.{key}") != "true":
            errors.append(f"thiếu ro.vendor.fps.switch.{key}: khởi động lại là màn hình về 60 Hz")
    if len(glob.glob(f"{tree}/product/priv-app/*ExtraPhoto*")) != 1:
        errors.append("cần đúng một app xoá phông com.miui.extraphoto")

    if bpf_ok != "1":
        errors.append("kernel không báo phiên bản 5.10 cho netbpfload: mất hết mạng, hoặc máy khởi động "
                      "lại mãi khi Google Play cập nhật mô-đun mạng. Dùng kernel Streak từ d7d4dfabf (kernel_run_id)")

    if not errors:
        err = compile_policy(tree, vendor, ver)
        if err:
            errors.append("luật SELinux không biên dịch được: " + err)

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
