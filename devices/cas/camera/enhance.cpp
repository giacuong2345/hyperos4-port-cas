// Làm nét theo vùng, tương phản vùng và độ tươi màu.
// Màu và độ tương phản chỉnh theo hướng ảnh cảnh của Huawei Pura 80 Pro+ (đo so với Xiaomi 17 Pro
// trên cùng một cảnh): trời xanh đậm, cây xanh bớt vàng, vùng tối có chi tiết thì sáng lên.
// Mảng trơn giữ nguyên để không nổi nhiễu; mép đã rõ không bị viền sáng; da làm rất nhẹ.
// Ảnh mềm cả khung (ống 2x, 5x lúc thiếu sáng hay lệch nét chút ít) được kéo nét ở tầm rộng hơn trước đó.
#include "enhance.h"
#include "enhance_gpu.h"
#include "strand.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <thread>
#include <vector>

namespace {
using Plane = std::vector<float>;

template <class F> void rows(int n, F f) {
    const int k = 4;
    std::vector<std::thread> t;
    for (int i = 1; i < k; i++) t.emplace_back([=] { f((int)((int64_t)n * i / k), (int)((int64_t)n * (i + 1) / k)); });
    f(0, n / k);
    for (auto &x : t) x.join();
}

inline float step(float x, float a, float b) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

void box(Plane &a, int w, int h, int r) {
    Plane b(a.size());
    const float k = 1.f / (2 * r + 1);
    for (int y = 0; y < h; y++) {
        const float *s = &a[(size_t)y * w];
        float sum = 0;
        for (int i = -r; i <= r; i++) sum += s[std::clamp(i, 0, w - 1)];
        for (int x = 0; x < w; x++) {
            b[(size_t)y * w + x] = sum * k;
            sum += s[std::min(x + r + 1, w - 1)] - s[std::max(x - r, 0)];
        }
    }
    Plane sum(w, 0.f);
    for (int i = -r; i <= r; i++)
        for (int x = 0; x < w; x++) sum[x] += b[(size_t)std::clamp(i, 0, h - 1) * w + x];
    for (int y = 0; y < h; y++) {
        const float *in = &b[(size_t)std::min(y + r + 1, h - 1) * w], *out = &b[(size_t)std::max(y - r, 0) * w];
        for (int x = 0; x < w; x++) {
            a[(size_t)y * w + x] = sum[x] * k;
            sum[x] += in[x] - out[x];
        }
    }
}

// Lọc nhiễu dọc theo sợi, như bộ lọc xoay theo mép trong bài "Handheld Multi-Frame Super-Resolution" (Google, 2019):
// trung bình năm điểm trên đường đi qua (x, y) theo hướng sợi, nên các sợi cạnh nhau không dính vào nhau.
float glide(const float *s, int w, int x, float c2, float s2) {
    const float len = std::sqrt(c2 * c2 + s2 * s2);
    if (len < .05f) return s[x];
    c2 /= len; s2 /= len;
    const float c = std::sqrt(std::max(.5f * (1 + c2), 0.f)), n = std::copysign(std::sqrt(std::max(.5f * (1 - c2), 0.f)), s2);
    float sum = .28f * s[x];
    for (int i = 1; i <= 2; i++) {
        const float u = i * 1.3f * c, v = i * 1.3f * n, fx = u - std::floor(u), fy = v - std::floor(v);
        const int dx = (int)std::floor(u), dy = (int)std::floor(v);
        auto at = [&](int j, int k) { return s[(ptrdiff_t)k * w + std::clamp(x + j, 0, w - 1)]; };
        // điểm đối xứng qua (x, y) dùng cùng hệ số
        const float a = (at(dx, dy) + at(-dx, -dy)) * (1 - fx) + (at(dx + 1, dy) + at(-dx - 1, -dy)) * fx;
        const float b = (at(dx, dy + 1) + at(-dx, -dy - 1)) * (1 - fx) + (at(dx + 1, dy + 1) + at(-dx - 1, -dy - 1)) * fx;
        sum += (i == 1 ? .23f : .13f) * (a * (1 - fy) + b * fy);
    }
    return sum;
}

struct Shift { int8_t b, r; };
const int PAD = 5;
const float G[4] = {.28f, .22f, .11f, .03f};

// Một dải dòng: chi tiết (điểm ảnh trừ bản nhoè) và mức chi tiết quanh điểm đó.
struct Strip {
    int w, rowsN;
    Plane src, tmp, det, act, line;
    void load(const uint8_t *yp, int ys, int W, int H, int y0, int y1) {
        w = W; rowsN = y1 - y0 + 2 * PAD;
        const size_t n = (size_t)w * rowsN;
        src.resize(n); tmp.resize(n); det.assign(n, 0.f); act.assign(n, 0.f); line.resize(w + 8);
        for (int j = 0; j < rowsN; j++) {
            const uint8_t *s = yp + (size_t)std::clamp(y0 - PAD + j, 0, H - 1) * ys;
            float *d = &src[(size_t)j * w], *t = &tmp[(size_t)j * w];
            for (int x = 0; x < w; x++) d[x] = line[x + 3] = s[x];
            for (int i = 0; i < 3; i++) { line[i] = s[0]; line[w + 3 + i] = s[w - 1]; }
            const float *l = &line[3];
            for (int x = 0; x < w; x++)
                t[x] = G[0] * l[x] + G[1] * (l[x - 1] + l[x + 1]) + G[2] * (l[x - 2] + l[x + 2]) + G[3] * (l[x - 3] + l[x + 3]);
        }
        for (int j = 3; j < rowsN - 3; j++) {
            const float *t = &tmp[(size_t)j * w], *s = &src[(size_t)j * w];
            float *d = &det[(size_t)j * w];
            for (int x = 0; x < w; x++)
                d[x] = s[x] - (G[0] * t[x] + G[1] * (t[x - w] + t[x + w]) + G[2] * (t[x - 2 * w] + t[x + 2 * w]) +
                               G[3] * (t[x - 3 * w] + t[x + 3 * w]));
        }
        for (int j = PAD; j < rowsN - PAD; j++) {
            float *a = &act[(size_t)j * w];
            for (int i = -2; i <= 2; i++) {
                const float *d = &det[(size_t)(j + i) * w];
                for (int x = 0; x < w; x++) a[x] += std::fabs(d[x]);
            }
            float *l = &line[3];
            for (int x = 0; x < w; x++) l[x] = a[x];
            for (int i = 1; i <= 2; i++) { l[-i] = a[0]; l[w - 1 + i] = a[w - 1]; }
            for (int x = 0; x < w; x++) a[x] = (l[x - 2] + l[x - 1] + l[x] + l[x + 1] + l[x + 2]) * .04f;
        }
    }
};
// Nhoè Gauss tách hai chiều, k[0..r] là nửa cửa sổ.
void gauss(const Plane &a, Plane &out, int w, int h, float sigma) {
    const int r = (int)std::ceil(sigma * 2.6f);
    std::vector<float> k(r + 1);
    float sum = 0;
    for (int i = 0; i <= r; i++) sum += (k[i] = std::exp(-.5f * i * i / (sigma * sigma))) * (i ? 2 : 1);
    for (float &x : k) x /= sum;
    Plane t(a.size());
    out.resize(a.size());
    rows(h, [&](int from, int to) {
        std::vector<float> l(w + 2 * r);
        for (int y = from; y < to; y++) {
            const float *s = &a[(size_t)y * w];
            for (int i = 0; i < r; i++) { l[i] = s[0]; l[w + r + i] = s[w - 1]; }
            std::copy_n(s, w, &l[r]);
            float *d = &t[(size_t)y * w];
            const float *c = &l[r];
            for (int x = 0; x < w; x++) d[x] = k[0] * c[x];
            for (int i = 1; i <= r; i++)
                for (int x = 0; x < w; x++) d[x] += k[i] * (c[x - i] + c[x + i]);
        }
    });
    rows(h, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            float *d = &out[(size_t)y * w];
            const float *c = &t[(size_t)y * w];
            for (int x = 0; x < w; x++) d[x] = k[0] * c[x];
            for (int i = 1; i <= r; i++) {
                const float *u = &t[(size_t)std::max(y - i, 0) * w], *v = &t[(size_t)std::min(y + i, h - 1) * w];
                for (int x = 0; x < w; x++) d[x] += k[i] * (u[x] + v[x]);
            }
        }
    });
}

