// Trọng tài giữa nhánh da và nhánh nét. Mỗi nhánh nhìn cùng một ảnh gốc và chỉ đưa ra phần muốn đổi:
// - sáng tối, màu: hai nhánh cùng muốn một chiều thì không cộng dồn;
// - vân: nhánh da vừa làm dịu chỗ nào thì nhánh nét cũng nhẹ tay theo đúng mức đó;
// - khí sắc: da sáng lên mà màu không đậm theo thì nhợt, nên bù sắc hồng ấm đúng phần còn thiếu;
// - soát lại với ảnh gốc: vân da mất quá nhiều thì trả lại, gắt hơn gốc thì ghìm xuống, màu da lệch quá xa thì kéo về.
#include "settle.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

namespace {
typedef std::vector<float> Map;
template <class F> void rows(int n, F f) {
    std::vector<std::thread> t;
    for (int i = 0; i < 4; i++) t.emplace_back([=] { f(n * i / 4, n * (i + 1) / 4); });
    for (auto &x : t) x.join();
}
inline float step(float x, float a, float b) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}
// Phần trùng nhau của hai mức đổi cùng chiều.
inline float shared(float a, float b) { return a * b > 0 ? .65f * (std::fabs(a) < std::fabs(b) ? a : b) : 0; }
// Dưới a giữ nguyên, càng xa càng nén, không bao giờ quá b.
inline float cap(float x, float a, float b) { return x <= a ? x : a + (b - a) * (1 - std::exp(-(x - a) / (b - a))); }

// Sắc da khoẻ (hồng, hơi ấm) theo độ sáng, Cb và Cr trừ 128; quanh 50 độ, đậm khoảng 16 trong CIELAB như chân dung Douyin.
void healthy(float y, float &cb, float &cr) {
    static const float at[] = {30, 70, 110, 150, 185, 215, 250}, b[] = {-5.5f, -9.4f, -11.9f, -12.8f, -12.4f, -9.7f, -3.2f}, r[] = {8.5f, 13.0f, 16.5f, 18.4f, 18.6f, 14.8f, 4.5f};
    int i = 0;
    while (i < 5 && y > at[i + 1]) i++;
    const float t = std::clamp((y - at[i]) / (at[i + 1] - at[i]), 0.f, 1.f);
    cb = b[i] + (b[i + 1] - b[i]) * t; cr = r[i] + (r[i + 1] - r[i]) * t;
}

struct Grid {   // lưới ô q điểm ảnh, đọc nội suy
    int q, W, H;
    size_t size() const { return (size_t)W * H; }
    // Một dòng ảnh: chuẩn bị nội suy dọc, rồi trộn ngang bằng bảng.
    void line(const Map &m, int y, std::vector<float> &out) const {
        const float v = std::clamp((y + .5f) / q - .5f, 0.f, H - 1.f);
        const int j = std::min((int)v, H - 2);
        const float f = v - j, *p = &m[(size_t)j * W];
        out.resize(W);
        for (int i = 0; i < W; i++) out[i] = p[i] * (1 - f) + p[i + W] * f;
    }
};
void blur(Map &m, int W, int H) {   // 3x3
    Map t(m);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) t[(size_t)y * W + x] = (m[(size_t)y * W + std::max(x - 1, 0)] + m[(size_t)y * W + x] + m[(size_t)y * W + std::min(x + 1, W - 1)]) / 3;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) m[(size_t)y * W + x] = (t[(size_t)std::max(y - 1, 0) * W + x] + t[(size_t)y * W + x] + t[(size_t)std::min(y + 1, H - 1) * W + x]) / 3;
}
}  // namespace

