#!/usr/bin/env python3
"""Chỉnh màu, độ nét, chống rung, tốc độ màn trập của video và ảnh, mức lọc nhiễu ảnh, màu ảnh của ống 2x, 5x trong bảng
thông số camera của ROM gốc.

Các bảng này do chip ảnh (ISP) và bộ chống rung đọc, nên không thêm việc cho CPU/GPU.
Mỗi chế độ có bảng riêng. Bảng màu của ảnh chỉ đụng tới ở hai ống tele, để gần với ống chính.
Sửa số tại chỗ, không đổi kích thước tệp. Bố cục khác với dự kiến thì dừng.

  tune_video.py <vendor/lib64/camera>
"""
import colorsys
import glob
import math
import os
import struct
import sys

SNAPSHOT = 1
CCT = 782           # số float của một vùng nhiệt độ màu: 4 đầu, 24x16 sắc, 24x16 độ đậm, 10 cuối
ASF = 1056          # số float của một vùng sáng trong bảng làm nét


def step(x, a, b):
    x = min(max((x - a) / (b - a), 0), 1)
    return x * x * (3 - 2 * x)


class Tuning:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.d = bytearray(f.read())
        if not self.d.startswith(b"QTI Chromatix Header\0"):
            raise SystemExit(f"{path}: không phải tệp thông số camera")
        # ba vùng (loại, vị trí, dài): ký hiệu, dữ liệu, cây chế độ
        sec = {k: (o, n) for k, o, n in (struct.unpack_from("<3Q", self.d, p) for p in (0xa0, 0xb8, 0xd0))}
        # tệp nhỏ và tệp lớn đều xếp theo thứ tự này
        if set(sec) != {0, 1, 2} or sum(sec[2]) > len(self.d):
            raise SystemExit(f"{path}: bố cục lạ")
        self.base = sec[1][0]
        self.sym, self.mode = {}, {}
        first = self.d.find(b"revision\0") - 8
        for p in range(first, sum(sec[0]) - 71, 72):
            i, name, _, mode, off, size = struct.unpack_from("<Q32s4Q", self.d, p)
            self.sym[i] = (name.split(b"\0")[0].decode("latin1"), mode, self.base + off, size)
        for p in range(sec[2][0], sum(sec[2]) - 31, 32):
            i, _, kind, _, parent = struct.unpack_from("<5i", self.d, p)
            self.mode[i] = (kind & 0xffff, kind >> 16, parent)

    def usecase(self, m):
        """Chế độ dùng (1 là ảnh chụp, 2 là video), None nếu bảng dùng chung."""
        for _ in range(12):
            kind, value, parent = self.mode[m]
            if kind == 2:
                return value
            if not parent:
                return None
            m = parent
        return None

    def floats(self, o, n):
        return struct.unpack_from(f"<{n}f", self.d, o)

    def under(self, i, name):
        """Các bảng con mang tên `name` của một khối."""
        out, todo, seen = [], [i], set()
        while todo:
            k = todo.pop()
            if k in seen:
                continue
            seen.add(k)
            n, _, o, size = self.sym[k]
            if n == name:
                out.append(k)
                continue
            for p in range(o, o + size - 15, 8):
                count, child = struct.unpack_from("<2Q", self.d, p)
                if 0 < count < 200 and child in self.sym and self.sym[child][0].startswith(name[:9]):
                    todo.append(child)
        return out