// Cực trị (lớn nhất hoặc nhỏ nhất) trong ô vuông 7x7.
template <class F> void extreme(const Plane &a, Plane &out, int w, int h, F pick) {
    Plane t(a.size());
    out.resize(a.size());
    rows(h, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            const float *s = &a[(size_t)y * w];
            float *d = &t[(size_t)y * w];
            std::copy_n(s, w, d);
            for (int i = 1; i <= 3; i++) {
                for (int x = i; x < w; x++) d[x] = pick(d[x], s[x - i]);
                for (int x = 0; x < w - i; x++) d[x] = pick(d[x], s[x + i]);
            }
        }
    });
    rows(h, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            float *d = &out[(size_t)y * w];
            std::copy_n(&t[(size_t)y * w], w, d);
            for (int i = -3; i <= 3; i++) {
                const float *s = &t[(size_t)std::clamp(y + i, 0, h - 1) * w];
                for (int x = 0; x < w; x++) d[x] = pick(d[x], s[x]);
            }
        }
    });
}

// Độ rộng (10% đến 90%) của các mép thẳng, rõ và đứng riêng; lấy phần tư nét nhất, để ảnh có chủ thể nét
// trên nền mờ không bị coi là mềm. 0 nếu ảnh có quá ít mép để kết luận.
float edges(const Plane &p, int w, int h) {
    std::vector<float> found;
    for (int turn = 0; turn < 2; turn++) {
        const int n = turn ? h : w, lines = turn ? w : h;
        const size_t along = turn ? w : 1, across = turn ? 1 : w;
        std::vector<float> l(n);
        for (int j = 8; j < lines - 8; j += 5) {
            const float *s = &p[(size_t)j * across];
            for (int x = 0; x < n; x++) l[x] = (s[x * along - across] + s[x * along] + s[x * along + across]) / 3;
            for (int x = 20; x < n - 20; x++) {
                const float g = std::fabs(l[x + 1] - l[x - 1]) / 2;
                if (g < 5) continue;
                bool top = true;
                for (int i = -4; i <= 4 && top; i++) top = std::fabs(l[x + i + 1] - l[x + i - 1]) / 2 <= g;
                const float *c = s + x * along;
                if (!top || std::fabs(c[3 * across] - c[-3 * (ptrdiff_t)across]) / 6 > .12f * g) continue;
                float m[2], range[2];
                for (int side = 0; side < 2; side++) {
                    const float *q = &l[side ? x + 10 : x - 16];
                    const auto e = std::minmax_element(q, q + 7);
                    range[side] = *e.second - *e.first;
                    m[side] = 0;
                    for (int i = 0; i < 7; i++) m[side] += q[i] / 7;
                }
                const float d = m[1] - m[0];
                if (std::fabs(d) < 50 || std::max(range[0], range[1]) > .15f * std::fabs(d)) continue;
                auto cross = [&](int dir, float level) {   // đi từ giữa mép ra tới mức level
                    for (int i = 0; i < 16; i++) {
                        const float a = (l[x + dir * i] - m[0]) / d, b = (l[x + dir * (i + 1)] - m[0]) / d;
                        if ((b - level) * dir >= 0) return i + (std::fabs(b - a) > 1e-3f ? std::clamp((level - a) / (b - a), 0.f, 1.f) : 1.f);
                    }
                    return 16.f;
                };
                found.push_back(cross(1, .9f) + cross(-1, .1f));
                x += 4;
            }
        }
    }
    if (found.size() < 80) return 0;
    std::nth_element(found.begin(), found.begin() + found.size() / 4, found.end());
    return found[found.size() / 4];
}

