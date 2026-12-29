// Lượt xử lý da sau bộ làm đẹp gốc: đều màu, sáng da, giữ texture.
// Ảnh NV12/NV21, sửa tại chỗ. Vùng da tìm theo màu của chính ảnh, không dùng mạng tách người
// (mạng đó bỏ sót tay, chân khi trong ảnh không có mặt).
#include "skin.h"
#include "strand.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace {
// Đo trên ảnh chân dung studio dùng làm mẫu.
const float TARGET_Y = 200;
// Sắc da đích theo độ sáng: trung vị da của mười một ảnh chân dung mẫu, vùng tối và vừa theo
// ảnh máy chụp có da trung tính, ấm nhẹ.
const float TONE_Y[] = {60, 100, 143, 163, 180, 198, 215, 255};
// Da trắng hồng: đỏ gần như nguyên, vàng ít hơn. Khảo sát người dùng ở Thượng Hải chê da ngả vàng
// là "không đủ trắng"; vẫn trong khoảng da tự nhiên (khoảng 52 tới 55 độ trong CIELAB).
const float TONE_B[] = {-12.0f, -15.9f, -17.1f, -17.0f, -15.9f, -14.2f, -11.8f, -3.8f};
const float TONE_R[] = {16.6f, 20.4f, 21.6f, 20.8f, 19.6f, 17.6f, 14.3f, 4.8f};
// Sắc da chân dung Douyin theo độ sáng (CIELAB: đậm 11 tới 17, quanh 48 độ), kiểm lại bằng
// một cặp ảnh trước và sau hậu kỳ của thợ chỉnh ảnh cưới.
constexpr float CLEAR_B[] = {-8.7f, -11.6f, -12.7f, -12.9f, -12.7f, -11.7f, -9.7f, -3.2f};
constexpr float CLEAR_R[] = {12.0f, 16.1f, 18.1f, 18.8f, 18.9f, 17.8f, 14.8f, 4.5f};
float tone(const float *t, float y) {
    int i = 0;
    while (i < 6 && y > TONE_Y[i + 1]) i++;
    return t[i] + (t[i + 1] - t[i]) * std::clamp((y - TONE_Y[i]) / (TONE_Y[i + 1] - TONE_Y[i]), 0.f, 1.f);
}
using Plane = std::vector<float>;

template <class F> void rows(int n, F f) {
    const int k = 4;
    std::vector<std::thread> t;
    for (int i = 1; i < k; i++) t.emplace_back([=] { f(n * i / k, n * (i + 1) / k); });
    f(0, n / k);
    for (auto &x : t) x.join();
}

// Trung bình hộp bán kính r, lặp lại mép.
void box(Plane &a, int w, int h, int r) {
    if (r < 1) return;
    Plane b(a.size());
    const float k = 1.f / (2 * r + 1);
    rows(h, [&, w, r](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            const float *s = &a[(size_t)y * w];
            float *d = &b[(size_t)y * w], sum = 0;
            for (int i = -r; i <= r; i++) sum += s[std::clamp(i, 0, w - 1)];
            for (int x = 0; x < w; x++) {
                d[x] = sum * k;
                sum += s[std::min(x + r + 1, w - 1)] - s[std::max(x - r, 0)];
            }
        }
    });
    rows(w, [&, w, h, r](int x0, int x1) {
        std::vector<float> sum(x1 - x0, 0.f);
        for (int i = -r; i <= r; i++)
            for (int x = x0; x < x1; x++) sum[x - x0] += b[(size_t)std::clamp(i, 0, h - 1) * w + x];
        for (int y = 0; y < h; y++) {
            const float *in = &b[(size_t)std::min(y + r + 1, h - 1) * w];
            const float *out = &b[(size_t)std::max(y - r, 0) * w];
            for (int x = x0; x < x1; x++) {
                a[(size_t)y * w + x] = sum[x - x0] * k;
                sum[x - x0] += in[x] - out[x];
            }
        }
    });
}

// Trung bình chỉ tính trên vùng da, để nền không lem vào da.
Plane smooth(const Plane &a, const Plane &m, int w, int h, int r) {
    Plane n(a.size()), d(m);
    for (size_t i = 0; i < a.size(); i++) n[i] = a[i] * m[i];
    for (int k = 0; k < 2; k++) { box(n, w, h, r); box(d, w, h, r); }
    for (size_t i = 0; i < a.size(); i++) n[i] = d[i] > 1e-3f ? n[i] / d[i] : a[i];
    return n;
}

inline float step(float x, float a, float b) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

// Lấy một lớp 256x256 của mạng về cỡ bản thu nhỏ.
Plane layer(const float *ai, int W, int H) {
    Plane o((size_t)W * H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float u = std::clamp((x + .5f) * 256 / W - .5f, 0.f, 254.99f), v = std::clamp((y + .5f) * 256 / H - .5f, 0.f, 254.99f);
            const float *a = ai + (int)v * 256 + (int)u, g = u - (int)u, h = v - (int)v;
            o[(size_t)y * W + x] = (a[0] * (1 - g) + a[1] * g) * (1 - h) + (a[256] * (1 - g) + a[257] * g) * h;
        }
    return o;
}

// Loang từ k0 qua các điểm ok(), ghi vào run.
template <class F> void flood(uint32_t k0, int W, size_t N, std::vector<uint8_t> &seen, std::vector<uint32_t> &run, F ok) {
    run.assign(1, k0);
    seen[k0] = 1;
    for (size_t i = 0; i < run.size(); i++) {
        const size_t k = run[i], x = k % W;
        auto go = [&](size_t n) { if (!seen[n] && ok(n)) { seen[n] = 1; run.push_back((uint32_t)n); } };
        if (x) go(k - 1);
        if (x + 1 < (size_t)W) go(k + 1);
        if (k >= (size_t)W) go(k - W);
        if (k + W < N) go(k + W);
    }
}

// Mạng quen người có mặt, nên chỉ thấy bàn tay thì hay bỏ sót đầu ngón; để sót là đầu ngón xám cạnh mu tay vàng.
// Đi tiếp từ chỗ chắc là da sang các điểm liền màu, dừng ở mép ngón, và chỉ trong vùng mạng còn ngờ là da.
void reach(Plane &M, const Plane &P, const Plane &Y, Plane B, Plane R, int W, int H) {
    struct Spot { uint32_t k; float y, b, r; int left; };
    box(B, W, H, 1); box(R, W, H, 1);
    const size_t N = M.size();
    std::vector<uint8_t> seen(N);
    std::vector<Spot> run;
    const int most = std::max(W, H) / 6;
    for (size_t k = 0; k < N; k++)
        if (M[k] > .6f && P[k] > .5f) { seen[k] = 1; run.push_back({(uint32_t)k, Y[k], B[k], R[k], most}); }
    for (size_t i = 0; i < run.size(); i++) {
        const Spot s = run[i];
        if (!s.left) continue;
        const int x = s.k % W, y = s.k / W;
        for (int d = 0; d < 4; d++) {
            const int X = x + (d == 0) - (d == 1), V = y + (d == 2) - (d == 3);
            if (X < 0 || V < 0 || X >= W || V >= H) continue;
            const size_t n = (size_t)V * W + X;
            if (seen[n] || P[n] < .05f || Y[n] < 30 || std::fabs(Y[n] - Y[s.k]) > 9 || std::fabs(Y[n] - s.y) > 42 ||
                std::hypot(B[n] - s.b, R[n] - s.r) > 10) continue;
            seen[n] = 1;
            M[n] = std::max(M[n], .95f);
            run.push_back({(uint32_t)n, s.y + .06f * (Y[n] - s.y), s.b + .04f * (B[n] - s.b), s.r + .04f * (R[n] - s.r), s.left - 1});
        }
    }
    // Móng tay, nếp gấp lọt giữa mảng da: lấp cho liền, không thì nửa móng màu này nửa móng màu kia.
    Plane near(M);
    const int r = std::max(2, std::max(W, H) / 110);
    box(near, W, H, r); box(near, W, H, r);
    for (size_t k = 0; k < N; k++) if (P[k] > .05f) M[k] = std::max(M[k], step(near[k], .55f, .75f));
}