def look(h, s, night):
    """Lệch sắc (độ) và độ đậm của một màu HSV, cùng công thức với EnhancePass của ảnh chụp."""
    if not s:
        return 0, 0
    r, g, b = colorsys.hsv_to_rgb(h / 360, s, 1)
    k = min(125 / 255 / (.299 * r + .587 * g + .114 * b), 1)
    r, g, b = r * k * 255, g * k * 255, b * k * 255
    y = .299 * r + .587 * g + .114 * b
    cb, cr = (b - y) * .564, (r - y) * .713
    sat, hue = math.hypot(cb, cr), math.degrees(math.atan2(cr, cb))

    def near(mid, half):
        return 1 - step(abs(math.remainder(hue - mid, 360)), half * .5, half)
    blue, green = near(-38, 45), near(165, 38)
    on = step(sat, 7, 18) * (1 - step(sat, 55, 95))
    # Video không có mạng tách da: dải màu da giữ nguyên.
    on *= 1 - max(1 - step(abs(math.remainder(h - 22, 360)), 28, 45), 0)
    gain = 1 + on * (.08 + (.45 if night else .28) * blue + .12 * green)
    turn = math.radians(on * (3 * blue * step(-37 - hue, -8, 8) + 8 * near(148, 26)))
    cb, cr = (cb * math.cos(turn) - cr * math.sin(turn)) * gain, (cb * math.sin(turn) + cr * math.cos(turn)) * gain
    r, b = y + cr / .713, y + cb / .564
    g = (y - .299 * r - .114 * b) / .587
    rgb = [min(max(v / 255, 0), 1) for v in (r, g, b)]
    h2, s2, _ = colorsys.rgb_to_hsv(*rgb)
    return math.remainder(h2 * 360 - h, 360), s2 - s


LOOK = [[look(15 * i, j / 16, night) for i in range(24) for j in range(16)] for night in (False, True)]


def colour(t):
    done = set()
    for i, (name, mode, _, _) in t.sym.items():
        if name != "tdl10_ipe" or t.usecase(mode) == SNAPSHOT:
            continue
        for a in t.under(i, "mod_tdl10_aec_data"):
            _, _, o, size = t.sym[a]
            for p in range(o, o + size, 48):
                lux = t.floats(p, 1)[0]
                k = struct.unpack_from("<Q", t.d, p + 40)[0]
                if k in done:
                    continue
                done.add(k)
                name, _, c, n = t.sym[k]
                if name != "mod_tdl10_cct_data" or n % (CCT * 4):
                    raise SystemExit(f"{t.path}: bảng màu lạ")
                for q in range(c, c + n, CCT * 4):
                    v = list(t.floats(q + 16, 768))
                    if max(map(abs, v[:384])) > 30 or max(map(abs, v[384:])) > 1:
                        raise SystemExit(f"{t.path}: số trong bảng màu lạ")
                    for j, (dh, ds) in enumerate(LOOK[lux >= 340]):
                        if dh:
                            v[j] = min(max(v[j] + dh, -15), 15)
                        if ds:
                            v[384 + j] = min(max(v[384 + j] + ds, -.3), max(.3, v[384 + j]))
                    struct.pack_into("<768f", t.d, q + 16, *v)
    return len(done)


def warm(h, s):
    """Mức áp dụng cho màu cam, vàng đậm; màu da (độ đậm dưới 0,5) không đổi."""
    return step(s, .5, .75) * (1 - step(abs(math.remainder(h - 30, 360)), 15, 35))