// Làm nét ở tầm rộng gấp vài lần bước làm nét thường, trên bản nửa cỡ, không vượt quá sáng tối có sẵn
// quanh đó. Đây là cỡ chi tiết mắt thấy khi xem cả tấm trên màn hình điện thoại: vân gỗ, lá, gạch, mép đồ
// vật. Ảnh nào cũng được một mức nền (càng nhiễu càng ít), ảnh mềm được thêm. Trả về độ mềm của ảnh.
float recover(uint8_t *yp, int ys, int w, int h, const float *skin, float *width) {
    const int W = w / 2, H = h / 2;
    const size_t N = (size_t)W * H;
    Plane p(N);
    rows(H, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            const uint8_t *s = yp + (size_t)y * 2 * ys, *t = s + ys;
            for (int x = 0; x < W; x++) p[(size_t)y * W + x] = (s[2 * x] + s[2 * x + 1] + t[2 * x] + t[2 * x + 1]) * .25f;
        }
    });
    *width = edges(p, W, H);
    const float soft = step(*width, 1.9f, 3.4f);
    Plane a, b, act(N), low, high;
    gauss(p, a, W, H, 1.2f);
    gauss(p, b, W, H, 3);
    for (size_t k = 0; k < N; k++) act[k] = std::fabs(p[k] - b[k]);
    gauss(act, act, W, H, 2.5f);
    std::vector<float> order;   // nhiễu: mức chi tiết của các mảng trơn nhất
    for (size_t k = 0; k < N; k += 37) if (p[k] > 12 && p[k] < 240) order.push_back(act[k]);
    if (order.size() < 100) return soft;
    std::nth_element(order.begin(), order.begin() + order.size() / 4, order.end());
    const float noise = std::clamp(order[order.size() / 4], .2f, 4.f), lo = 2 * noise + .8f, hi = 5 * noise + 2.2f;
    const float base = .12f * (1 - soft) * (1 - step(noise, 1, 2.6f)), faint = 1.5f * noise + .4f, plain = 3.4f * noise + 1.3f;
    const float room = 1 + 1.5f * soft;     // được vượt sáng tối quanh đó chừng này: nhiều hơn là thành viền
    extreme(p, low, W, H, [](float x, float y) { return std::min(x, y); });
    extreme(p, high, W, H, [](float x, float y) { return std::max(x, y); });
    rows(H, [&](int from, int to) {
        for (int y = from; y < to; y++)
            for (int x = 0; x < W; x++) {
                const size_t k = (size_t)y * W + x;
                const float keep = skin ? 1 - .93f * step(skin[y * 256 / H * 256 + x * 256 / W], .08f, .4f) : 1;
                const float add = keep *
                                  (soft * step(act[k], lo, hi) * (1 - .55f * step(act[k], 9, 22)) * (1.3f * (p[k] - a[k]) + 1.4f * (a[k] - b[k])) +
                                   base * step(act[k], faint, plain) * (1 - .88f * step(act[k], 5, 14)) * (1.5f * (p[k] - a[k]) + 1.5f * (a[k] - b[k])));
                b[k] = std::clamp(p[k] + add, low[k] - room * (1 - step(high[k], 212, 238)), high[k] + room) - p[k];
            }
    });
    rows(H * 2, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            const int j = std::clamp((y - 1) >> 1, 0, H - 2);
            const float g = std::clamp((y - .5f) / 2 - j, 0.f, 1.f), *u = &b[(size_t)j * W], *v = u + W;
            uint8_t *o = yp + (size_t)y * ys;
            for (int x = 0; x < W * 2; x++) {
                const int i = std::clamp((x - 1) >> 1, 0, W - 2);
                const float f = std::clamp((x - .5f) / 2 - i, 0.f, 1.f);
                const float d = (u[i] * (1 - f) + u[i + 1] * f) * (1 - g) + (v[i] * (1 - f) + v[i + 1] * f) * g;
                o[x] = (uint8_t)std::clamp(o[x] + d + .5f, 0.f, 255.f);
            }
        }
    });
    return soft;
}

float linear(float v) { v = std::max(v, 0.f) / 255; return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f); }
float coded(float v) { return 255 * (v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - .055f); }