// Mép da theo màu thật của điểm ảnh: so với màu da ngay phía trong và màu nền ngay phía ngoài. Mạng tính ở cỡ nhỏ
// nên mép của nó lệch hàng chục điểm ảnh, để vậy là thành dải xám hoặc vệt lem dọc cạnh tay.
void border(Plane &M, const Plane &Y, const Plane &B, const Plane &R, int W, int H) {
    const size_t N = M.size();
    const int r = std::max(4, std::max(W, H) / 70), deep = std::max(2, r / 3);
    Plane in(M), out(N);
    for (size_t k = 0; k < N; k++) in[k] = M[k] > .5f;
    box(in, W, H, deep);
    for (size_t k = 0; k < N; k++) { out[k] = in[k] < .01f; in[k] = in[k] > .97f; }
    Plane wi(in), wo(out);
    for (int t = 0; t < 2; t++) { box(wi, W, H, r); box(wo, W, H, r); }
    const Plane Yi = smooth(Y, in, W, H, r), Bi = smooth(B, in, W, H, r), Ri = smooth(R, in, W, H, r);
    const Plane Yo = smooth(Y, out, W, H, r), Bo = smooth(B, out, W, H, r), Ro = smooth(R, out, W, H, r);
    for (size_t k = 0; k < N; k++) {
        if (wi[k] < .004f || wo[k] < .004f || in[k] > 0) continue;
        // Độ sáng đổi nhiều ngay trên da (khối ngón tay) nên tính nhẹ hơn sắc màu.
        const float dy = .5f * (Yi[k] - Yo[k]), db = 1.4f * (Bi[k] - Bo[k]), dr = 1.4f * (Ri[k] - Ro[k]), far = dy * dy + db * db + dr * dr;
        if (far < 14 * 14) continue;   // da và nền gần giống nhau: để theo mạng
        const float a = (.5f * (Y[k] - Yo[k]) * dy + 1.4f * ((B[k] - Bo[k]) * db + (R[k] - Ro[k]) * dr)) / far;
        const float t = step(far, 14 * 14, 24 * 24);
        M[k] += t * (step(a, .25f, .7f) - M[k]);
    }
}