void Settle(const uint8_t *oy, const uint8_t *ouv, const uint8_t *ey, const uint8_t *euv, uint8_t *yp, int ys, uint8_t *uv, int uvs,
            int w, int h, bool crFirst, const float *ai, SettleInfo *info) {
    const int q = std::max(4, std::max(w, h) / 220) & ~1;
    const Grid g{q, (w + q - 1) / q, (h + q - 1) / q};
    if (g.W < 2 || g.H < 2) return;
    const size_t N = g.size();
    Map skin(N, 0.f), base(N), a(N), b(N), chroma[4], hue[2], drop(N), ha(N), hb(N), ho(N), gain(N), pull(N);
    for (auto &c : chroma) c.resize(N);
    for (auto &c : hue) c.resize(N);
    // Trung bình mỗi ô: ảnh gốc và mức đổi của từng nhánh.
    rows(g.H, [&](int from, int to) {
        for (int Y = from; Y < to; Y++)
            for (int X = 0; X < g.W; X++) {
                const int x1 = std::min(w, (X + 1) * q), y1 = std::min(h, (Y + 1) * q);
                int s = 0, da = 0, db = 0, n = 0, c[4] = {}, m = 0, z[2] = {};
                for (int y = Y * q; y < y1; y++)
                    for (int x = X * q; x < x1; x++, n++) {
                        const int o = oy[(size_t)y * w + x];
                        s += o; da += yp[(size_t)y * ys + x] - o; db += ey[(size_t)y * w + x] - o;
                    }
                for (int y = Y * q / 2; y < y1 / 2; y++)
                    for (int x = X * q & ~1; x + 1 < x1; x += 2, m++)
                        for (int k = 0; k < 2; k++) {
                            const int o = ouv[(size_t)y * w + x + k];
                            z[k] += o - 128; c[k] += uv[(size_t)y * uvs + x + k] - o; c[2 + k] += euv[(size_t)y * w + x + k] - o;
                        }
                const size_t i = (size_t)Y * g.W + X;
                base[i] = (float)s / n; a[i] = (float)da / n; b[i] = (float)db / n;
                for (int k = 0; k < 4; k++) chroma[k][i] = m ? (float)c[k] / m : 0;
                for (int k = 0; k < 2; k++) hue[k][i] = m ? (float)z[k] / m : 0;
                if (ai) {
                    const float u = std::clamp((X * q + q * .5f) / w * 256 - .5f, 0.f, 254.99f), v = std::clamp((Y * q + q * .5f) / h * 256 - .5f, 0.f, 254.99f);
                    const int p = (int)u, r = (int)v;
                    const float f = u - p, e = v - r, *t = ai + r * 256 + p;
                    skin[i] = step((t[0] * (1 - f) + t[1] * f) * (1 - e) + (t[256] * (1 - f) + t[257] * f) * e, .25f, .7f);
                }
            }
    });
    // Giới hạn kéo sáng xét theo cả mảng da, không theo từng ô: xét từng ô thì chỗ tối được kéo nhiều hơn chỗ
    // sáng, khối mặt bẹt đi. Da nâu, da ngăm phải ra đúng là da nâu; chỉ mặt tối sẫm (ngược sáng) mới được kéo nhiều.
    Map want(N), wide(N), dark(N), part(skin), keep(N, 1.f);
    for (size_t i = 0; i < N; i++) {
        want[i] = a[i] + b[i] - shared(a[i], b[i]);
        wide[i] = want[i] * skin[i]; dark[i] = base[i] * skin[i];
    }
    for (int t = 0; t < 14; t++) { blur(wide, g.W, g.H); blur(dark, g.W, g.H); blur(part, g.W, g.H); }
    for (size_t i = 0; i < N; i++) {
        if (skin[i] > 0 && part[i] > .02f) {
            const float move = std::fabs(wide[i] / part[i]), most = 34 - 12 * step(dark[i] / part[i], 45, 115);
            if (move > .5f) keep[i] = 1 - skin[i] * (1 - cap(move, .45f * most, most) / move);
        }
        const float left = std::copysign(cap(std::fabs(want[i] * keep[i]), 26, 48), want[i]);
        drop[i] = a[i] + b[i] - left;
        keep[i] = .25f + .75f * keep[i];   // màu đổi theo cùng tỉ lệ, nếu không da xám đi; ám xanh vẫn được gỡ một phần
        for (int k = 0; k < 2; k++) {
            const float both = shared(chroma[k][i], chroma[2 + k][i]);
            hue[k][i] = (hue[k][i] + (chroma[k][i] + chroma[2 + k][i] - both) * keep[i]) * skin[i];   // sắc da sau khi gộp
            chroma[k][i] = both;
        }
        dark[i] = (base[i] + left) * skin[i];
    }
    blur(keep, g.W, g.H);
    part = skin;
    for (int t = 0; t < 8; t++) { blur(hue[0], g.W, g.H); blur(hue[1], g.W, g.H); blur(dark, g.W, g.H); blur(part, g.W, g.H); }
    Map life[2] = {Map(N), Map(N)}, warm(N, 1.f);   // phần sắc bù thêm; warm: độ đậm trung bình của da quanh đó
    double lack = 0, lacks = 0;
    for (size_t i = 0; i < N; i++) {
        if (skin[i] <= 0 || part[i] < .02f) continue;
        float t[2];
        healthy(dark[i] / part[i], t[!crFirst ? 0 : 1], t[!crFirst ? 1 : 0]);
        // Chỉ xét độ đậm theo hướng sắc da khoẻ; da đã đủ hồng ấm thì không thêm gì.
        const float full = std::hypot(t[0], t[1]), now = (hue[0][i] * t[0] + hue[1][i] * t[1]) / part[i] / full;
        const float add = std::min(.6f * std::max(full - now, 0.f), 9.f) * step(now, 1, 6);
        warm[i] = std::max(now, 4.f);
        for (int k = 0; k < 2; k++) life[k][i] = add * t[k] / full * std::min(1.f, 1.6f * skin[i]);
        lack += add * skin[i]; lacks += skin[i];
    }
    blur(life[0], g.W, g.H); blur(life[1], g.W, g.H); blur(warm, g.W, g.H);
    blur(drop, g.W, g.H); blur(chroma[0], g.W, g.H); blur(chroma[1], g.W, g.H);

    // Mức vân trong ô (đã trừ phần sáng tối chung) của ảnh gốc, bản da, rồi của bản gộp.
    auto texture = [&](bool merged) {
        rows(g.H, [&, merged](int from, int to) {
            std::vector<float> lb, la, le, lh;
            for (int Y = from; Y < to; Y++) {
                std::vector<double> so(g.W), sa(g.W);
                std::vector<int> n(g.W);
                for (int y = Y * q; y < std::min(h, (Y + 1) * q); y++) {
                    g.line(base, y, lb); g.line(a, y, la); g.line(b, y, le);
                    if (merged) g.line(ha, y, lh);
                    for (int x = 0; x < w; x++) {
                        const float u = std::clamp((x + .5f) / q - .5f, 0.f, g.W - 1.f);
                        const int i = std::min((int)u, g.W - 2);
                        const float f = u - i;
                        auto at = [&](const std::vector<float> &l) { return l[i] * (1 - f) + l[i + 1] * f; };
                        const float o = oy[(size_t)y * w + x], O = o - at(lb), A = yp[(size_t)y * ys + x] - o - at(la);
                        float r = O + A;
                        if (merged) r += (ey[(size_t)y * w + x] - o - at(le)) * at(lh);
                        so[x / q] += O * O; sa[x / q] += r * r; n[x / q]++;
                    }
                }
                for (int X = 0; X < g.W; X++) {
                    ho[(size_t)Y * g.W + X] = (float)(so[X] / n[X]);
                    hb[(size_t)Y * g.W + X] = (float)(sa[X] / n[X]);
                }
            }
        });
    };
    texture(false);
    blur(ho, g.W, g.H); blur(hb, g.W, g.H);
    for (size_t i = 0; i < N; i++) ha[i] = std::clamp(std::sqrt((hb[i] + .05f) / (ho[i] + .05f)), .25f, 1.f);   // nhánh nét nhẹ tay theo nhánh da
    texture(true);
    blur(ho, g.W, g.H); blur(hb, g.W, g.H);
    int face = 0;
    if (ai) for (int k = 0; k < 256 * 256; k++) face += ai[256 * 256 + k] > .6f;
    const bool person = face > 200;   // có mặt người: giữ vân da nhiều hơn; chỉ có tay chân thì vân thường là đốm do máy làm nét
    double area = 0, twice = 0, before = 0, after = 0, back = 0;
    for (size_t i = 0; i < N; i++) {
        const float r = std::sqrt((hb[i] + .05f) / (ho[i] + .05f)), rough = std::sqrt(ho[i]);
        // Tóc, lông mày vốn đã nhiều nét: đẩy thêm là bết thành mảng sáng tối, nên chỉ cho nhỉnh hơn gốc một chút.
        // Mảnh vân mịn mới cần trả lại; ô có đốm, mép rõ thì phần mất đi chính là thứ muốn bỏ.
        // Ô được nâng sáng nhiều: vân gốc là nhiễu đã bị miết thành vệt, đừng kéo về; tương phản thì được tăng theo độ sáng.
        const float up = std::max((base[i] + a[i] + b[i] - drop[i]) / std::max(base[i], 20.f), 1.f);
        const float least = (1 - .95f * step(up, 1.15f, 1.5f)) * (person ? .86f : .58f) * (1 - step(rough, person ? 6 : 4, person ? 13 : 9)), most = 1.08f + (1 - skin[i]) * (.10f + .55f * (1 - step(rough, 1, 7)));
        const float cap1 = person ? std::max(most, std::min(up, 1.7f)) : most;
        pull[i] = skin[i] * std::max(0.f, least - r);
        gain[i] = r > cap1 ? cap1 / r : 1;
        if (skin[i] > .5f) {
            area++; twice += std::fabs(drop[i]); before += r; after += r * gain[i] + pull[i]; back += pull[i] > .02f || gain[i] < .98f;
        }
    }
    blur(pull, g.W, g.H); blur(gain, g.W, g.H);
    if (info && area > 0) *info = {(float)(twice / area), (float)(before / area), (float)(after / area), (float)(back / area), lacks > 0 ? (float)(lack / lacks) : 0};

    rows(h / 2, [&](int from, int to) {
        std::vector<float> lb, la, le, lh, lg, lp, ld, ls, lk, lw, lc[2], lf[2];
        for (int j = from; j < to; j++) {
            for (int y = j * 2; y < (j == h / 2 - 1 ? h : j * 2 + 2); y++) {
                g.line(base, y, lb); g.line(a, y, la); g.line(b, y, le); g.line(ha, y, lh); g.line(gain, y, lg); g.line(pull, y, lp); g.line(drop, y, ld);
                const uint8_t *o = oy + (size_t)y * w, *e = ey + (size_t)y * w;
                uint8_t *z = yp + (size_t)y * ys;
                for (int x = 0; x < w; x++) {
                    const float u = std::clamp((x + .5f) / q - .5f, 0.f, g.W - 1.f);
                    const int i = std::min((int)u, g.W - 2);
                    const float f = u - i;
                    auto at = [&](const std::vector<float> &l) { return l[i] * (1 - f) + l[i + 1] * f; };
                    const float B = at(lb), A = at(la), E = at(le), O = o[x] - B;
                    const float fine = O + (z[x] - o[x] - A) + (e[x] - o[x] - E) * at(lh);
                    z[x] = (uint8_t)std::clamp(B + A + E - at(ld) + fine * at(lg) + O * at(lp) + .5f, 0.f, 255.f);
                }
            }
            g.line(chroma[0], j * 2, lc[0]); g.line(chroma[1], j * 2, lc[1]); g.line(skin, j * 2, ls); g.line(keep, j * 2, lk); g.line(warm, j * 2, lw); g.line(life[0], j * 2, lf[0]); g.line(life[1], j * 2, lf[1]);
            const uint8_t *o = ouv + (size_t)j * w, *e = euv + (size_t)j * w;
            uint8_t *z = uv + (size_t)j * uvs;
            for (int x = 0; x + 1 < w; x += 2) {
                const float u = std::clamp((x + 1.f) / q - .5f, 0.f, g.W - 1.f);
                const int i = std::min((int)u, g.W - 2);
                const float f = u - i;
                auto at = [&](const std::vector<float> &l) { return l[i] * (1 - f) + l[i + 1] * f; };
                float d[2];
                for (int k = 0; k < 2; k++) d[k] = z[x + k] - o[x + k] + e[x + k] - o[x + k] - at(lc[k]);
                const float s = at(ls), some = at(lk), far = std::hypot(d[0], d[1]) * some, all = some * (far > 9 ? 1 - s + s * cap(far, 9, 20) / far : 1);
                // Chỉ điểm ảnh có sắc da mới được bù, nên áo trắng, nền sát tay không ửng theo.
                const float l0 = at(lf[0]), l1 = at(lf[1]), n = std::hypot(l0, l1);
                float c[2] = {o[x] + d[0] * all, o[x + 1] + d[1] * all};
                if (n > .1f) {
                    const float own = ((c[0] - 128) * l0 + (c[1] - 128) * l1) / n, on = step(own / at(lw), .3f, .75f);
                    c[0] += l0 * on; c[1] += l1 * on;
                }
                for (int k = 0; k < 2; k++) z[x + k] = (uint8_t)std::clamp(c[k] + .5f, 0.f, 255.f);
            }
        }
    });
}