// Hai lỗi do ống kính, sửa trước mọi bước khác:
// - ánh đèn, cửa sổ hắt vào ống tele phủ một lớp sáng mờ có màu, chỗ đen hoá xám xanh và màu nhạt đi. Lớp
//   đó cộng thẳng vào ánh sáng nên phải trừ trên ánh sáng thật (bỏ gamma), từng kênh màu một;
// - quầng quanh bóng đèn ngả xanh lam gắt: rút bớt màu xanh, độ sáng giữ nguyên.
float tidy(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, int cb) {
    const int q = std::max(2, std::max(w, h) / 400), W = w / q, H = h / q, cr = 1 - cb;
    const size_t N = (size_t)W * H;
    Plane Y(N), lamp(N);
    size_t blue = 0, burnt = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int s = 0;
            const uint8_t *a = yp + (size_t)y * q * ys + x * q, *z = uv + (size_t)(y * q / 2) * uvs + (size_t)(x * q / 2) * 2;
            for (int j = 0; j < q; j += 2) for (int i = 0; i < q; i += 2) s += a[(size_t)j * ys + i];
            const int n = ((q + 1) / 2) * ((q + 1) / 2);
            const float v = Y[(size_t)y * W + x] = (float)s / n;
            blue += v > 80 && z[cb] > 136 && z[cr] < 132;
            burnt += v > 244;
            lamp[(size_t)y * W + x] = v > 244;
        }
    std::vector<float> order(Y);
    auto rank = [&](float f) { auto i = order.begin() + (size_t)(f * (N - 1)); std::nth_element(order.begin(), i, order.end()); return *i; };
    const float low = rank(.003f), high = rank(.97f);
    // Tường trơn hay sương mù cũng không có điểm đen: chỉ sửa khi cảnh có đủ sáng tối.
    const float veil = low > 17 ? .9f * step(low, 18, 30) * (1 - step(low, 58, 80)) * step(high - low, 100, 135) : 0;
    // Bóng đèn chiếm ít chỗ. Cháy sáng nhiều hoặc cảnh nhiều màu xanh là trời, mây: không đụng.
    const float ring = burnt ? (1 - step((float)burnt / N, .03f, .07f)) * (1 - step((float)blue / N, .2f, .35f)) : 0;
    if (veil < .05f && ring < .02f) return 0;
    const int r = std::max(4, std::max(W, H) / 24);
    box(lamp, W, H, r); box(lamp, W, H, r);
    for (float &v : lamp) v = ring * step(v, 0, .012f);
    uint8_t tone[256];
    float rich[256], offB[256] = {}, offT[256] = {};
    for (int i = 0; i < 256; i++) { tone[i] = (uint8_t)i; rich[i] = 1; }
    if (veil >= .05f) {
        // Màu của lớp mờ là màu của những điểm tối nhất: vật đen thật thì không có màu.
        std::vector<int> hb(256), ht(256);
        int n = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                if (Y[(size_t)y * W + x] > low + 2) continue;
                const uint8_t *z = uv + (size_t)(y * q / 2) * uvs + (size_t)(x * q / 2) * 2;
                hb[z[cb]]++; ht[z[cr]]++; n++;
            }
        auto mid = [&](const std::vector<int> &t) { int i = 0; for (int s = 0; i < 255 && (s += t[i]) * 2 < n;) i++; return std::clamp(i - 128.f, -16.f, 16.f) * step(low, 20, 32); };
        const float B = mid(hb), T = mid(ht), dark[3] = {low + 1.402f * T, low - .344f * B - .714f * T, low + 1.772f * B};
        float haze[3], back[256];
        for (int c = 0; c < 3; c++) haze[c] = veil * std::max(linear(dark[c]) - linear(16), 0.f);
        int i = 0;
        for (float t = 0, p = 0, pb = 0, pt = 0, pl = 0; t <= 255; pl = t, t += .25f) {   // xám t bị phủ mờ thành độ sáng l, màu (b, r)
            float v[3];
            for (int c = 0; c < 3; c++) v[c] = coded(linear(t) * (1 - haze[c]) + haze[c]);
            const float l = .299f * v[0] + .587f * v[1] + .114f * v[2], b = (v[2] - l) / 1.772f, r = (v[0] - l) / 1.402f;
            for (; i < 256 && i <= l; i++) {
                const float f = t > 0 ? (i - p) / std::max(l - p, 1e-3f) : 0;
                back[i] = t > 0 ? pl + (t - pl) * f : 0;
                offB[i] = t > 0 ? pb + (b - pb) * f : b; offT[i] = t > 0 ? pt + (r - pt) * f : r;
            }
            p = l; pb = b; pt = r;
        }
        for (; i < 256; i++) back[i] = (float)i;
        for (i = 0; i < 256; i++) {
            tone[i] = (uint8_t)(back[i] + .5f);
            const int a = std::max(i - 2, 0), e = std::min(i + 2, 255);
            rich[i] = back[a] > 0 ? std::clamp((back[e] - back[a]) / (e - a), 1.f, 1.5f) : 1.5f;
        }
    }
    rows(h / 2, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            uint8_t *l = yp + (size_t)y * 2 * ys, *z = uv + (size_t)y * uvs;
            const float v = std::clamp((y * 2 + 1.f) / q - .5f, 0.f, H - 1.001f), g = v - (int)v;
            const float *a = &lamp[(size_t)(int)v * W], *b = a + W;
            for (int x = 0; x + 1 < w; x += 2) {
                const float u = std::clamp((x + 1.f) / q - .5f, 0.f, W - 1.001f), f = u - (int)u;
                const int i = (int)u;
                const float on = (a[i] * (1 - f) + a[i + 1] * f) * (1 - g) + (b[i] * (1 - f) + b[i + 1] * f) * g;
                const float B = z[x + cb] - 128.f - offB[l[x]], T = z[x + cr] - 128.f - offT[l[x]];
                // màu vốn đã đậm thì không cần đậm thêm
                const float k = (1 + (rich[l[x]] - 1) * (1 - step(std::hypot(B, T), 18, 60))) * (B > 0 ? 1 - .62f * on * (1 - step(T, 0, 10)) : 1);
                if (std::fabs(k - 1) < .01f && std::fabs(offB[l[x]]) + std::fabs(offT[l[x]]) < .1f) continue;
                const float n = ((x * 97 + y * 57) & 255) / 256.f;
                z[x + cb] = (uint8_t)std::clamp(128 + B * k + n, 0.f, 255.f);
                z[x + cr] = (uint8_t)std::clamp(128 + T * k + n, 0.f, 255.f);
            }
            if (veil >= .05f)
                for (int j = 0; j < 2; j++, l += ys) for (int x = 0; x < w; x++) l[x] = tone[l[x]];
        }
    });
    return veil;
}