// Tìm môi: trên từng khuôn mặt, mảng đỏ hồng hơn da mặt lớn và đặc nhất (mắt, cánh mũi, viền tóc
// đều nhỏ hoặc mảnh hơn). Trả về mặt nạ mềm, toàn 0 nếu không chắc.
Plane lips(const Plane &Y, Plane B, Plane R, const Plane &F, int W, int H) {
    const size_t N = Y.size();
    Plane L(N, 0.f), score(N, 0.f);
    box(B, W, H, 1); box(R, W, H, 1);
    std::vector<uint8_t> seen(N), used(N), in(N);
    std::vector<uint32_t> face, run, best;
    for (size_t k0 = 0; k0 < N; k0++) {
        if (seen[k0] || F[k0] < .6f) continue;
        flood((uint32_t)k0, W, N, seen, face, [&](size_t n) { return F[n] >= .6f; });
        if (face.size() < std::max<size_t>(400, N / 600)) continue;
        // Màu quy về cùng độ sáng rồi so với trung vị của chính mặt đó.
        auto norm = [&](const Plane &c, size_t k) { return c[k] / std::max(Y[k], 40.f) * 150; };
        auto mid = [&](std::vector<float> &v) { auto m = v.begin() + v.size() / 2; std::nth_element(v.begin(), m, v.end()); return *m; };
        std::vector<float> v(face.size());
        for (size_t i = 0; i < v.size(); i++) v[i] = norm(R, face[i]);
        const float r0 = mid(v);
        for (size_t i = 0; i < v.size(); i++) v[i] = norm(B, face[i]);
        const float b0 = mid(v);
        int x0 = W, x1 = 0, y0 = H, y1 = 0;
        for (size_t i = 0; i < v.size(); i++) {
            const size_t k = face[i];
            score[k] = v[i] = norm(R, k) - r0 + .6f * (norm(B, k) - b0);
            in[k] = 1;
            x0 = std::min<int>(x0, k % W); x1 = std::max<int>(x1, k % W);
            y0 = std::min<int>(y0, k / W); y1 = std::max<int>(y1, k / W);
        }
        const float c = mid(v);
        for (float &a : v) a = std::fabs(a - c);
        const float need = std::max(6.f, 3.7f * mid(v));
        // Bỏ phần mảnh: chỉ giữ điểm mà quanh nó cũng đỏ.
        const int r = std::clamp((int)std::lround(std::sqrt((double)face.size()) / 60), 1, 4);
        auto deep = [&](size_t k) {
            const int x = k % W, y = k / W;
            if (x < r || y < r || x >= W - r || y >= H - r) return false;
            for (int j = -r; j <= r; j += r)
                for (int i = -r; i <= r; i += r) { const size_t n = k + (long)j * W + i; if (!in[n] || score[n] <= need || Y[n] < 40) return false; }
            return true;
        };
        double top = 0, second = 0;
        for (uint32_t k : face) {
            if (used[k] || !deep(k)) continue;
            flood(k, W, N, used, run, deep);
            double sum = 0;
            for (uint32_t n : run) sum += score[n];
            if (sum > top) { second = top; top = sum; best = run; } else second = std::max(second, sum);
        }
        const double part = top > 0 ? (double)best.size() / face.size() : 0;
        if (part > .003 && part < .12 && top > 1.25 * second) {
            // Nới lại ra tới mép môi; mép mềm theo độ đỏ.
            const int g = 2 * r + 1;
            for (uint32_t k : best)
                for (int j = -g; j <= g; j++)
                    for (int i = -g; i <= g; i++) {
                        const int x = (int)(k % W) + i, y = (int)(k / W) + j;
                        if (x < 0 || y < 0 || x >= W || y >= H || i * i + j * j > g * g) continue;
                        const size_t n = (size_t)y * W + x;
                        if (in[n]) L[n] = step(score[n], .55f * need, 1.3f * need);
                    }
        }
        for (uint32_t k : face) in[k] = 0;
    }
    box(L, W, H, 1);
    return L;
}
// Selfie: mặt chiếm nửa ảnh nên mảng loang (má, mũi đỏ, quầng mắt, viền hàm vàng, cổ khác mặt) to hơn cỡ tính
// theo ảnh, các bước trước bỏ sót. Đo theo cỡ từng khuôn mặt: lấy sắc giữa của mặt đó, theo độ sáng, rồi ép phần
// lệch về mức da thật vẫn có. Mỗi người giữ tông da riêng.
void even(const Plane &M, const Plane &face, const Plane &L, const Plane &Y, const Plane &dY, const Plane &B, const Plane &R, Plane &dB, Plane &dR, int W, int H) {
    struct Face { float x, y, size, b, r, ux, uy, tb, tr, lb, lr; };   // ux, uy: hướng từ giữa mặt xuống môi, (0, 0) là không thấy môi; tb, tr: dời chung; lb, lr: dời môi
    const size_t N = M.size();
    std::vector<Face> all;
    std::vector<uint8_t> seen(N);
    std::vector<uint32_t> run;
    Plane eb(N), er(N);
    for (size_t k = 0; k < N; k++) {
        const float y = Y[k] + dY[k];
        eb[k] = B[k] + dB[k] - tone(TONE_B, y); er[k] = R[k] + dR[k] - tone(TONE_R, y);
    }
    for (size_t k0 = 0; k0 < N; k0++) {
        if (seen[k0] || face[k0] < .6f) continue;
        flood((uint32_t)k0, W, N, seen, run, [&](size_t n) { return face[n] >= .6f; });
        const float size = std::sqrt((float)run.size());
        if (size < 40) continue;
        double x = 0, y = 0, lx = 0, ly = 0, lw = 0;
        std::vector<float> b, r, l, cb, cr;
        for (uint32_t k : run) {
            x += k % W; y += k / W;
            lx += L[k] * (k % W); ly += L[k] * (k / W); lw += L[k];
            if (M[k] > .7f && Y[k] > 40 && Y[k] < 235) { b.push_back(eb[k]); r.push_back(er[k]); l.push_back(Y[k] + dY[k]); cb.push_back(dB[k]); cr.push_back(dR[k]); }
        }
        if (b.size() < run.size() / 4) continue;
        auto mid = [](std::vector<float> &v) { std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        x /= run.size(); y /= run.size();
        float ux = 0, uy = 0;
        if (lw > 20) {
            ux = (float)(lx / lw - x); uy = (float)(ly / lw - y);
            const float n = std::hypot(ux, uy);
            if (n > .12f * size) { ux /= n; uy /= n; } else ux = uy = 0;
        }
        // Chân dung kiểu Douyin (đo trên mười ảnh mẫu): da trong, trắng hồng, ít vàng cam. Dời cả khuôn mặt một
        // phần về đó, không quá vài mức, nên ai da nâu vẫn ra da nâu; má hồng, son không đổi theo.
        const float mb = mid(b), mr = mid(r), at = mid(l), some = .88f * step(at, 70, 135) * (1 - step(at, 225, 245));
        const float gb = tone(CLEAR_B, at) - tone(TONE_B, at) - mb, gr = tone(CLEAR_R, at) - tone(TONE_R, at) - mr;
        // Da được gỡ vàng thì son cũng bị ám y như vậy, phải gỡ theo, không thì son hồng hoá cam.
        const float tb = some * std::clamp(gb, -2.f, 9.f), tr = some * std::clamp(gr, -5.f, 5.f);
        all.push_back({(float)x, (float)y, size, mb, mr, ux, uy, tb, tr,
                       1.15f * std::clamp(mid(cb) + tb, 0.f, 12.f), .5f * std::clamp(mid(cr) + tr, 0.f, 8.f)});
    }
    if (all.empty()) return;
    std::sort(all.begin(), all.end(), [](const Face &a, const Face &b) { return a.size > b.size; });
    if (all.size() > 6) all.resize(6);
    const int fine = std::max(2, (int)(all[0].size / 34));
    const Plane sb = smooth(eb, M, W, H, fine), sr = smooth(er, M, W, H, fine);
    // Trang điểm (má hồng, phấn mắt) nằm đối xứng hai bên mặt, vết loang thì không. Tìm sắc hồng ở phía bên kia
    // trục mũi, lấy chỗ hồng nhất quanh điểm soi gương vì mặt thường hơi nghiêng.
    auto makeup = [&](const Face &f, int x, int y, float own) {
        if (f.ux == 0 && f.uy == 0) return 0.f;
        const float side = (x - f.x) * f.uy - (y - f.y) * f.ux;   // khoảng cách có dấu tới trục
        const float off = step(std::fabs(side), .1f * f.size, .2f * f.size) * (1 - step(std::fabs(side), .75f * f.size, .95f * f.size));
        if (off <= 0) return 0.f;
        const float mx = x - 2 * side * f.uy, my = y + 2 * side * f.ux, d = .09f * f.size;
        float other = 0;
        for (int j = -1; j <= 1; j++)
            for (int i = -1; i <= 1; i++) {
                const int u = (int)(mx + i * d), v = (int)(my + j * d);
                if (u < 0 || v < 0 || u >= W || v >= H) continue;
                const size_t n = (size_t)v * W + u;
                if (M[n] > .5f) other = std::max(other, sr[n] - f.r);
            }
        return off * std::min(own, 1.25f * other);
    };
    rows(H, [&](int from, int to) {
        for (int y = from; y < to; y++)
            for (int x = 0; x < W; x++) {
                const size_t k = (size_t)y * W + x;
                if (M[k] < .02f && L[k] < .02f) continue;
                float w = 1e-12f, b = 0, r = 0, paint = 0, tb = 0, tr = 0, lb = 0, lr = 0;
                for (const Face &f : all) {
                    const float g = std::exp(-((x - f.x) * (x - f.x) + (y - f.y) * (y - f.y)) / (1.3f * f.size * f.size)) + 1e-9f * f.size;
                    w += g; b += g * f.b; r += g * f.r; tb += g * f.tb; tr += g * f.tr; lb += g * f.lb; lr += g * f.lr;
                    if (g > .02f && sr[k] - f.r > 1) paint += g * makeup(f, x, y, sr[k] - f.r);
                }
                b = sb[k] - b / w; r = sr[k] - r / w;
                const float keep = r > 1 ? std::clamp(paint / w / r, 0.f, 1.f) : 0;   // phần hồng là trang điểm
                b *= 1 - keep; r *= 1 - keep;
                const float far = std::hypot(b, r);
                dB[k] += L[k] * lb / w; dR[k] += L[k] * lr / w;
                const float in = M[k] * (1 - step(far, 26, 40)) * step(Y[k], 25, 80) * (1 - step(Y[k], 236, 252));
                dB[k] += in * tb / w; dR[k] += in * tr / w;
                if (far < .5f) continue;
                // Má hồng nhẹ thì chừa nhiều hơn; lệch quá xa là hình vẽ, tóc, đồ vật chứ không phải da.
                const float most = r > 0 && b > -3 ? 5.5f : 3.f, left = most * std::tanh(.62f * far / most);
                const float odd = std::hypot(eb[k] - sb[k], er[k] - sr[k]);   // mắt, mép môi khác hẳn da quanh nó
                const float go = M[k] * (1 - left / far) * (1 - step(far, 26, 40)) * (1 - step(odd, 7, 15)) * step(Y[k], 25, 55) * (1 - step(Y[k], 232, 250));
                dB[k] -= go * b; dR[k] -= go * r;
            }
    });
}
// Phần da khuất sáng hay bị bỏ sót giữa chừng, để lại mảng nâu mép cứng ngay chỗ sáng chuyển sang tối. Từ chỗ chắc
// là da lan dần ra: bóng đổ chuyển từ từ thì đi qua được, gặp mép thật (tường, váy, tóc) thì dừng.
void spread(Plane &M, const Plane &P, const Plane &Y, const Plane &B, const Plane &R, int W, int H) {
    const size_t N = M.size();
    const int s = std::max(W, H);
    const float reach = s / 14.f;
    Plane y(Y), b(B), c(R), sure(N), cost(N);
    box(y, W, H, 1); box(b, W, H, 1); box(c, W, H, 1);
    for (size_t k = 0; k < N; k++) { sure[k] = step(M[k], .75f, .95f); cost[k] = M[k] > .75f ? 0 : 9; }
    Plane wide(P);
    box(wide, W, H, s / 26);
    const Plane ys = smooth(Y, sure, W, H, s / 30), bs = smooth(B, sure, W, H, s / 30), cs = smooth(R, sure, W, H, s / 30);
    // Mỗi bước đi tốn theo quãng đường, và tốn nhiều khi sáng hoặc màu đổi gấp.
    auto go = [&](size_t k, size_t n) {
        const float z = 150 / std::clamp(y[k], 40.f, 200.f);
        const float edge = std::max(0.f, std::fabs(y[k] - y[n]) * z - 2.2f) * .07f + std::max(0.f, (std::fabs(b[k] - b[n]) + std::fabs(c[k] - c[n])) * z - 1.4f) * .16f;
        // Chỗ mạng nói chắc không phải da thì chỉ lan được một quãng ngắn, mép mờ cũng chặn.
        const float out = 1 - std::max(step(P[k], .1f, .42f), step(wide[k], .42f, .62f));
        cost[k] = std::min(cost[k], cost[n] + (1 + 7 * out) / reach + (1 + 3 * out) * edge);
    };
    for (int turn = 0; turn < 2; turn++) {
        for (int v = 0; v < H; v++) for (int u = 0; u < W; u++) { const size_t k = (size_t)v * W + u; if (u) go(k, k - 1); if (v) go(k, k - W); }
        for (int v = H - 1; v >= 0; v--) for (int u = W - 1; u >= 0; u--) { const size_t k = (size_t)v * W + u; if (u < W - 1) go(k, k + 1); if (v < H - 1) go(k, k + W); }
    }
    for (size_t k = 0; k < N; k++) {
        if (cost[k] >= 1 || M[k] >= 1) continue;
        // Vẫn phải cùng sắc với da quanh đó; nhạt màu hơn hẳn là vật khác.
        const float full = std::max(std::hypot(bs[k], cs[k]), 1.f), dim = std::min(Y[k] / std::max(ys[k], 1.f), 1.f);
        const float along = (B[k] * bs[k] + R[k] * cs[k]) / full, side = (B[k] * cs[k] - R[k] * bs[k]) / full;
        M[k] = std::max(M[k], (1 - step(cost[k], .45f, 1)) * step(along / (full * dim), .5f, .7f) * (1 - step(std::fabs(side), 5, 9)) * step(dim, .3f, .5f));
    }
    // Lỗ thủng nhỏ nằm lọt giữa da mà vẫn cùng sắc da thì lấp luôn.
    std::vector<uint8_t> seen(N), like(N);
    for (size_t k = 0; k < N; k++) {
        const float full = std::max(std::hypot(bs[k], cs[k]), 1.f), z = Y[k] / std::max(ys[k], 1.f);
        const float along = (B[k] * bs[k] + R[k] * cs[k]) / full, side = (B[k] * cs[k] - R[k] * bs[k]) / full;
        like[k] = M[k] < .85f && z > .45f && z < 1.12f && along > .6f * full * std::min(z, 1.f) && std::fabs(side) < 7;
    }
    std::vector<uint32_t> run;
    Plane fill(N);
    for (size_t k0 = 0; k0 < N; k0++) {
        if (seen[k0] || !like[k0]) continue;
        flood((uint32_t)k0, W, N, seen, run, [&](size_t n) { return like[n] != 0; });
        if (run.size() > N / 50) continue;
        size_t skin = 0, other = 0;
        for (uint32_t k : run) {
            const int u = k % W, v = k / W;
            auto look = [&](bool in, size_t n) { if (in && !like[n]) (M[n] >= .85f ? skin : other)++; };
            look(u > 0, k - 1); look(u < W - 1, k + 1); look(v > 0, k - W); look(v < H - 1, k + W);
        }
        if (skin > 3 * other) for (uint32_t k : run) fill[k] = 1;
    }
    box(fill, W, H, 2);
    for (size_t k = 0; k < N; k++) M[k] = std::max(M[k], step(fill[k], .15f, .6f));
}
}  // namespace