def match(t, lens):
    """Màu ảnh chụp của ống tele. Đo cùng điểm trên một cảnh: màu cam ở 2x nhạt hơn 1x 0,12 độ đậm.
    Ống 5x có 14/17 chế độ để trống bảng màu (toàn số 0): chép bảng của chế độ còn lại trong cùng tệp."""
    if lens not in ("tele2x", "tele5x"):
        return 0
    zones = {}          # (nhiệt độ màu, vị trí 768 số) theo từng bảng, kèm độ sáng
    for i, (name, mode, _, _) in t.sym.items():
        if name != "tdl10_ipe" or t.usecase(mode) != SNAPSHOT:
            continue
        for a in t.under(i, "mod_tdl10_aec_data"):
            _, _, o, size = t.sym[a]
            for p in range(o, o + size, 48):
                k = struct.unpack_from("<Q", t.d, p + 40)[0]
                name, _, c, n = t.sym[k]
                if name != "mod_tdl10_cct_data" or n % (CCT * 4):
                    raise SystemExit(f"{t.path}: bảng màu lạ")
                for q in range(c, c + n, CCT * 4):
                    zones[q + 16] = (t.floats(p, 1)[0], t.floats(q, 1)[0])
    old = {q: t.floats(q, 768) for q in zones}
    if any(max(map(abs, v[:384])) > 30 or max(map(abs, v[384:])) > 1 for v in old.values()):
        raise SystemExit(f"{t.path}: số trong bảng màu lạ")
    full = [q for q in zones if any(old[q])]
    if not full:
        raise SystemExit(f"{t.path}: mọi bảng màu đều trống")
    for q, (lux, cct) in zones.items():
        near = q if any(old[q]) else min(full, key=lambda f: (abs(zones[f][0] - lux), abs(zones[f][1] - cct)))
        v = list(old[near])
        for j in range(384):
            on = warm(15 * (j // 16), j % 16 / 16)
            if on:
                v[384 + j] = min(max(v[384 + j] + .08 * on, -.3), max(.3, v[384 + j]))
                if lens == "tele5x":
                    v[j] = max(v[j] - 3 * on, -15)
        struct.pack_into("<768f", t.d, q, *v)
    return len(zones)


LUMA = (.2126, .7152, .0722)


def matrix(t, lens):
    """Ma trận màu của ống 5x: bộ mặc định đậm ngang ống chính (khoảng 2,9), bộ dùng cho một số chế độ chỉ 2,2 đến 2,6
    nên ảnh nhạt; nâng lên cùng mức, tổng mỗi hàng vẫn là 1 nên màu xám không đổi. Màu trắng lệch giữa
    các ống không bù ở đây: độ lệch đổi theo cảnh, đã có remember() lo."""
    if lens != "tele5x":
        return 0
    done = set()
    for i, (name, _, _, _) in t.sym.items():
        if name not in ("cc13_bps", "cc13_ife"):
            continue
        for a in t.under(i, "mod_cc13_cct_data"):
            _, _, o, size = t.sym[a]
            if size % 72:
                raise SystemExit(f"{t.path}: ma trận màu lạ")
            for p in range(o + 16, o + size, 72):
                if p in done:
                    continue
                m = list(t.floats(p, 9))
                if any(abs(sum(m[r:r + 3]) - 1) > .01 for r in (0, 3, 6)) or m[0] < 1:
                    raise SystemExit(f"{t.path}: ma trận màu lạ")
                grey = [sum(LUMA[r] * m[3 * r + c] for r in range(3)) for c in range(3)]
                depth = math.sqrt(sum((m[j] - grey[j % 3]) ** 2 for j in range(9)))
                if depth < 2:       # ma trận đơn vị
                    continue
                done.add(p)
                k = max(2.9 / depth, 1)
                m = [grey[j % 3] + (m[j] - grey[j % 3]) * k for j in range(9)]
                struct.pack_into("<9f", t.d, p, *m)
    if not done:
        raise SystemExit(f"{t.path}: không thấy ma trận màu")
    return len(done)


def remember(t, lens):
    """Đánh dấu ống 2x và 5x cho đoạn nhớ màu trắng (devices/cas/camera/white.c). Ô 28 của dualcamSyncV1 là
    kiểu ra của ống phụ, chỉ được đọc khi ô 27 (bật kiểu trộn) khác 0; ở cas ô 27 luôn là 0."""
    if lens not in ("tele2x", "tele5x"):
        return 0
    n = 0
    for name, _, o, size in t.sym.values():
        if name != "dualcamSyncV1":
            continue
        if size != 264 or struct.unpack_from("<I", t.d, o + 27 * 8)[0] or struct.unpack_from("<I", t.d, o + 28 * 8)[0]:
            raise SystemExit(f"{t.path}: bảng dualcamSyncV1 lạ")
        struct.pack_into("<I", t.d, o + 28 * 8, 5)
        n += 1
    if not n:
        raise SystemExit(f"{t.path}: không thấy dualcamSyncV1")
    return n


def sharpen(t):
    """Chỉ khi đủ sáng: tối mà làm nét thêm thì chỉ thấy nhiễu."""
    done = set()
    for i, (name, mode, _, _) in t.sym.items():
        if name != "asf30_ipe" or t.usecase(mode) != 2:
            continue
        for a in t.under(i, "mod_asf30_aec_data"):
            _, _, o, size = t.sym[a]
            if size % (ASF * 4):
                raise SystemExit(f"{t.path}: bảng làm nét lạ")
            for p in range(o, o + size, ASF * 4):
                low, _, high = t.floats(p + 16, 3)
                if not 1 <= low < high < 1000:
                    raise SystemExit(f"{t.path}: vùng làm nét lạ")
                if p in done or high > 6:   # độ khuếch đại của cảm biến
                    continue
                done.add(p)
                # hệ số mép sáng và mép tối của lớp mịn, rồi của lớp thô
                for at, k in ((226, 1.12), (648, 1.2)):
                    v = t.floats(p + at * 4, 128)
                    if min(v) < 0 or max(v) > 7.9:
                        raise SystemExit(f"{t.path}: hệ số làm nét lạ")
                    struct.pack_into("<128f", t.d, p + at * 4, *(min(x * k, max(x, 2.5)) for x in v))
    return len(done)


# Thứ tự các ô lấy từ mã của com.qti.node.eisv3.so (chỗ chọn biên theo độ phân giải và fps) và tên
# thông số trong com.qti.eisv3.so. Ô đầu là biên ngang chung; các ô sau là biên dọc từng chế độ.
# Số khung nhìn trước không đụng tới: node này chặn ở 30, mọi ống đã đủ 30.
EIS = {"width": 0x18, "height_fhd30": 0x20, "height_4k30": 0x38, "blur_masking": 0x330, "blur_min_strength": 0x338,
       "pan_min": 0x358, "pan_max": 0x360}


def steady(t, lens):
    """Biên ngang chỉ 20% nên lắc ngang mạnh là hết chỗ bù; chế độ siêu chống rung dùng 35%.
    Ống chính và 5x còn tự giảm lực còn 60% khi thiếu sáng, các ống khác thì không giảm."""
    done = 0
    for name, _, o, size in t.sym.values():
        if name != "eis12_sw":
            continue
        if size != 55816:
            raise SystemExit(f"{t.path}: bảng chống rung lạ")

        def raise_to(key, value):
            old, = t.floats(o + EIS[key], 1)
            if not .1 <= old <= 1:
                raise SystemExit(f"{t.path}: {key} = {old} lạ")
            struct.pack_into("<f", t.d, o + EIS[key], max(old, value))
        if lens not in ("ultra_wide", "front"):   # hai ống này cần khung hình rộng
            raise_to("width", .26)
        # Cảm biến 4:3 quay 16:9 thừa sẵn chiều cao. 4K đã dùng chỗ thừa đó, 1080p thì chưa.
        raise_to("height_fhd30", min(t.floats(o + EIS["height_4k30"], 1)[0], .4))
        if struct.unpack_from("<I", t.d, o + EIS["blur_masking"])[0]:
            raise_to("blur_min_strength", .95)
            # Lia máy nhanh hơn ngưỡng này (rad/giây) thì lực trở lại đủ. Hai ngưỡng vốn trùng nhau
            # nên lực nhảy bậc lúc bắt đầu và kết thúc lia; tách ra để chuyển dần.
            for key, value in (("pan_min", .05), ("pan_max", .25)):
                old, = t.floats(o + EIS[key], 1)
                if not .05 <= old <= .25:
                    raise SystemExit(f"{t.path}: {key} = {old} lạ")
                struct.pack_into("<f", t.d, o + EIS[key], value)
        done += 1
    return done


# Mức khuếch đại tối đa trong lúc còn giữ từng nấc màn trập (ms).
SHUTTER = {"main": {10: 32, 20: 96}, "ultra_wide": {10: 32, 20: 64}, "tele2x": {10: 32}, "tele5x": {10: 32}, "front": {10: 4, 20: 12}}
# Ảnh chụp (bảng chung của mỗi ống). Ảnh zoom được gộp từ 10 khung nên chịu thêm hạt được; ống 0,5x
# không gộp và ít lộ nhoè nên đổi ít. Camera trước cũng không gộp: đẩy khuếch đại nhiều là da đầy nhiễu. Mốc cuối giữ nguyên: chỗ rất tối vẫn sáng như cũ.
PHOTO = {"main": {10: 16}, "ultra_wide": {20: 10, 30: 18, 40: 34}, "tele2x": {10: 10, 20: 24, 30: 72},
         "tele5x": {10: 12, 20: 40, 30: 96}, "front": {10: 1.3, 20: 2.6, 30: 5, 40: 9, 50: 13, 60: 17}}


def shutter(t, lens):
    """Lia máy, đi bộ hoặc người cử động mà nhoè là do màn trập mở lâu. Thiếu sáng thì tăng khuếch đại
    trước, mở màn trập sau. 10 ms khớp đèn 50 Hz. Trả về số bảng (video, ảnh) đã chỉnh."""
    done, count = set(), {}
    for name, mode, o, size in list(t.sym.values()):
        if name != "Arbitration":
            continue
        use = t.usecase(mode)
        if use not in (2, None):
            continue
        tables = [k for (n, k) in (struct.unpack_from("<2Q", t.d, p) for p in range(o, o + size - 15, 8))
                  if 0 < n < 30 and t.sym.get(k, ("",))[0] == "expTables"]
        for table in tables:
            _, _, o2, size2 = t.sym[table]
            for p in range(o2, o2 + size2 - 15, 8):
                n, k = struct.unpack_from("<2Q", t.d, p)
                if not 2 < n < 30 or t.sym.get(k, ("",))[0] != "expKneeEntries":
                    continue
                if (k, use) in done:
                    continue
                done.add((k, use))
                _, _, c, bytes_ = t.sym[k]
                if bytes_ != n * 32:
                    raise SystemExit(f"{t.path}: bảng phơi sáng lạ")
                # mỗi mốc: khuếch đại, màn trập (ns), kiểu tăng, chỉ số = log1.03(tích so với mốc đầu)
                rows = [[t.floats(c + 32 * i, 1)[0], struct.unpack_from("<Q", t.d, c + 32 * i + 8)[0],
                         t.floats(c + 32 * i + 24, 1)[0]] for i in range(n)]

                def index(r):
                    return math.log(r[0] * r[1] / (rows[0][0] * rows[0][1])) / math.log(1.03)
                if any(abs(index(r) - r[2]) > .2 for r in rows):
                    raise SystemExit(f"{t.path}: bảng phơi sáng lạ")
                # bảng chung mở tới 60 ms trở lên là của chế độ chụp thường; các bảng khác có việc riêng
                if use is None and rows[-1][1] < 60_000_000:
                    continue
                count[use] = count.get(use, 0) + 1
                for time, gain in (SHUTTER if use else PHOTO)[lens].items():
                    at = [i for i in range(1, n - 1) if rows[i][1] == time * 1_000_000]
                    if at:
                        rows[at[-1]][0] = max(rows[at[-1]][0], float(gain))
                if use is None:     # nấc sau không được khuếch đại ít hơn nấc trước
                    for i in range(1, n):
                        rows[i][0] = max(rows[i][0], rows[i - 1][0])
                if any(a[0] > b[0] or index(a) >= index(b) for a, b in zip(rows, rows[1:])):
                    raise SystemExit(f"{t.path}: bảng phơi sáng không tăng dần")
                for i, r in enumerate(rows):
                    if abs(index(r) - r[2]) < .2:
                        continue
                    struct.pack_into("<f", t.d, c + 32 * i, r[0])
                    struct.pack_into("<f", t.d, c + 32 * i + 24, index(r))
    return count.get(2, 0), count.get(None, 0)


# Lọc nhiễu của ISP rồi làm nét ngay sau đó: ảnh tối bị miết thành vệt, vệt lại được kẻ đậm, nhìn như tranh sơn dầu.
# Bảng của mỗi bộ chia theo mức khuếch đại cảm biến. Hai bộ lọc giữ nguyên mọi số, chỉ dời ngưỡng: từ mức 2,5 trở lên
# dùng bảng vốn dành cho mức thấp hơn chừng này lần. Nhiễu còn lại do EnhancePass và SkinPass lọc, chúng biết chừa sợi ra.
# Chỉ làm cho camera trước. Ống sau để nguyên bản gốc: lọc nhẹ đi thì hạt còn sót bị làm nét, zoom xa phóng to lên thành
# chấm trắng, chấm đen trên tường và mép răng cưa.
SHIFT = {"hnr10": (1088, 2.1), "anr10": (48, 1.4)}
KEEP_SHARP = .35    # phần độ nét còn lại ở chỗ tối


def zones(t, block, rec):
    """Vị trí các vùng sáng trong những bảng chỉ dành cho ảnh chụp."""
    use = {}
    for i, (name, mode, _, _) in list(t.sym.items()):
        if name.startswith(block + "_"):
            for a in t.under(i, f"mod_{block}_aec_data"):
                use.setdefault(a, set()).add(t.usecase(mode))
    for a, modes in use.items():
        if modes != {SNAPSHOT}:
            continue
        _, _, o, size = t.sym[a]
        if not size or size % rec:
            raise SystemExit(f"{t.path}: bảng {block} lạ")
        yield o, size


def denoise(t):
    moved = {}
    for block, (rec, far) in SHIFT.items():
        for o, size in zones(t, block, rec):
            for p in range(o, o + size, rec):
                v = t.floats(p, 8)      # độ sáng từ, đến; khuếch đại từ, đến; xen kẽ số 0
                if any(v[1::2]) or not 1 <= v[4] <= v[6] <= 400:
                    raise SystemExit(f"{t.path}: vùng {block} lạ")
                for at in (4, 6):
                    struct.pack_into("<f", t.d, p + at * 4, v[at] * (1 + (far - 1) * step(v[at], 1, 2.5)))
            moved[block] = moved.get(block, 0) + (size > rec)
    return moved


def calm(t):
    """Bớt làm nét ảnh chụp khi tối; đủ sáng (khuếch đại dưới 2) thì gần như không đổi."""
    n = 0
    for o, size in zones(t, "asf30", ASF * 4):
        for p in range(o, o + size, ASF * 4):
            v = t.floats(p, 8)
            if any(v[1::2]) or not 1 <= v[4] <= v[6] <= 400 or v[6] > 3 * v[4]:   # vùng phủ mọi mức sáng: để nguyên
                continue
            k = 1 - (1 - KEEP_SHARP) * step(v[4], 1, 8)
            if k == 1:
                continue
            n += 1
            for at in (226, 648):       # hệ số mép sáng và mép tối của lớp mịn, rồi của lớp thô
                c = t.floats(p + at * 4, 128)
                if min(c) < 0 or max(c) > 7.99:
                    raise SystemExit(f"{t.path}: hệ số làm nét lạ")
                struct.pack_into("<128f", t.d, p + at * 4, *(x * k for x in c))
    return n


def main(folder):
    lenses = {"ov48c_wide": "main", "imx350_ultra_wide": "ultra_wide", "s5k2l7_tele2x": "tele2x",
              "imx586_tele5x": "tele5x", "s5k3t2": "front"}
    files = sorted(glob.glob(f"{folder}/com.qti.tuned.cas_*.bin"))
    if len(files) != len(lenses):
        raise SystemExit(f"cần {len(lenses)} tệp thông số ống kính, thấy {len(files)}")
    for path in files:
        lens = next((v for k, v in lenses.items() if path.endswith(k + ".bin")), None)
        if not lens:
            raise SystemExit(f"ống kính lạ: {path}")
        t = Tuning(path)
        size = len(t.d)
        c, s, e, (x, still) = colour(t), sharpen(t), steady(t, lens), shutter(t, lens)
        m, n = match(t, lens), matrix(t, lens)
        remember(t, lens)
        h, q = (denoise(t), calm(t)) if lens == "front" else ({}, 0)
        if lens == "front" and (len(h) != len(SHIFT) or not q) or not c or not e or not x or not still or len(t.d) != size:
            raise SystemExit(f"{path}: không chỉnh được (màu {c}, chống rung {e}, phơi sáng {x}, {still}, lọc nhiễu {h})")
        with open(path + ".new", "wb") as f:
            f.write(t.d)
        os.chmod(path + ".new", os.stat(path).st_mode & 0o777)
        os.replace(path + ".new", path)
        print(f"video {lens}: {c} bảng màu, {s} bảng nét, {e} bảng chống rung, {x} bảng phơi sáng; ảnh: {still} bảng phơi sáng"
              + (f", {sum(h.values())} bảng lọc nhiễu, {q} vùng bớt nét" if h else "")
              + (f", {m} bảng màu, {n} ma trận màu" if m else ""))


if __name__ == "__main__":
    main(sys.argv[1])