// Lớp mờ của ống 5x không đều: gần cửa sổ, tường sáng dày hơn chỗ khác, nên một mức chung cho cả ảnh lấy theo
// điểm đen nhất thì còn sót. Chia ảnh thành ô, lấy điểm đen của từng ô rồi trừ phần dư, vẫn trên ánh sáng thật.
float clear(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, int cb) {
    const int cell = std::max(w, h) / 16, GW = std::max(2, w / cell), GH = std::max(2, h / cell), cr = 1 - cb;
    const float want = 22, none = 1e3f;
    std::vector<float> low((size_t)GW * GH, none), B((size_t)GW * GH), T((size_t)GW * GH);
    int all[256] = {}, total = 0;
    for (int gy = 0; gy < GH; gy++)
        for (int gx = 0; gx < GW; gx++) {
            int hist[256] = {}, n = 0;
            const int x0 = gx * w / GW & ~1, x1 = (gx + 1) * w / GW & ~1, y0 = gy * h / GH & ~1, y1 = (gy + 1) * h / GH & ~1;
            auto at = [&](int x, int y) { const uint8_t *a = yp + (size_t)y * ys + x; return (a[0] + a[1] + a[ys] + a[ys + 1] + 2) >> 2; };
            for (int y = y0; y < y1; y += 4) for (int x = x0; x < x1; x += 4) { const int v = at(x, y); hist[v]++; all[v]++; n++; }
            total += n;
            int v = 0;
            for (int c = hist[0]; v < 255 && c < n / 50 + 1;) c += hist[++v];
            if (v > 72) continue;   // ô không có gì tối: để ô bên cạnh nói thay
            float b = 0, t = 0; int c = 0;
            for (int y = y0; y < y1; y += 4) for (int x = x0; x < x1; x += 4)
                if (at(x, y) <= v + 2) { const uint8_t *z = uv + (size_t)(y / 2) * uvs + x; b += z[cb] - 128; t += z[cr] - 128; c++; }
            b /= c; t /= c;
            if (std::hypot(b, t) > 13) continue;   // vật có màu, không phải vật đen bị phủ mờ
            const size_t k = (size_t)gy * GW + gx;
            low[k] = (float)v; B[k] = b; T[k] = t;
        }
    auto rank = [&](float f) { int v = 0; for (float c = all[0]; v < 255 && c < f * total;) c += all[++v]; return (float)v; };
    const float room = step(rank(.97f) - rank(.02f), 90, 130);   // cảnh phẳng, sương thật: thôi
    size_t seen = 0;
    for (float v : low) seen += v < none;
    if (room < .05f || seen * 12 < low.size()) return 0;
    // Trong mỗi vùng 3x3 ô lấy điểm đen nhất, rồi lan sang những ô không có gì tối.
    std::vector<float> L(low.size()), b(low.size()), t(low.size()), W(low.size());
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            size_t best = (size_t)y * GW + x;
            for (int j = std::max(y - 1, 0); j <= std::min(y + 1, GH - 1); j++)
                for (int i = std::max(x - 1, 0); i <= std::min(x + 1, GW - 1); i++)
                    if (low[(size_t)j * GW + i] < low[best]) best = (size_t)j * GW + i;
            const size_t k = (size_t)y * GW + x;
            if (low[best] < none) { L[k] = low[best]; b[k] = B[best]; t[k] = T[best]; W[k] = 1; }
        }
    std::vector<float> hz(low.size()), hb(low.size()), ht(low.size());
    float most = 0;
    for (int y = 0; y < GH; y++)
        for (int x = 0; x < GW; x++) {
            float s = 0, l = 0, p = 0, q = 0;
            for (int j = 0; j < GH; j++) for (int i = 0; i < GW; i++) {
                const size_t k = (size_t)j * GW + i;
                const float g = W[k] * (std::exp(-((i - x) * (i - x) + (j - y) * (j - y)) / 3.f) + 1e-6f);
                s += g; l += g * L[k]; p += g * b[k]; q += g * t[k];
            }
            l /= s;
            const float on = .8f * room * step(l, 27, 42) * (1 - .6f * step(l, 58, 72));
            const size_t k = (size_t)y * GW + x;
            hz[k] = on * std::max(linear(l) - linear(want), 0.f); hb[k] = on * p / s; ht[k] = on * q / s;
            most = std::max(most, on);
        }
    if (most < .05f) return 0;
    // Bảng tra: 33 mức mờ, mỗi mức một đường cong. Mức mờ lớn nhất ứng với l = 72.
    const float top = linear(72);
    std::vector<float> table(33 * 257);
    float *tab = table.data();
    for (int m = 0; m < 33; m++) for (int i = 0; i < 257; i++) { const float z = top * m / 32; tab[m * 257 + i] = coded(std::max(linear((float)i) - z, 0.f) / (1 - z)); }
    const float *H = hz.data(), *P = hb.data(), *Q = ht.data();
    rows(h / 2, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            uint8_t *l = yp + (size_t)y * 2 * ys, *z = uv + (size_t)y * uvs;
            const float v = std::clamp((y * 2 + 1.f) * GH / h - .5f, 0.f, GH - 1.001f), g = v - (int)v;
            const size_t r0 = (size_t)(int)v * GW;
            for (int x = 0; x + 1 < w; x += 2) {
                const float u = std::clamp((x + 1.f) * GW / w - .5f, 0.f, GW - 1.001f), f = u - (int)u;
                const size_t k = r0 + (int)u;
                auto get = [&](const float *a) { return (a[k] * (1 - f) + a[k + 1] * f) * (1 - g) + (a[k + GW] * (1 - f) + a[k + GW + 1] * f) * g; };
                const float m = std::min(get(H) / top, 1.f) * 32, e = m - (int)m;
                if (m < .05f) continue;
                const float *c0 = tab + (int)m * 257, *c1 = c0 + (m < 32 ? 257 : 0);
                auto to_ = [&](int i) { return c0[i] * (1 - e) + c1[i] * e; };
                const float n = ((x * 97 + y * 57) & 255) / 256.f;
                const int mean = (l[x] + l[x + 1] + l[x + ys] + l[x + ys + 1] + 2) >> 2;
                for (uint8_t *a : {l + x, l + x + 1, l + x + ys, l + x + ys + 1}) *a = (uint8_t)std::min(to_(*a) + n, 255.f);
                // màu của lớp mờ chỉ lộ ở chỗ tối; phần màu thật đậm lại theo độ dốc của đường cong
                const float off = 1 - step((float)mean, 45, 130);
                const float b0 = z[x + cb] - 128.f - get(P) * off, t0 = z[x + cr] - 128.f - get(Q) * off;
                const int a = std::max(mean - 3, 0), o = std::min(mean + 3, 255);
                const float rich = 1 + (std::clamp((to_(o) - to_(a)) / (o - a), 1.f, 1.35f) - 1) * (1 - step(std::hypot(b0, t0), 18, 50));
                z[x + cb] = (uint8_t)std::clamp(128 + b0 * rich + n, 0.f, 255.f);
                z[x + cr] = (uint8_t)std::clamp(128 + t0 * rich + n, 0.f, 255.f);
            }
        }
    });
    return most;
}
}  // namespace