float SkinPass(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, bool crFirst, float level,
               const float *ai, bool person) {
    // Mức giữa thanh trượt: vân da còn khoảng 64%, khối sáng tối giữ gần nguyên, gần như không nâng
    // sáng (đo từ ảnh máy chụp có da tự nhiên). Kéo hết thanh thì mịn và sáng hơn.
    level = std::clamp(level, 0.f, 1.f);
    const float strength = 1;
    // Tay chân: chân lông, lỗ chân lông bị làm nét thành đốm lem nhem, mắt thường không thấy vậy. Dịu hơn da mặt;
    // sợi lông thật chạy cùng hướng thì bản đồ sợi giữ.
    float soften = person ? .02f + .2f * level : .18f + .36f * level;   // mặt: vân, lỗ chân lông phải còn; áp hai lần ở dưới
    const float dots = person ? 1 : .75f, held = person ? 1 : .85f;
    if (!yp || !uv || w < 256 || h < 256 || ys < w || uvs < w) return 0;
    const int q = std::max(2, std::max(w, h) / 1000 & ~1), W = w / q, H = h / q;   // bản thu nhỏ
    const size_t N = (size_t)W * H;
    const int cb = crFirst, cr = !crFirst;
    Plane Y(N), B(N), R(N), M(N);
    rows(H, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++)
            for (int x = 0; x < W; x++) {
                int a = 0, b = 0, c = 0;
                for (int j = 0; j < q; j++)
                    for (int i = 0; i < q; i++) a += yp[(size_t)(y * q + j) * ys + x * q + i];
                for (int j = 0; j < q / 2; j++)
                    for (int i = 0; i < q / 2; i++) {
                        const uint8_t *p = uv + (size_t)(y * q / 2 + j) * uvs + (size_t)(x * q / 2 + i) * 2;
                        b += p[cb]; c += p[cr];
                    }
                const size_t k = (size_t)y * W + x;
                Y[k] = (float)a / (q * q); B[k] = b * 4.f / (q * q) - 128; R[k] = c * 4.f / (q * q) - 128;
            }
    });
    // Lần 1: dải màu da chung cho mọi tông da. Sắc độ gần như không đổi theo độ sáng da.
    double sl = 0, sw = 0, sb = 0, sr = 0, sbb = 0, srr = 0, sbr = 0;
    for (size_t k = 0; k < N; k++) {
        const float hue = std::atan2(R[k], -B[k]), sat = std::hypot(R[k], B[k]);
        M[k] = step(hue, .35f, .6f) * (1 - step(hue, 1.35f, 1.6f)) * step(sat, 7, 13) *
               (1 - step(sat, 52, 66)) * step(Y[k], 18, 40) * (1 - step(Y[k], 236, 250));
    }
    // Mạng tách da cho biết đâu là da; màu da của ảnh lấy ngay tại đó. Không có mạng, hoặc mạng
    // không thấy ai, thì lấy cụm màu đông nhất trong dải màu da.
    Plane seed(N, 1.f), P(N);
    double found = 0;
    if (ai) {
        P = layer(ai, W, H);
        for (size_t k = 0; k < N; k++) found += P[k] > .75f && M[k] > .6f;
    }
    const bool face = found > N * .0012;
    if (face)
        for (size_t k = 0; k < N; k++) seed[k] = P[k] > .75f;
    std::vector<float> hist(128 * 128);
    for (size_t k = 0; k < N; k++)
        if (M[k] > .6f && seed[k] > 0) hist[(size_t)std::clamp((int)R[k] + 32, 0, 127) * 128 + std::clamp((int)B[k] + 96, 0, 127)] += M[k];
    box(hist, 128, 128, 2);
    const size_t top = std::max_element(hist.begin(), hist.end()) - hist.begin();
    const float pb = (float)(top % 128) - 95.5f, pr = (float)(top / 128) - 31.5f;
    for (size_t k = 0; k < N; k++) {
        if (std::hypot(B[k] - pb, R[k] - pr) > 11) seed[k] = 0;
        const float g = M[k] > .6f ? M[k] * seed[k] : 0;
        sw += g; sl += g * Y[k]; sb += g * B[k]; sr += g * R[k];
    }
    if (sw < (face ? 60 : N * .004)) return 0;
    const double mb = sb / sw, mr = sr / sw, ml = sl / sw;
    // Màu da đậm nhạt theo độ sáng; so với màu da đã đổi theo cùng tỉ lệ.
    auto fade = [ml](float y) { return std::clamp(y / ml, .4, 1.3); };
    for (size_t k = 0; k < N; k++) {
        const float g = M[k] > .6f ? M[k] * seed[k] : 0;
        const double e = fade(Y[k]), b = B[k] - mb * e, r = R[k] - mr * e;
        sbb += g * b * b; srr += g * r * r; sbr += g * b * r;
    }
    // Lần 2: chỉ giữ màu gần với da của ảnh này; bỏ gỗ, đồ hồng, bìa giấy.
    const double vb = std::clamp(sbb / sw, 7., 40.) + 2, vr = std::clamp(srr / sw, 7., 40.) + 2;
    Plane loose(M);
    const double lim = .9 * std::sqrt(vb * vr), c = std::clamp(sbr / sw, -lim, lim), det = vb * vr - c * c;
    Plane V(Y), V2(N);
    box(V, W, H, 2);
    for (size_t k = 0; k < N; k++) V2[k] = (Y[k] - V[k]) * (Y[k] - V[k]);
    box(V2, W, H, 4);
    double area = 0;
    std::vector<uint8_t> core(N);
    Plane dist(N);
    for (size_t k = 0; k < N; k++) {
        const double e = fade(Y[k]), b = B[k] - mb * e, r = R[k] - mr * e, d = (b * b * vr + r * r * vb - 2 * b * r * c) / det;
        dist[k] = (float)d;
        // Bề mặt nhiều hoa văn (vải, tóc, thảm) không phải da.
        M[k] *= (float)(1 - step((float)d, 8, 16)) * (1 - step(std::sqrt(std::max(V2[k], 0.f)), 9, 18));
        core[k] = d < 3.5 && M[k] > .5f;
    }
    // Da thật khớp màu đặc cả mảng; đồ vật gần giống màu da chỉ khớp lác đác, bỏ nguyên mảng.
    std::vector<uint8_t> seen(N);
    std::vector<uint32_t> run;
    for (size_t k0 = 0; k0 < N; k0++) {
        if (seen[k0] || M[k0] < .12f) continue;
        flood((uint32_t)k0, W, N, seen, run, [&](size_t n) { return M[n] >= .12f; });
        size_t good = 0;
        double sure = 0;
        for (uint32_t k : run) { good += core[k]; sure += P[k]; }
        if (run.size() < N / 5000 || good < run.size() * .45 || (face && sure < run.size() * .22))
            for (uint32_t k : run) M[k] = 0;
    }
    Plane near(N), any(N);
    for (size_t k = 0; k < N; k++) { near[k] = core[k]; any[k] = M[k] >= .12f; }
    box(near, W, H, std::max(W, H) / 60); box(any, W, H, std::max(W, H) / 60);
    for (size_t k = 0; k < N; k++) {
        M[k] *= step(near[k] / std::max(any[k], .02f), .2f, .5f);
        area += M[k];
    }
    Plane far(N, 14.f);   // mạng càng chắc thì cho màu lệch càng nhiều: da dưới ánh sáng xanh
    if (face)
        for (size_t k = 0; k < N; k++) far[k] = (person ? 18 : 14) + 30 * step(P[k], person ? .75f : .85f, person ? .95f : .97f);
    // Chỗ mạng chắc là da thì tin mạng, trừ màu quá khác (mắt, môi, hoa cài).
    if (face)
        for (size_t k = 0; k < N; k++) {
            // Mạng tính ở cỡ nhỏ nên hay lem ra tường sát tay: chỗ gần như không màu thì phải rất chắc mới nhận.
            const float tint = std::hypot(B[k], R[k]) / (float)(std::hypot(mb, mr) * fade(Y[k]));
            const float sure = std::max(step(tint, .18f, .38f), step(P[k], .88f, .97f));
            M[k] = std::max(M[k], sure * step(P[k], person ? .3f : .45f, person ? .6f : .8f) * (1 - step(dist[k], far[k], 2.4f * far[k])) * step(Y[k], 18, 40));
        }
    // Thấy rõ mặt người thì vùng mạng không nhận là da chắc chắn không phải da: tường nâu,
    // áo màu da, bàn gỗ.
    Plane allow;
    if (person) {
        allow = P;
        box(allow, W, H, std::max(2, std::max(W, H) / 160));
        for (float &v : allow) v = step(v, .08f, .35f);
        for (size_t k = 0; k < N; k++) M[k] *= allow[k];
    }
    // Chỗ mạng lưỡng lự nằm giữa mảng da (mu bàn tay lạnh màu trước áo trắng) thì theo xung quanh,
    // miễn là vẫn còn sắc da.
    if (person) {
        Plane wide(P);
        box(wide, W, H, std::max(W, H) / 22);
        for (size_t k = 0; k < N; k++) {
            const float hue = std::atan2(R[k], -B[k]), sat = std::hypot(R[k], B[k]) * 160 / std::max(Y[k], 60.f);
            M[k] = std::max(M[k], step(wide[k], .22f, .45f) * step(P[k], .06f, .2f) * step(sat, 5 + 3 * step(Y[k], 150, 200), 9 + 4 * step(Y[k], 150, 200)) * step(hue, .25f, .6f) *
                                      (1 - step(hue, 1.5f, 1.8f)) * (1 - step(dist[k], 24, 55)) * step(Y[k], 18, 40));
        }
    }
    area = 0;
    for (float m : M) area += m;
    area /= N;
    // Tóc nâu, tóc nhuộm trùng màu da: mảng nhiều sợi mà mạng không chắc là da thì không phải da.
    const Plane hair = Strands(yp, ys, w, h, q, W, H);
    if (ai)
        for (size_t k = 0; k < N; k++) M[k] *= 1 - hair[k] * (1 - step(P[k], .75f, .95f));
    // Đốm nằm lọt giữa mảng da (lông tay, vùng hơi khác màu) cũng là da.
    Plane full(M);
    if (face)
        for (size_t k = 0; k < N; k++) loose[k] *= (1 - step(dist[k], far[k], 2.4f * far[k])) * (person ? allow[k] : 1);
    box(full, W, H, std::max(W, H) / 40);
    for (size_t k = 0; k < N; k++) M[k] = std::max(M[k], loose[k] * step(full[k], .5f, .75f));
    if (face && !person) reach(M, P, Y, B, R, W, H);
    if (area < (face ? .0005 : .003)) return 0;
    const Plane P0 = ai ? layer(ai + 256 * 256, W, H) : Plane(N, 0.f);   // da mặt
    const Plane P0body = person ? P : Plane();   // P được dùng lại ở dưới
    // Mặt nạ mềm, bám mép theo ảnh sáng (guided filter).
    {
        const int r = 4;
        const float eps = 30;
        Plane I(Y), P(M), II(N), IP(N);   // P che P của mạng, từ đây không cần nữa
        for (size_t k = 0; k < N; k++) { II[k] = Y[k] * Y[k]; IP[k] = Y[k] * M[k]; }
        box(I, W, H, r); box(P, W, H, r); box(II, W, H, r); box(IP, W, H, r);
        for (size_t k = 0; k < N; k++) {
            const float a = (IP[k] - I[k] * P[k]) / (II[k] - I[k] * I[k] + eps), b = P[k] - a * I[k];
            IP[k] = a; II[k] = b;
        }
        box(IP, W, H, r); box(II, W, H, r);
        for (size_t k = 0; k < N; k++) M[k] = std::clamp(IP[k] * Y[k] + II[k], 0.f, 1.f) * step(M[k] + P[k], .15f, .7f);
    }
    const int s = std::max(W, H);
    if (!person && ai) border(M, Y, B, R, W, H);
    if (person) {
        // Chỗ mạng không nhận là da mà màu kéo vào (tường qua kẽ tóc, cổ áo kem sát vai): phải giống hẳn mảng da
        // chắc chắn ngay cạnh nó mới giữ, không thì thành viền sáng.
        Plane sure(N);
        for (size_t k = 0; k < N; k++) sure[k] = step(P0body[k], .8f, .95f);
        const int r = std::max(3, s / 45);
        const Plane y = smooth(Y, sure, W, H, r), b = smooth(B, sure, W, H, r), c = smooth(R, sure, W, H, r);
        box(sure, W, H, r);
        for (size_t k = 0; k < N; k++) {
            const float doubt = 1 - step(P0body[k], .35f, .7f);
            if (doubt <= 0 || M[k] <= 0) continue;
            // Da khuất sáng thì tối hơn, đậm màu hơn mà cùng sắc: vẫn là da. Nhạt màu hơn, sáng hơn, khác sắc mới là
            // tường, vải.
            const float full = std::max(std::hypot(b[k], c[k]), 1.f), u = b[k] / full, v = c[k] / full, z = 150 / std::max(y[k], 50.f);
            const float along = B[k] * u + R[k] * v - full * std::min(Y[k] / std::max(y[k], 1.f), 1.f), side = B[k] * v - R[k] * u;
            const float shade = step(along, -1.5f, 1.5f) * step(y[k] - Y[k], -4, 6);   // vừa tối hơn vừa đậm hơn: da khuất sáng, hắt đỏ
            const float far = z * (1 - .65f * shade) * (std::hypot(along > 0 ? .3f * along : along, side) + (Y[k] > y[k] ? .22f : .05f) * std::fabs(Y[k] - y[k]));
            M[k] *= 1 - doubt * std::max(step(far, 4, 9), 1 - step(sure[k], .01f, .05f));   // quanh đó không có da thì cũng bỏ
        }
    }
    if (person) spread(M, P0body, Y, B, R, W, H);
    // Vân da còn lại sau bộ làm đẹp gốc và lọc nhiễu, và độ chênh sáng tối của khối mặt. Da đã phẳng
    // như sáp thì không làm mịn nữa mà trả lại vân nhẹ; mặt đã bẹt thì làm khối rõ hơn thay vì dịu đi.
    float thin = 0, grain = 0, flat = 0;
    if (person) {
        std::vector<int> fine(256), tall(256);
        int nf = 0, nt = 0;
        double size = 0;
        for (int y = 1; y < H - 1; y++)
            for (int x = 1; x < W - 1; x++) {
                const size_t k = (size_t)y * W + x;
                size += P0[k] > .6f;
                if (M[k] < .9f || Y[k] < 60 || Y[k] > 225) continue;
                const uint8_t *a = yp + (size_t)(y * q + q / 2) * ys + x * q + q / 2;
                // Hiệu bậc hai: mảng chuyển sáng tối đều không tính là vân.
                fine[std::min(std::abs(4 * a[0] - a[-2] - a[2] - a[-2 * (ptrdiff_t)ys] - a[2 * (ptrdiff_t)ys]), 255)]++; nf++;
            }
        auto part = [](const std::vector<int> &t, int n, float f) { int i = 0; for (float s = 0; i < 255 && (s += t[i]) < n * f;) i++; return (float)i; };
        if (nf > 200) {
            const float big = step((float)std::sqrt(size) * q, 180, 520);   // mặt nhỏ thì vân chỉ là nhiễu
            const float left = part(fine, nf, .5f);
            thin = 1 - step(left, 4, 11);
            grain = thin * big * (1 - step(level, .5f, 1));
        }
        const Plane form = smooth(Y, M, W, H, s / 60);
        for (size_t k = 0; k < N; k++)
            if (M[k] > .8f && P0[k] > .5f) { tall[std::clamp((int)form[k], 0, 255)]++; nt++; }
        if (nt > 200) flat = 1 - step(part(tall, nt, .95f) - part(tall, nt, .12f), 30, 56);
        soften *= 1 - .9f * thin;
    }
    // Môi tách riêng khỏi da: không làm đều, không làm mịn, màu không lem sang da quanh miệng.
    const Plane L = ai ? lips(Y, B, R, layer(ai + 256 * 256, W, H), W, H) : Plane(N, 0.f);
    if (ai)
        for (size_t k = 0; k < N; k++) M[k] *= 1 - L[k];
    // Vân da cỡ vài điểm ảnh: ảnh mẫu chỉ còn khoảng một phần ba so với ảnh máy chụp.
    const Plane yFine = smooth(Y, M, W, H, std::max(1, s / 250));
    const Plane yMid = smooth(Y, M, W, H, std::max(1, s / 160)), yLow = smooth(Y, M, W, H, s / 28);
    const Plane yWide = person ? yLow : smooth(Y, M, W, H, s / 16);   // tay chân: mảng loang to hơn trên mặt
    const Plane bLow = smooth(B, M, W, H, s / 14), rLow = smooth(R, M, W, H, s / 14);
    const Plane bMid = smooth(B, M, W, H, std::max(1, s / 250)), rMid = smooth(R, M, W, H, std::max(1, s / 250));
    // Da nhận hai nguồn sáng khác màu (cửa kính xanh một phía, đèn một phía): dời cả mảng như nhau thì chỗ
    // vàng chỗ xám. Đo phần da thiếu ấm ở từng nơi; thiếu nhiều và không đều thì kéo từng nơi về sắc da.
    const Plane bLoc = smooth(B, M, W, H, s / 40), rLoc = smooth(R, M, W, H, s / 40);
    auto lack = [&](size_t k) { return .6f * (tone(TONE_R, yLow[k]) - rLoc[k]) + .4f * (bLoc[k] - tone(TONE_B, yLow[k])); };
    float mixed = 0;
    {
        std::vector<float> v;
        for (size_t k = 0; k < N; k += 3) if (M[k] > .7f && Y[k] > 40) v.push_back(lack(k));
        if (v.size() > 100) {
            auto at = [&](float f) { auto i = v.begin() + (size_t)(v.size() * f); std::nth_element(v.begin(), i, v.end()); return *i; };
            const float lo = at(.1f), hi = at(.9f);
            mixed = step(hi - lo, 4, 9) * step(hi, 9, 16);
        }
    }
    // Kiểu ảnh đích: da sáng hồng, chuyển sáng tối mềm. Kéo một phần về đích theo độ sáng của
    // chính ảnh; không đưa mọi tông da về cùng một màu.
    double yw = 0, ys0 = 0, bs0 = 0, rs0 = 0;
    for (size_t k = 0; k < N; k++) { yw += M[k]; ys0 += M[k] * yLow[k]; bs0 += M[k] * bLow[k]; rs0 += M[k] * rLow[k]; }
    if (yw < 1) return 0;   // môi, mép lọc hết da: không còn gì để đo
    const float mean = (float)(ys0 / yw);
    // Ngược sáng: người tối hơn cảnh thì kéo da lên khoảng 155 như các máy chụp người tốt. Ảnh
    // vốn tối đều (đêm, chủ ý) thì không đụng.
    size_t light[256] = {}, over = 0;
    for (float v : Y) light[std::clamp((int)v, 0, 255)]++;
    int high = 255;
    while (high > 0 && (over += light[high]) < N / 8) high--;
    const float back = step((float)high - mean, 25, 70);
    // Đo sáng theo mặt, không theo cả tay, vai: mặt tối là lý do ảnh người bị chê nhiều nhất. Ảnh đêm
    // thì mức đích thấp hơn để còn không khí đêm.
    float faceY = 0, need = 0;
    if (person) {
        size_t bright[256] = {}, n = 0, c = 0;
        for (size_t k = 0; k < N; k++)
            if (P0[k] > .5f && M[k] > .5f) { bright[std::clamp((int)yLow[k], 0, 255)]++; n++; }
        if (n > 60) {
            int i = 0;
            while (i < 255 && (c += bright[i]) * 2 < n) i++;
            faceY = (float)i;
            need = std::clamp((194 - 28 * (1 - step((float)high, 70, 150)) - faceY) * (.82f + .08f * back), 0.f, 50 + 14 * back);
        }
    }
    // Ảnh tối: nhiễu đã bị máy miết thành vệt như nét cọ, nâng sáng lên là lộ ra. Càng nâng nhiều thì càng phải xoá vệt
    // (cả vệt màu) rồi rắc hạt mịn đều thay vào, như ảnh chụp đêm thật.
    const float murk = person ? step(need / std::max(faceY, 30.f), .2f, .6f) * (1 - step(faceY, 74, 120)) : 0;
    const float keepHair = held * (1 - .55f * murk), big0 = 5 + 9 * murk, big1 = 12 + 18 * murk;   // vệt nhiễu tối không phải sợi lông
    soften += (.62f - soften) * murk;
    const float extra = std::clamp((TARGET_Y - mean) * .24f * level, 0.f, 18 * level);
    const float glow = faceY > 0 ? std::max(need, extra) : std::clamp((155 - mean) * .6f, 0.f, 22.f) * back + extra;
    // Cảnh quanh người sáng theo một phần, để mặt không như dán vào ảnh; chỗ đen và chỗ sáng giữ nguyên.
    float around[256];
    for (int i = 0; i < 256; i++) around[i] = .4f * need * step((float)i, 12, 95) * (1 - step((float)i, 120, 215));
    // Phần lớn việc chỉnh màu là dời cả mảng da như nhau, nhờ vậy má hồng và khối mặt còn nguyên.
    const float bGap = tone(TONE_B, mean + glow) - (float)(bs0 / yw), rGap = tone(TONE_R, mean + glow) - (float)(rs0 / yw);
    const float bAll = bGap < 0 ? bGap * .5f : bGap;  // da vốn trắng lạnh thì chỉ ấm lên một nửa, không ép vàng
    const float rAll = rGap < 0 ? rGap * .6f : bGap < 0 ? rGap * .15f : rGap;   // da ửng đỏ thì dịu bớt, không xoá hẳn
    // Da lệch hẳn màu (đèn vàng, đèn xanh) thì kéo mạnh hơn da chỉ hơi khác.
    // Đèn huỳnh quang làm da mất đỏ, ngả xanh vàng: khó coi nhất nên kéo mạnh hơn nữa.
    // Nhận ra bằng góc sắc của da lệch về vàng xanh trong khi thiếu đỏ; da nâu, da ngăm tự nhiên không dính.
    const float mb1 = (float)(bs0 / yw), mr1 = (float)(rs0 / yw);
    const float green = step(rGap, 1, 4) * step((std::atan2(-mb1, mr1) - std::atan2(-(mb1 + bGap), mr1 + rGap)) * 57.3f, 5, 13);
    // Đèn ám cả khung chứ không riêng da: cảnh quanh người cũng được trả lại một phần sắc đỏ.
    const float castR = person ? green * std::clamp(.5f * rGap, 0.f, 5.f) : 0, castB = person ? green * std::clamp(.3f * bGap, -1.f, 3.f) : 0;
    const float pull = .45f + .25f * step(std::hypot(bGap, rGap), 5, 12) + .28f * green;
    const float open = .16f + .42f * step(glow, 10, 35);   // nâng nhiều thì phần tối của mặt cũng phải sáng theo
    const Plane yLip = smooth(Y, L, W, H, std::max(1, s / 70)), bLip = smooth(B, L, W, H, std::max(1, s / 40)), rLip = smooth(R, L, W, H, std::max(1, s / 40));
    Plane dY(N), dB(N), dR(N);
    for (size_t k = 0; k < N; k++) {
        // Nâng sáng theo tỉ lệ: lông mày, mắt, sợi tóc tối hơn da quanh nó thì nâng ít đi tương
        // ứng nên giữ độ đậm, và không có ngưỡng nào để sinh vệt.
        const float rel0 = std::clamp(Y[k] / std::max(yLow[k], 1.f), 0.f, 1.f);
        const float rel = rel0 + (1 - rel0) * .75f * murk * step(rel0, .45f, .7f) * (1 - .6f * hair[k]);   // ảnh tối: đốm nhiễu cũng phải sáng theo da
        // Sáng hơn hẳn da quanh nó là tường, áo trắng nằm sát tay, không phải da.
        const float m = M[k] * strength * step(rel, .2f, .6f) * (1 - step(Y[k] / std::max(yLow[k], 40.f), 1.3f, 1.6f)), lip = L[k];
        // Vết loang cỡ vừa giảm 65%; khối sáng tối lớn (hình dáng tay, mặt) chỉ dịu đi 14%.
        const float blot = std::clamp(yMid[k] - yWide[k], person ? -12.f : -16.f, 12.f);
        const float shade = std::clamp(yLow[k] - mean, -45.f, 45.f);
        // Vùng gần trắng không nâng để khỏi cháy.
        // Phần bóng giữ độ tối: bóng tạo ra khối tay, khối mặt.
        const float lit = step(yLow[k], .5f * mean, 1.02f * mean);
        // Vùng ngả tối (nửa mặt khuất đèn, dưới cằm, cạnh tay) được nâng thêm một chút để sáng chuyển sang tối êm hơn.
        const float half = person ? step(yLow[k], .35f * mean, .62f * mean) * (1 - step(yLow[k], .78f * mean, 1.12f * mean)) : 0;
        const float lift = glow * (open + (1 - open) * lit) * (1 + .28f * half) * (1 - step(std::max(yLow[k], Y[k]), 185, 238)) * rel * std::sqrt(rel);
        // Vệt bóng dầu trên trán, mũi, gò má: dịu bớt, vẫn còn độ bóng tự nhiên.
        const float shine = person ? .28f * std::clamp(Y[k] - yLow[k] - 12, 0.f, 40.f) * step(Y[k], 185, 220) : 0;
        // Lông mày, lông tay tối hơn da quanh nó: làm mịn da thì chừa ra.
        const float fine = Y[k] - yFine[k], far1 = std::fabs(fine), soft = soften * fine * (1 - keepHair * hair[k]) * (1 - (fine < 0 ? dots * step(far1, big0 - 1, big1 - 2) : step(far1, 9, 20)));
        // Môi sáng lên ít hơn da để còn độ đậm.
        dY[k] = .6f * lip * lift + m * (lift - soft - shine - (person ? (.1f + .5f * level) * (1 - .6f * flat) * (.4f + .6f * lit) : blot < 0 ? .6f : .3f) * blot -
                                (.05f * level * lit * (1 - flat) - .24f * flat) * shade);
        // Chỗ lệch màu nhiều (môi, má hồng, hình xăm) không làm đều.
        const float eb = bLow[k] - bMid[k], er = rLow[k] - rMid[k];
        const float same = 1 - step(std::hypot(eb, er), 2, 11);
        const float blush = person && er < 0 ? .5f : 1;   // má hồng, da ửng thì giữ
        const float out = yLow[k] + dY[k], tint = .2f, all = (.35f + .3f * step(pull, .45f, .7f) + (.65f - .3f * step(pull, .45f, .7f)) * same) * (.45f + .55f * lit) * pull;
        dB[k] = m * ((.55f + .3f * murk) * same * eb + tint * same * std::max(tone(TONE_B, out) - bLow[k], -4.f) + all * bAll);
        dR[k] = m * ((.55f + .3f * murk) * same * blush * er + tint * same * std::clamp(tone(TONE_R, out) - rLow[k], -3.f, bGap < 0 ? 1.f : 12.f) + all * rAll);
        if (const float u = mixed * step(lack(k), 5, 11); u > 0) {
            // Còn chừa một phần sắc của ánh sáng để tay không như dán vào ảnh.
            dB[k] += u * (m * (.6f * (.6f * tone(TONE_B, out) - bLoc[k]) + .5f * (bLoc[k] - bMid[k])) - dB[k]);
            dR[k] += u * (m * (.6f * (.6f * tone(TONE_R, out) - rLoc[k]) + .5f * (rLoc[k] - rMid[k])) - dR[k]);
        }
        if (lip > 0) {
            // Môi thâm so với da quanh nó thì sáng lên một phần, theo tỉ lệ nên nếp môi còn nguyên.
            dY[k] += lip * std::clamp((.8f * (yLow[k] + lift) - yLip[k]) * .4f, 0.f, 16.f) * std::min(Y[k] / std::max(yLip[k], 1.f), 1.15f);
            // Môi sáng lên thì màu lên theo, không thì trông bạc. Môi đã đậm màu (có son) chỉ chỉnh nhẹ.
            const float pale = 1 - step(std::hypot(bLip[k], rLip[k]) / std::max(yLip[k], 40.f), .17f, .25f);   // 1: môi mộc, 0: đã có son
            const float gain = std::min((Y[k] + dY[k]) / std::max(Y[k], 40.f), 1.25f) * (1 + .09f * pale) - 1;
            // Môi mộc nhợt, thâm tím thì dời về hồng san hô, tính theo cả mảng môi để không loang. Đã có son thì giữ
            // đúng màu son, chỉ gỡ khi ngả hẳn sang tím, và son cam thì nhích nhẹ về hồng đỏ (môi trong bóng thì không, dễ thành tím).
            const float moveR = green * .8f * rGap, moveB = green * .8f * bGap;   // cùng bị đèn ám như da
            const float r1 = rLip[k] + moveR, b1 = bLip[k] + moveB;
            const float warm = .5f * pale * std::clamp(-.29f * r1 - b1, -12.f, 5 + 4 * green)
                             + (1 - pale) * (.3f * std::clamp(-.1f * r1 - b1, -12.f, 0.f) + .35f * step(yLip[k], 85, 125) * std::clamp(-.32f * r1 - b1, 0.f, 9.f));
            dR[k] += lip * (std::clamp(.6f * gain * R[k], 0.f, 8.f) + moveR);
            dB[k] += lip * (std::clamp(gain * B[k], -6.f, 6.f) + warm + moveB);
        }
        const float rest = (1 - std::max(m, lip)) * step(Y[k], 10, 70) * (1 - step(Y[k], 236, 252));
        dR[k] += rest * castR; dB[k] += rest * castB;
        M[k] = std::max(m, .05f * lip);   // môi vẫn được ghi ra, vân gần như nguyên
    }
    if (person) {
        even(M, P0, L, Y, dY, B, R, dB, dR, W, H);
        // Chỗ sáng đã trong mà chỗ tối còn nâu đậm thì nhìn như hai màu da: vùng tối cũng bớt đậm theo.
        const float some = .24f * step(mean, 80, 130);
        for (size_t k = 0; k < N; k++) {
            const float dark = some * M[k] * (1 - L[k]) * (1 - step(yLow[k], .6f * mean, 1.2f * mean));
            dB[k] -= dark * (bLow[k] + dB[k]); dR[k] -= dark * (rLow[k] + dR[k]);
        }
    }
    // Hạt mịn cỡ lỗ chân lông, không đều hướng nào, độ lệch chuẩn 1; chỉ ở kênh sáng.
    const int T = 256;
    Plane pore;
    if (grain > .02f || murk > .02f) {
        pore.resize((size_t)T * T);
        uint32_t seed32 = 2463534242u;
        for (float &v : pore) {
            v = 0;
            for (int i = 0; i < 4; i++) { seed32 ^= seed32 << 13; seed32 ^= seed32 >> 17; seed32 ^= seed32 << 5; v += (float)(seed32 >> 8) / 16777216 - .5f; }
        }
        auto blur = [&](Plane a, int n) {   // nối mép để lát được
            for (; n > 0; n--) {
                Plane b(a.size());
                for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) b[y * T + x] = .25f * a[y * T + ((x + T - 1) & (T - 1))] + .5f * a[y * T + x] + .25f * a[y * T + ((x + 1) & (T - 1))];
                for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) a[y * T + x] = .25f * b[((y + T - 1) & (T - 1)) * T + x] + .5f * b[y * T + x] + .25f * b[((y + 1) & (T - 1)) * T + x];
            }
            return a;
        };
        const Plane near = blur(pore, w > 2600 || h > 2600 ? 2 : 1), wide = blur(pore, 9);
        double sum = 0;
        for (size_t k = 0; k < pore.size(); k++) { pore[k] = near[k] - wide[k]; sum += pore[k] * pore[k]; }
        const float k1 = (float)(1 / std::sqrt(sum / pore.size()));
        for (float &v : pore) v = std::clamp(v * k1, -2.5f, 2.5f);
    }
    const float regrow = .55f * grain * (1 - murk), amount = std::max(.5f * grain, 1.9f * murk);
    // Ghi ra cỡ đầy đủ. Texture = phần chênh giữa điểm ảnh và nền 3x3 điểm thu nhỏ quanh nó.
    rows(h / 2, [&](int r0, int r1) {
        std::vector<int> ix(w); std::vector<float> fx(w);
        for (int x = 0; x < w; x++) {
            const float u = std::clamp((x + .5f) / q - .5f, 0.f, W - 1.001f);
            ix[x] = (int)u; fx[x] = u - ix[x];
        }
        std::vector<float> lm(W), ld(W), lb(W), lr(W), ly(W), lh(W), l0(W), l1(W);
        for (int y = r0 * 2; y < r1 * 2; y++) {
            const float v = std::clamp((y + .5f) / q - .5f, 0.f, H - 1.001f);
            const int j = (int)v; const float f = v - j;
            const size_t a = (size_t)j * W, b = a + W;
            bool any = false;
            for (int x = 0; x < W; x++) {
                lm[x] = M[a + x] * (1 - f) + M[b + x] * f; any |= lm[x] > .004f || need > .5f || castR > .5f;
                ld[x] = dY[a + x] * (1 - f) + dY[b + x] * f;
                ly[x] = Y[a + x] * (1 - f) + Y[b + x] * f;
                lh[x] = hair[a + x] * (1 - f) + hair[b + x] * f;
                l0[x] = B[a + x] * (1 - f) + B[b + x] * f; l1[x] = R[a + x] * (1 - f) + R[b + x] * f;
                lb[x] = dB[a + x] * (1 - f) + dB[b + x] * f;
                lr[x] = dR[a + x] * (1 - f) + dR[b + x] * f;
            }
            if (!any) continue;
            uint8_t *p = yp + (size_t)y * ys;
            for (int x = 0; x < w; x++) {
                const int i = ix[x]; const float g = fx[x], m = lm[i] * (1 - g) + lm[i + 1] * g;
                if (m < .004f) {
                    // Cảnh quanh người cũng được một ít hạt, nếu không người có hạt mà nền thì bẹt.
                    if (need > .5f) p[x] = (uint8_t)std::clamp(p[x] + around[p[x]] + (murk > .02f ? .55f * amount * step((float)p[x], 14, 60) * (1 - step((float)p[x], 150, 225)) * pore[(size_t)(y & (T - 1)) * T + (x & (T - 1))] : 0) + .5f, 0.f, 255.f);
                    continue;
                }
                const float base = ly[i] * (1 - g) + ly[i + 1] * g, t = p[x] - base, e = std::fabs(t);
                // Vân nhỏ dịu đi hơn nửa nhưng không xoá hẳn để da khỏi như nhựa; mép mạnh giữ nguyên.
                // Sợi lông là nét tối mảnh trên da, cũng giữ.
                const float k = regrow * (1 - step(e, 4, 9)) - soften * (1 - keepHair * (lh[i] * (1 - g) + lh[i + 1] * g)) * (1 - (t < 0 ? dots * step(e, big0, big1) : step(e, 10, 22)));
                float add = m * k * t;
                if (!pore.empty()) {
                    // Da ở vùng sáng vừa hiện vân rõ nhất; chỗ bóng và chỗ gần cháy thì ít.
                    const float seen = base + ld[i] * (1 - g) + ld[i + 1] * g;   // độ sáng sau khi nâng
                    const float mid = step(seen, 45, 100) * (1 - .8f * step(seen, 185, 235)) * (1 - step(e, 4, 9));
                    add += amount * step(m, .5f, .95f) * mid * pore[(size_t)(y & (T - 1)) * T + (x & (T - 1))];
                }
                p[x] = (uint8_t)std::clamp(p[x] + ld[i] * (1 - g) + ld[i + 1] * g + add + (1 - std::min(m, 1.f)) * around[p[x]] + .5f, 0.f, 255.f);
            }
            if (y & 1) continue;
            uint8_t *z = uv + (size_t)(y / 2) * uvs;
            for (int x = 0; x + 1 < w; x += 2) {
                const int i = ix[x]; const float g = fx[x], B1 = lb[i] * (1 - g) + lb[i + 1] * g, R1 = lr[i] * (1 - g) + lr[i + 1] * g;
                if (murk > .02f) {
                    const float e = .8f * murk * (lm[i] * (1 - g) + lm[i + 1] * g), v0 = l0[i] * (1 - g) + l0[i + 1] * g + 128, v1 = l1[i] * (1 - g) + l1[i + 1] * g + 128;
                    z[x + cb] = (uint8_t)std::clamp(z[x + cb] + e * (v0 - z[x + cb]) + B1 + .5f, 0.f, 255.f);
                    z[x + cr] = (uint8_t)std::clamp(z[x + cr] + e * (v1 - z[x + cr]) + R1 + .5f, 0.f, 255.f);
                    continue;
                }
                z[x + cb] = (uint8_t)std::clamp(z[x + cb] + B1 + .5f, 0.f, 255.f);
                z[x + cr] = (uint8_t)std::clamp(z[x + cr] + R1 + .5f, 0.f, 255.f);
            }
        }
    });
    return (float)area;
}

