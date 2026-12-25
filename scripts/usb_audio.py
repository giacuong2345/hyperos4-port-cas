"""Cấu hình âm thanh thứ hai cho công tắc bit-perfect, dựng từ chính cấu hình của cas.

Cấu hình gốc đưa âm thanh USB qua ADSP. ADSP đổi 44,1 kHz thành 48 kHz và cộng thêm xử lý riêng, nên
không thể ra đúng từng bit. Cấu hình này chuyển thiết bị USB sang audio.usb.default có sẵn trong vendor: thư
viện đó mở thẳng cổng ALSA của DAC đúng tần số và định dạng được yêu cầu. Các đầu ra khác giữ nguyên.
"""
import xml.etree.ElementTree as ET

XI = "http://www.w3.org/2001/XInclude"
USB = {"USB Device Out": "AUDIO_DEVICE_OUT_USB_DEVICE", "USB Headset Out": "AUDIO_DEVICE_OUT_USB_HEADSET",
       "USB Device In": "AUDIO_DEVICE_IN_USB_DEVICE", "USB Headset In": "AUDIO_DEVICE_IN_USB_HEADSET"}


def names(value):
    return [n.strip() for n in value.split(",") if n.strip()]


def check(module):
    """Tuyến phải nối các cổng có khai báo; audioserver bỏ cả file nếu sai một tuyến."""
    mixes = [m.get("name") for m in module.iter("mixPort")]
    devices = [d.get("tagName") for d in module.iter("devicePort")]
    if len(set(mixes)) != len(mixes) or len(set(devices)) != len(devices):
        raise ValueError(f"cổng khai trùng trong {module.get('name')}")
    for route in module.iter("route"):
        for name in [route.get("sink")] + names(route.get("sources")):
            if name not in mixes and name not in devices:
                raise ValueError(f"tuyến trỏ tới cổng không có: {name}")


def bit_perfect(text):
    ET.register_namespace("xi", XI)
    root = ET.fromstring(text.encode())
    modules = {m.get("name"): m for m in root.iter("module")}
    primary, usb = modules["primary"], modules["usb"]
    check(primary)

    ports = primary.find("devicePorts")
    for tag, kind in USB.items():
        port = [p for p in ports if p.get("tagName") == tag]
        if len(port) != 1 or port[0].get("type") != kind:
            raise ValueError(f"cổng {tag} khác cấu hình đã biết")
        ports.remove(port[0])
    routes, mixes = primary.find("routes"), primary.find("mixPorts")
    for route in list(routes):
        left = [n for n in names(route.get("sources")) if n not in USB]
        if route.get("sink") in USB:
            routes.remove(route)
        elif not left:                      # đầu thu chỉ dành cho USB
            routes.remove(route)
            mixes.remove(next(m for m in mixes if m.get("name") == route.get("sink")))
        else:
            route.set("sources", ",".join(left))
    used = {n for r in routes for n in [r.get("sink")] + names(r.get("sources"))}
    for mix in list(mixes):                 # đầu phát chỉ dành cho USB
        if mix.get("name") not in used:
            mixes.remove(mix)

    # Không khai định dạng: hệ thống hỏi DAC lúc cắm
    for name, role, flags in (("usb_device output", "source", None),
                              ("usb_bit_perfect", "source", "AUDIO_OUTPUT_FLAG_BIT_PERFECT"),
                              ("usb_device input", "sink", None)):
        mix = ET.SubElement(usb.find("mixPorts"), "mixPort", name=name, role=role)
        if flags:
            mix.set("flags", flags)
    for tag, kind in USB.items():
        out = tag.endswith("Out")
        ET.SubElement(usb.find("devicePorts"), "devicePort", tagName=tag, type=kind,
                      role="sink" if out else "source")
        if out:
            ET.SubElement(usb.find("routes"), "route", type="mix", sink=tag,
                          sources="usb_device output,usb_bit_perfect")
    ET.SubElement(usb.find("routes"), "route", type="mix", sink="usb_device input",
                  sources="USB Device In,USB Headset In")
    check(primary)
    check(usb)
    ET.indent(root, "    ")
    return '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n' + ET.tostring(root, encoding="unicode").rstrip() + "\n"