void EnhanceCpu(const EnhanceJob &job) {
    uint8_t *const yp = job.y, *const uv = job.uv;
    const int ys = job.ys, uvs = job.uvs, w = job.w, h = job.h, q = job.q, W = job.W, H = job.H, cb = job.cb, cr = 1 - cb;
    const float *const c = job.lc, *const keep = job.keep, *const strand = job.strand, *const curve = job.curve, *const night = job.night, *const calm = job.calm, *const calmC = job.calmC;
    const float lo = job.lo, hi = job.hi, power = job.power;
    const Shift *const table = reinterpret_cast<const Shift *>(job.table);
    // Dải nào cũng phải đọc ảnh gốc ở mép dải bên cạnh, nên ghi ra bản riêng rồi mới chép về.
    std::vector<uint8_t> out((size_t)w * h);
    rows(h, [&](int from, int to) {
        Strip s;
        std::vector<float> lc(w), kp(w), st(w), add(w), c2(w), s2(w);
        std::vector<int> xi(w);
        std::vector<float> xf(w);
        for (int x = 0; x < w; x++) {
            const float u = std::clamp((x + .5f) / q - .5f, 0.f, W - 1.001f);
            xi[x] = (int)u; xf[x] = u - (int)u;
        }
        for (int y0 = from; y0 < to; y0 += 64) {
            const int y1 = std::min(y0 + 64, to);
            s.load(yp, ys, w, h, y0, y1);
            for (int y = y0; y < y1; y++) {
                const float v = std::clamp((y + .5f) / q - .5f, 0.f, H - 1.001f), g = v - (int)v;
                const float *c0 = &c[(size_t)(int)v * W], *c1 = c0 + W, *k0 = &keep[(size_t)(int)v * W], *k1 = k0 + W;
                const float *t0 = &strand[(size_t)(int)v * W], *t1 = t0 + W, *d0 = &job.turn[(size_t)(int)v * W * 2], *d1 = d0 + W * 2;
                for (int x = 0; x < w; x++) {
                    const int i = xi[x];
                    const float f = xf[x];
                    lc[x] = (c0[i] * (1 - f) + c0[i + 1] * f) * (1 - g) + (c1[i] * (1 - f) + c1[i + 1] * f) * g;
                    kp[x] = (k0[i] * (1 - f) + k0[i + 1] * f) * (1 - g) + (k1[i] * (1 - f) + k1[i + 1] * f) * g;
                    st[x] = (t0[i] * (1 - f) + t0[i + 1] * f) * (1 - g) + (t1[i] * (1 - f) + t1[i + 1] * f) * g;
                    c2[x] = (d0[2 * i] * (1 - f) + d0[2 * i + 2] * f) * (1 - g) + (d1[2 * i] * (1 - f) + d1[2 * i + 2] * f) * g;
                    s2[x] = (d0[2 * i + 1] * (1 - f) + d0[2 * i + 3] * f) * (1 - g) + (d1[2 * i + 1] * (1 - f) + d1[2 * i + 3] * f) * g;
                }
                const size_t o = (size_t)(y - y0 + PAD) * w;
                const float *S = &s.src[o], *D = &s.det[o], *A = &s.act[o];
                for (int x = 0; x < w; x++) {
                    // Mép vốn đã gắt, vải dệt, hoa văn đậm thì tăng ít, tránh viền và khỏi bị gắt.
                    // Tóc, lông yếu ngang nhiễu nhưng là chi tiết thật: không lọc.
                    const float real = std::max(step(A[x], lo, hi), .8f * st[x]), calmer = calm[(int)S[x]] * (1 - real) * (1 - st[x]);
                    const float gain = power * real * (1 - .75f * step(A[x], 6.5f, 17)) * kp[x] - calmer;
                    // điểm ảnh trừ trung bình chín ô (1 2 1): gần như chỉ còn nét mảnh nhất
                    const int l = std::max(x - 1, 0), e = std::min(x + 1, w - 1);
                    const float near = S[l - w] + S[e - w] + S[l + w] + S[e + w] + 2 * (S[x - w] + S[x + w] + S[l] + S[e]) + 4 * S[x];
                    const float thin = job.fine * real * (1 - .8f * step(A[x], 5, 14)) * kp[x] * kp[x] * (S[x] - near * .0625f);
                    add[x] = std::clamp(D[x] * gain + thin, -14.f, 11.f);
                    const float along = job.grain * st[x];
                    if (along > .02f) add[x] += along * (glide(S, w, x, c2[x], s2[x]) - S[x]);
                }
                uint8_t *O = &out[(size_t)y * w];
                for (int x = 0; x < w; x++) {
                    const int l = std::max(x - 1, 0), e = std::min(x + 1, w - 1);
                    const float mx = std::max({S[l], S[x], S[e], S[x - w], S[x + w]}), mn = std::min({S[l], S[x], S[e], S[x - w], S[x + w]});
                    const float t = std::clamp(S[x] + add[x], mn - 5 * (1 - step(mx, 212, 238)), mx + 4) + lc[x] + curve[(int)S[x]] * kp[x];
                    O[x] = (uint8_t)std::clamp(t + .5f, 0.f, 255.f);
                }
            }
        }
    });
    rows(h, [&](int from, int to) {
        for (int y = from; y < to; y++) std::copy_n(&out[(size_t)y * w], w, yp + (size_t)y * ys);
    });
    std::vector<uint8_t> old((size_t)w * (h / 2));
    for (int y = 0; y < h / 2; y++) std::copy_n(uv + (size_t)y * uvs, w, &old[(size_t)y * w]);
    const int cw = w / 2, ch = h / 2;
    rows(ch, [&](int from, int to) {
        for (int y = from; y < to; y++) {
            uint8_t *z = uv + (size_t)y * uvs;
            const uint8_t *l = yp + (size_t)y * 2 * ys;
            const float *k0 = &keep[(size_t)std::min(y * 2 / q, H - 1) * W];
            for (int i = 0; i < cw; i++) {
                const uint8_t *o = &old[(size_t)y * w];
                const int x = i * 2;
                const float B = o[x + cb], T = o[x + cr], L = l[x];
                float sb = B, st = T, sw = 1;   // trung bình các điểm quanh đó cùng màu, cùng độ sáng
                for (int j = -2; j <= 2; j++)
                    for (int n = -2; n <= 2; n++) {
                        if (!j && !n) continue;
                        const int X = std::clamp(i + n * 2, 0, cw - 1) * 2, V = std::clamp(y + j * 2, 0, ch - 1);
                        const float b = old[(size_t)V * w + X + cb], t = old[(size_t)V * w + X + cr], d = yp[(size_t)V * 2 * ys + X] - L;
                        const float a = 1 / (1 + ((b - B) * (b - B) + (t - T) * (t - T)) * .04f + d * d * .008f);
                        const float k = a * a;
                        sb += b * k; st += t * k; sw += k;
                    }
                const float m = calmC[l[x]], fb = B + (sb / sw - B) * m, ft = T + (st / sw - T) * m;
                const size_t at = (size_t)(int)(fb + .5f) * 256 + (int)(ft + .5f);
                const Shift s = table[at], d = table[at + 65536];
                const float e = night[l[x]], mb = s.b + (d.b - s.b) * e, mr = s.r + (d.r - s.r) * e;
                const float k = k0[std::min(x / q, W - 1)] / 8, n = ((x * 97 + y * 57) & 255) / 256.f;
                z[x + cb] = (uint8_t)std::clamp(fb + mb * k + n, 0.f, 255.f);
                z[x + cr] = (uint8_t)std::clamp(ft + mr * k + n, 0.f, 255.f);
            }
        }
    });
}

