#include "strand.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <thread>

namespace {
using Plane = std::vector<float>;

template <class F> void rows(int n, F f) {
    const int k = 4;
    std::vector<std::thread> t;
    for (int i = 1; i < k; i++) t.emplace_back([=] { f(n * i / k, n * (i + 1) / k); });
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
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float s = 0;
            for (int i = -r; i <= r; i++) s += a[(size_t)y * w + std::clamp(x + i, 0, w - 1)];
            b[(size_t)y * w + x] = s * k;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float s = 0;
            for (int i = -r; i <= r; i++) s += b[(size_t)std::clamp(y + i, 0, h - 1) * w + x];
            a[(size_t)y * w + x] = s * k;
        }
}
}  // namespace

std::vector<float> Strands(const uint8_t *yp, int ys, int w, int h, int q, int W, int H, float *noise, Plane *turn) {
    const size_t N = (size_t)W * H;
    Plane aa(N), bb(N), ab(N), out(N);
    // Hiệu chéo hai điểm sát nhau: bắt được cả sợi rộng một điểm ảnh.
    rows(H, [&](int from, int to) {
        for (int y = from; y < to; y++)
            for (int x = 0; x < W; x++) {
                int s = 0, t = 0, u = 0;
                for (int j = y * q; j < std::min(y * q + q, h - 1); j++) {
                    const uint8_t *p = yp + (size_t)j * ys, *n = p + ys;
                    for (int i = x * q, e = std::min(i + q, w - 1); i < e; i++) {
                        const int a = n[i + 1] - p[i], b = p[i + 1] - n[i];
                        s += a * a; t += b * b; u += a * b;
                    }
                }
                const size_t k = (size_t)y * W + x;
                aa[k] = (float)s / (q * q); bb[k] = (float)t / (q * q); ab[k] = (float)u / (q * q);
            }
    });
    box(aa, W, H, 1); box(bb, W, H, 1); box(ab, W, H, 1);
    // Hai trị riêng: thay đổi cắt ngang sợi và thay đổi dọc theo sợi.
    std::vector<float> along;
    if (turn) turn->resize(2 * N);
    for (size_t k = 0; k < N; k++) {
        const float sum = aa[k] + bb[k], dif = std::sqrt((aa[k] - bb[k]) * (aa[k] - bb[k]) + 4 * ab[k] * ab[k]);
        // Sợi vuông góc với hướng thay đổi; hai trục hiệu chéo lệch 45 độ so với trục ảnh.
        if (turn) { (*turn)[2 * k] = -2 * ab[k] / (sum + .5f); (*turn)[2 * k + 1] = (bb[k] - aa[k]) / (sum + .5f); }
        aa[k] = sum; bb[k] = dif / (sum + .5f);
        const uint8_t l = yp[(size_t)(k / W * q) * ys + k % W * q];
        if (k % 3 == 0 && l > 12 && l < 240) along.push_back((sum - dif) / 2);
    }
    float low = 1;
    if (along.size() > 200) {
        std::nth_element(along.begin(), along.begin() + along.size() / 4, along.end());
        low = along[along.size() / 4];
    }
    if (noise) *noise = std::sqrt(low / 2);
    const float ground = 2.4f * std::max(low, .4f);
    for (size_t k = 0; k < N; k++) ab[k] = step(aa[k] / ground, 1.5f, 3.5f);
    box(ab, W, H, 2);   // sợi phủ kín cả mảng, mép đồ vật thì không
    for (size_t k = 0; k < N; k++) out[k] = step(bb[k], .28f, .52f) * step(ab[k], .5f, .8f);
    box(out, W, H, 1);
    return out;
}