float WhitePass(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, bool crFirst, float strength, const float *ai) {
    if (!yp || !uv || w < 256 || h < 256 || ys < w || uvs < w) return 0;
    // Sắc của các vùng sáng gần như không màu: giấy, tường, áo trắng.
    const int cb = crFirst, cr = !crFirst, skip = std::max(1, w / 800);
    std::vector<int> hb(256), hr(256), hg(256);
    int n = 0, all = 0, grey = 0;
    // Cảnh không người thường tối hơn: vật trắng là thứ sáng gần bằng chỗ sáng nhất, không phải một mức cố định.
    int floor = 165;
    if (!ai) {
        std::vector<int> bright(256);
        for (int y = 0; y < h; y += 2 * skip) for (int x = 0; x < w; x += 2 * skip) { bright[yp[(size_t)y * ys + x]]++; all++; }
        int top = 255;
        for (int s = 0; top > 0 && (s += bright[top]) * 33 < all;) top--;
        floor = std::clamp(top * 78 / 100, 110, 165);
        all = 0;
    }
    for (int y = 0; y < h / 2; y += skip)
        for (int x = 0; x < w / 2; x += skip, all++) {
            const int l = yp[(size_t)y * 2 * ys + x * 2], b = uv[(size_t)y * uvs + x * 2 + cb], r = uv[(size_t)y * uvs + x * 2 + cr];
            const int c = (b - 128) * (b - 128) + (r - 128) * (r - 128);
            const bool dim = l >= 50 && l < 140 && c <= 9 * 9;
            if (!dim && (l < floor || l > 250 || c > 14 * 14)) continue;
            // Da trắng cũng sáng và nhạt màu: tính vào thì mặt bị rút hết sắc hồng.
            if (ai && ai[y * 256 / (h / 2) * 256 + x * 256 / (w / 2)] > .15f) continue;
            if (dim) { hg[r]++; grey++; }
            if (l >= floor && l <= 250) { hb[b]++; hr[r]++; n++; }
        }
    const bool lit = n >= all / 50;   // có thứ gì trắng để so
    auto mid = [n](const std::vector<int> &t) { int i = 0; for (int s = 0; i < 255 && (s += t[i]) * 2 < n;) i++; return i - 128.f; };
    // Các mảng trắng lệch màu khác nhau (đèn lạnh một bên, tường màu hắt một bên) thì không có một
    // mức chỉnh chung nào đúng: càng khác nhau càng chỉnh ít.
    auto part = [](const std::vector<int> &t, int n, float q) { int i = 0; for (float s = 0; i < 255 && (s += t[i]) < n * q;) i++; return (float)i; };
    const float wide = std::max(part(hb, n, .85f) - part(hb, n, .15f), part(hr, n, .85f) - part(hr, n, .15f));
    const float full = strength;
    strength *= lit ? 1 - step(wide, 5, 11) : 0;
    // Ám xanh lá hay hồng không bao giờ là ý đồ của cảnh nên chỉnh đủ. Ngả vàng, ngả lam có thể là đèn ấm
    // hay trời thật: cảnh không người thì chỉ chỉnh một phần.
    const float db = ai ? std::clamp((-.5f - mid(hb)) * .6f, -5.f, 5.f) * strength
                        : std::clamp((-1.5f - mid(hb)) * .35f, -1.f, 2.5f) * strength;
    const float dr = std::clamp((1 - mid(hr)) * .6f, -5.f, 5.f) * strength;
    // Ống 2x dư đỏ ở các mảng xám vừa (đo 5 cảnh: +2 đến +6, ống chính -2 đến +1) dù chỗ trắng đã đúng:
    // kéo riêng các điểm gần như không màu ở tầm đó về trung tính.
    float dg = 0;
    if (grey >= all / 25) {
        const float m = part(hg, grey, .5f) - 128 + dr * .5f;
        dg = -std::clamp((m - std::clamp(m, -1.f, 1.f)) * .85f, -3.5f, 3.5f) * full *
             (1 - step(part(hg, grey, .85f) - part(hg, grey, .15f), 7, 12)) * step((float)grey / all, .04f, .08f);
        if (std::fabs(dg) < .4f) dg = 0;
    }
    if (!lit && !dg) return 0;
    int tb[256], tr[256], tg[256], near[512];   // ánh sáng ám màu làm lệch theo độ sáng của điểm ảnh
    for (int l = 0; l < 256; l++) {
        const float k = std::min(l / 200.f, 1.f) * 256;
        tb[l] = (int)std::lround(db * k); tr[l] = (int)std::lround(dr * k);
        tg[l] = (int)std::lround(dg * 256 * step((float)l, 10, 50) * (1 - step((float)l, 140, 205)));
    }
    for (int c = 0; c < 512; c++) near[c] = (int)std::lround(256 * (1 - step(std::sqrt((float)c), 9, 17)));
    rows(h / 2, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            const uint8_t *l = yp + (size_t)y * 2 * ys;
            uint8_t *z = uv + (size_t)y * uvs;
            const float *skin = ai ? ai + y * 256 / (h / 2) * 256 : nullptr;
            for (int x = 0; x + 1 < w; x += 2) {
                const int v = l[x], t = (x * 97 + y * 57) & 255;   // rải sai số, tránh sọc màu
                int add = tr[v];
                if (dg) {
                    const int B = z[x + cb] - 128, T = z[x + cr] - 128, c = B * B + T * T;
                    if (c < 512) add += (int)(tg[v] * near[c] / 256 * (skin ? 1 - step(skin[x * 256 / w], .1f, .35f) : 1));
                }
                z[x + cb] = (uint8_t)std::clamp(z[x + cb] + ((tb[v] + t) >> 8), 0, 255);
                z[x + cr] = (uint8_t)std::clamp(z[x + cr] + ((add + t) >> 8), 0, 255);
            }
        }
    });
    return std::fabs(db) + std::fabs(dr) + std::fabs(dg);
}