float EnhancePass(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, bool crFirst, const float *skin,
                  bool gpuOn, bool *usedGpu, float *softness, bool tele) {
    if (usedGpu) *usedGpu = false;
    if (!yp || !uv || w < 512 || h < 512 || ys < w || uvs < w) return 0;
    float veil = tidy(yp, ys, uv, uvs, w, h, crFirst);
    if (tele) veil = std::max(veil, clear(yp, ys, uv, uvs, w, h, crFirst));
    float width = 0;
    const float soft = recover(yp, ys, w, h, skin, &width);
    if (softness) *softness = soft;
    // Bản thu nhỏ cho tương phản vùng: phần chênh so với nền đã giữ mép.
    const int q = std::max(2, std::max(w, h) / 800), W = w / q, H = h / q;
    const size_t N = (size_t)W * H;
    Plane Y(N), keep(N, 1.f);
    rows(H, [&](int a, int b) {
        for (int y = a; y < b; y++)
            for (int x = 0; x < W; x++) {
                int s = 0;
                for (int j = 0; j < q; j++)
                    for (int i = 0; i < q; i++) s += yp[(size_t)(y * q + j) * ys + x * q + i];
                Y[(size_t)y * W + x] = (float)s / (q * q);
            }
    });
    if (skin) {
        // Chỉ có tay chân, không có mặt: làm nét thêm là chân lông nổi thành đốm, mảng da thành vết loang.
        int face = 0;
        for (int k = 0; k < 256 * 256; k++) face += skin[256 * 256 + k] > .6f;
        const float hold = face > 250 ? .68f : .9f;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) keep[(size_t)y * W + x] = 1 - hold * step(skin[y * 256 / H * 256 + x * 256 / W], .08f, .4f);
        // Mắt, lông mi, lông mày nằm trong vùng da nhưng phải rõ: tối hơn hẳn da quanh nó thì làm nét như thường.
        Plane around(Y);
        box(around, W, H, std::max(4, std::max(W, H) / 50));
        for (size_t k = 0; k < N; k++) keep[k] += (1 - keep[k]) * .8f * step(.8f - Y[k] / std::max(around[k], 1.f), 0, .2f);
        box(keep, W, H, 2);
        // Sát mép da: làm nét, tăng tương phản ở đây là ra viền trắng đen quanh ngón tay, má, như cắt dán.
        Plane rim(N);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) rim[(size_t)y * W + x] = skin[y * 256 / H * 256 + x * 256 / W] > .4f;
        for (int t = 0; t < 2; t++) box(rim, W, H, std::max(3, std::max(W, H) / 90));
        for (size_t k = 0; k < N; k++) keep[k] *= 1 - .9f * step(4 * rim[k] * (1 - rim[k]), .1f, .7f);
    }
    // Độ nhiễu: mức chi tiết của các mảng trơn nhất.
    std::vector<int> hist(400);
    int total = 0;
    {
        Strip s;
        for (int i = 1; i < 10; i++) {
            const int y0 = (int)((int64_t)h * i / 10);
            s.load(yp, ys, w, h, y0, y0 + 2);
            for (int x = 4; x < w - 4; x += 4) {
                const float l = s.src[(size_t)PAD * w + x];
                if (l < 20 || l > 240) continue;
                hist[std::min((int)(s.act[(size_t)PAD * w + x] * 40), 399)]++; total++;
            }
        }
    }
    float noise = .5f;
    for (int i = 0, s = 0; i < 400 && total; i++)
        if ((s += hist[i]) * 4 >= total) { noise = std::clamp((i + .5f) / 40, .15f, 4.f); break; }
    float along = 0;
    Plane turn;
    const Plane strand = Strands(yp, ys, w, h, q, W, H, &along, &turn);
    noise = std::min(noise, std::max(along * 1.0f, .15f));   // khung đầy tóc, lông: mức trên đo nhầm vân thành nhiễu
    const int r = std::max(8, std::max(W, H) / 40);
    Plane m(Y), c(N), a(N), b(N);
    for (size_t k = 0; k < N; k++) c[k] = Y[k] * Y[k];
    box(m, W, H, r); box(c, W, H, r);
    for (size_t k = 0; k < N; k++) {
        const float v = c[k] = std::max(c[k] - m[k] * m[k], 0.f);
        a[k] = v / (v + 225); b[k] = m[k] * (1 - a[k]);
    }
    // Hạt nhiễu còn lại ở cỡ thu nhỏ: tương phản vùng không được làm nó nổi lên thành đốm.
    std::vector<float> plain;
    for (size_t k = 0; k < N; k += 7) if (m[k] > 15 && m[k] < 240) plain.push_back(std::max(c[k], 0.f));
    float grit = 0;
    if (plain.size() > 100) {
        std::nth_element(plain.begin(), plain.begin() + plain.size() / 10, plain.end());
        grit = std::min(std::sqrt(plain[plain.size() / 10]), 1.6f * noise);
    }
    box(a, W, H, r); box(b, W, H, r);
    // Trời đêm phải giữ tối: không nâng sáng chỗ xám hoặc ngả xanh lam, nếu không trời loang sáng quanh đèn.
    const int cb = crFirst;
    Plane sky(N);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint8_t *z = uv + (size_t)std::min(y * q / 2, h / 2 - 1) * uvs + (size_t)(x * q / 2) * 2;
            sky[(size_t)y * W + x] = step(z[cb] - 128.f, -5, 1);
        }
    box(sky, W, H, 2);
    std::vector<float> order(Y);
    std::nth_element(order.begin(), order.begin() + N / 2, order.end());
    const float middle = order[N / 2];
    const float dark = step(105 - middle, 0, 60);   // cảnh càng tối càng nâng
    // Cảnh chênh sáng mạnh (có mảng tối lớn bên cạnh chỗ sáng): nâng cả mảng tối, kể cả người đứng trong đó.
    size_t deep = 0;
    for (float v : Y) deep += v > 8 && v < 55;
    std::nth_element(order.begin(), order.begin() + N * 97 / 100, order.end());
    const float range = step((float)deep / N, .04f, .16f) * step(order[N * 97 / 100], 160, 195);
    // Sát bóng đèn, cửa sổ cháy sáng thì không làm đậm thêm phía tối, nếu không có viền đen quanh đèn.
    Plane lamp(N);
    for (size_t k = 0; k < N; k++) lamp[k] = step(Y[k], 222, 246);
    box(lamp, W, H, r);
    for (size_t k = 0; k < N; k++) {
        const float base = a[k] * Y[k] + b[k], d0 = Y[k] - base, d = d0 * d0 * d0 / (d0 * d0 + 4 * grit * grit + 1e-3f);
        const float lift = 20 * dark * step(base, 10, 45) * (1 - step(base, 80, 170)) * (1 - sky[k]) * keep[k];
        // Vừa trừ lớp mờ ra khỏi chỗ tối thì không nâng nó sáng trở lại.
        const float open = 13 * (1 - veil) * range * step(base, 9, 34) * (1 - step(base, 55, 110)) * (1 - dark * sky[k]);
        // Phía tối của mép đậm lên ít hơn phía sáng, để vật tối trên nền sáng không có quầng.
        const float local = 12 * std::tanh(d * (d < 0 ? .30f * (1 - .85f * step(lamp[k], 0, .08f)) : .45f) / 12);
        c[k] = local * keep[k] + std::max(lift, open);
    }
    const float lo = 2.4f * noise + .6f, hi = 6 * noise + 2;
    // Nét mảnh nhất là thứ ống kính và bước lọc nhiễu làm mất nhiều nhất, nên bù riêng thay vì đẩy chung mọi cỡ:
    // đẩy chung thì mép đồ vật gắt lên trước khi vân kịp rõ. Ảnh đã rất nét hoặc nhiễu thì thôi.
    const float fine = .9f * (1 - step(noise, .8f, 2.2f)) * (width > 0 ? step(width, .8f, 1.5f) : .6f) * (1 - .6f * soft);
    const float power = .9f * (1 - .5f * step(noise, 1, 3)) * (1 - .22f * fine);
    float curve[256];   // cong nhẹ: tối sâu hơn, sáng trong hơn, hai đầu giữ nguyên
    for (int i = 0; i < 256; i++) curve[i] = 3.f * std::sin((i - 110) * 3.14159f / 110) * step((float)i, 8, 60) * (1 - step((float)i, 185, 225));
    // Ảnh xỉn: chỗ sáng nhất còn cách trắng khá xa thì kéo cả dải lên theo tỉ lệ. Phần trên điểm đó nén
    // dần tới 255 nên không cháy thêm; cảnh đêm giữ tối.
    std::nth_element(order.begin(), order.begin() + N * 98 / 100, order.end());
    const float top = order[N * 98 / 100];
    // Màu rực (tường vàng, hoàng hôn) có một kênh sáng hơn hẳn độ sáng chung: kênh đó chạm trần là lệch màu.
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint8_t *z = uv + (size_t)std::min(y * q / 2, h / 2 - 1) * uvs + (size_t)(x * q / 2) * 2;
            const float B = z[cb] - 128.f, T = z[1 - cb] - 128.f;
            order[(size_t)y * W + x] = Y[(size_t)y * W + x] + std::max({1.402f * T, 1.772f * B, -.344f * B - .714f * T, 0.f});
        }
    std::nth_element(order.begin(), order.begin() + N * 95 / 100, order.end());
    const float room = std::min(218 / std::max(top, 1.f), 236 / std::max(order[N * 95 / 100], 1.f));
    const float wake = (std::clamp(room, 1.f, 1.13f) - 1) * step(middle, 38, 85) * step(top, 120, 165) * (skin ? .5f : 1) *
                       (1 - .8f * step(noise, 1, 2.6f));
    for (int i = 0; i < 256; i++)
        curve[i] += wake * (i <= top ? i * step((float)i, 6, 70) : top * (255 - i) / (255 - top));
    // Màu theo sắc: bảng tra (Cb, Cr) -> độ lệch, đơn vị 1/8. Màu gần xám và màu đã rất đậm giữ nguyên.
    // Bảng thứ hai cho chỗ tối: trời đêm nhạt màu vẫn được làm xanh, còn rèm, tường xám thì không.
    std::vector<Shift> table(2 * 256 * 256);
    for (int m = 0; m < 2; m++)
        for (int i = 0; i < 256; i++)
            for (int j = 0; j < 256; j++) {
                const float b = i - 128.f, t = j - 128.f, sat = std::hypot(b, t), hue = std::atan2(t, b) * 57.2958f;
                auto near = [hue](float mid, float half) {
                    return 1 - step(std::fabs(std::remainder(hue - mid, 360.f)), half * .5f, half);
                };
                // Gỗ, tường nâu, be, vàng hồng chỉ đậm lên rất ít: ánh đèn vốn đã làm chúng ngả vàng.
                const float blue = near(-38, 45), green = near(165, 38) * (hue < 0 ? 1 : step(hue, 150, 162)), red = near(114, 24);
                const float warm = near(132, 32);
                const float on = (m ? step(sat, 7 - 2 * blue, 18 - 6 * blue) : step(sat, 7, 18)) * (1 - step(sat, 55, 95));
                const float gain = 1 + on * (.10f - .06f * warm + (m ? .75f : .28f) * blue * (1 - step(sat, 32, 56)) + .12f * green - .03f * red);
                // Chỉ xoay màu lá úa; dưới khoảng 154 độ là vàng nghệ, vàng hồng, be, gỗ, da: xoay là ngả vàng chanh.
                const float leaf = near(158, 24) * step(hue, 154, 164);
                const float turn = on * (3 * blue * step(-37 - hue, -8, 8) + 8 * leaf) / 57.2958f;
                const float cs = std::cos(turn) * gain, sn = std::sin(turn) * gain;
                table[(size_t)m << 16 | i << 8 | j] = {(int8_t)std::clamp(std::lround((b * cs - t * sn - b) * 8), -127l, 127l),
                                                      (int8_t)std::clamp(std::lround((b * sn + t * cs - t) * 8), -127l, 127l)};
            }
    float night[256];
    for (int i = 0; i < 256; i++) night[i] = dark * (1 - step((float)i, 45, 95));
    float calm[256], calmC[256];   // lọc hạt theo độ sáng: chỗ tối nhiều, chỗ sáng gần như không
    for (int i = 0; i < 256; i++) {
        const float d = 1 - step((float)i, 55, 130);
        calm[i] = step(noise, .45f, 1.6f) * (.10f + .60f * d) + .18f * step(noise, 1, 3) * (1 - d);
        calmC[i] = step(noise, .3f, 1.2f) * (.35f + .65f * d);
    }
    const EnhanceJob job{yp, ys, uv, uvs, w, h, cb, q, W, H, c.data(), keep.data(), strand.data(), turn.data(), .85f * step(noise, 1, 3), lo, hi, power, fine, curve, night, calm, calmC, &table[0].b};
    if (gpuOn && EnhanceGpu(job)) {
        if (usedGpu) *usedGpu = true;
    } else {
        EnhanceCpu(job);
    }
    return noise;
}
