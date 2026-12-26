// Làm đều màu da và mờ đốm theo mạng ABPN (CVPR 2022, Alibaba, Apache 2.0), chạy trên GPU, dự phòng CPU.
//
// Mạng xem ảnh thu nhỏ quanh khuôn mặt (không có mặt thì quanh vùng da) rồi trả về lớp hoà g cho từng
// kênh màu: ra = x + (2g - 1)(x - x²). Chỉ lớp hoà bị phóng to, nên lông, vân da và mép vẫn nét như ảnh gốc.
#include "skin_touch.h"

#include <MNN/Interpreter.hpp>
#include <android/log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "gpu_trial.h"
#include "skin_touch_golden.h"

#ifndef TOUCH_MODEL
#define TOUCH_MODEL "/vendor/lib64/cas_skin_touch.mnn"
#endif
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)

namespace {
using namespace MNN;
constexpr int CELL = 256;   // cạnh mặt nạ da

double now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Net {
    std::unique_ptr<Interpreter> net;
    Session *run = nullptr;
    bool gpu = false;
    int side = 0;
};

bool infer(Net &n, std::vector<float> &in, std::vector<float> &out) {   // 3 lớp nối nhau, RGB
    Tensor *a = n.net->getSessionInput(n.run, "x"), *b = n.net->getSessionOutput(n.run, "y");
    if (!a || !b) return false;
    const std::vector<int> shape{1, 3, n.side, n.side};
    std::unique_ptr<Tensor> hi(Tensor::create<float>(shape, in.data(), Tensor::CAFFE)), ho(Tensor::create<float>(shape, out.data(), Tensor::CAFFE));
    if (b->elementSize() < (int)out.size()) return false;
    if (!a->copyFromHostTensor(hi.get()) || n.net->runSession(n.run) != NO_ERROR || !b->copyToHostTensor(ho.get())) return false;
    // lớp hoà đúng luôn quanh 0,5; driver tính sai thì lệch hẳn hoặc NaN
    double sum = 0;
    for (float v : out) sum += std::fabs(v - .5f);
    return sum / out.size() < .06;
}

// Ảnh mẫu bằng số nguyên, phải khớp với lúc tạo skin_touch_golden.h.
bool check(Net &n) {
    const int s = n.side, pix = s * s;
    std::vector<float> in(pix * 3), out(pix * 3);
    for (int y = 0; y < s; y++)
        for (int x = 0; x < s; x++) {
            const int u = x * 512 / s, v = y * 512 / s, dx = u - 256, dy = v - 256;
            const bool skin = dx * dx + dy * dy < 200 * 200, spot = (u / 16 + v / 16) % 5 == 0 && u % 16 < 7 && v % 16 < 7;
            const int c[3] = {skin ? 205 - spot * 60 : 60, skin ? 160 - spot * 70 : 80 + v / 16, skin ? 135 - spot * 60 : 110};
            for (int i = 0; i < 3; i++) in[i * pix + y * s + x] = c[i] / 127.5f - 1;
        }
    const double t = now();
    if (!infer(n, in, out)) return false;
    float off = 0, all = 1e-6f;
    if (s == 512)
        for (int k = 0; k < 192; k++) {
            float m = 0;
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) m += std::max(0.f, std::fabs(out[k / 64 * pix + (k % 64 / 8 * 64 + y) * s + k % 8 * 64 + x] - .5f) - .01f);   // dưới .01 là sai số làm tròn của float16
            off += std::fabs(m / 4096 - touch_golden[k]);
            all += touch_golden[k];
        }
    LOG("mạng làm đều da trên %s: %.0f ms, lệch mẫu %.0f%%", n.gpu ? "GPU" : "CPU", now() - t, off / all * 100);
    return off / all < .3f;
}

bool load(Net &n, bool gpu) {
    n.net.reset(Interpreter::createFromFile(TOUCH_MODEL));
    if (!n.net) return false;
    n.side = gpu ? 512 : 384;
    BackendConfig b;
    b.precision = BackendConfig::Precision_Low;
    ScheduleConfig c;
    c.type = gpu ? MNN_FORWARD_OPENCL : MNN_FORWARD_CPU;
    c.backupType = MNN_FORWARD_CPU;
    if (gpu) c.mode = MNN_GPU_TUNING_FAST | MNN_GPU_MEMORY_IMAGE;
    else c.numThread = 4;
    c.backendConfig = &b;
    if (gpu) n.net->setCacheFile(STATE_DIR "/cas_touch_cl.bin");
    const double t = now();
    n.run = n.net->createSession(c);
    if (!n.run) return false;
    LOG("nạp mạng làm đều da: %.0f ms", now() - t);
    if (!gpu) {
        n.net->resizeTensor(n.net->getSessionInput(n.run, "x"), {1, 3, n.side, n.side});
        n.net->resizeSession(n.run);
    }
    int kind[8] = {};
    n.net->getSessionInfo(n.run, Interpreter::BACKENDS, kind);
    n.gpu = kind[0] == MNN_FORWARD_OPENCL;
    if (gpu && !n.gpu) return false;
    // Lần đầu dò cách chạy mất 6,5 giây trên máy thật: cất ngay, app có bị tắt thì lần sau khỏi dò lại.
    if (gpu) n.net->updateCacheFile(n.run);
    if (!check(n)) return false;
    if (gpu) n.net->updateCacheFile(n.run);
    n.net->releaseModel();
    return true;
}

std::mutex lock;
std::condition_variable changed;
enum { NONE, LOADING, READY, FAILED } state = NONE;
Net *net;

void prepare() {
    auto *n = new Net;
    bool ok = false;
    if (GpuTrial t(STATE_DIR "/cas_touch_gpu", 4); t) ok = load(*n, true);
    if (!ok) {
        delete n;
        n = new Net;
        ok = load(*n, false);
    }
    std::lock_guard<std::mutex> g(lock);
    net = n;
    state = ok ? READY : FAILED;
    if (!ok) LOG("không chạy được mạng làm đều da, bỏ qua bước này");
    changed.notify_all();
}

float step(float x, float a, float b) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

float at(const float *p, int n, float x, float y) {   // x, y: 0..1
    x = std::clamp(x * n - .5f, 0.f, n - 1.001f); y = std::clamp(y * n - .5f, 0.f, n - 1.001f);
    const int i = (int)x, j = (int)y;
    const float a = x - i, b = y - j;
    p += (size_t)j * n + i;
    return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[n] * (1 - a) + p[n + 1] * a) * b;
}

// Điểm (x, y) của ảnh đã dựng đứng ứng với điểm nào của ảnh trong bộ nhớ (như skin_net.cpp).
int from(int turn, int x, int y, int n) {
    const int e = n - 1;
    switch (turn) {
        case 1: return (e - x) * n + y;
        case 2: return (e - y) * n + e - x;
        case 3: return x * n + e - y;
        default: return y * n + x;
    }
}

struct Box { int x0, y0, x1, y1, size; };   // theo ô mặt nạ

std::vector<Box> regions(const float *p, float least) {
    std::vector<uint8_t> seen(CELL * CELL);
    std::vector<Box> all;
    std::vector<int> list;
    for (int s = 0; s < CELL * CELL; s++) {
        if (seen[s] || p[s] < .5f) continue;
        list.assign(1, s);
        seen[s] = 1;
        Box b{CELL, CELL, 0, 0, 0};
        for (size_t i = 0; i < list.size(); i++) {
            const int x = list[i] % CELL, y = list[i] / CELL;
            b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x + 1);
            b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y + 1);
            const int near[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (auto &q : near) {
                if (q[0] < 0 || q[1] < 0 || q[0] >= CELL || q[1] >= CELL) continue;
                const int k = q[1] * CELL + q[0];
                if (!seen[k] && p[k] >= .5f) { seen[k] = 1; list.push_back(k); }
            }
        }
        b.size = (int)list.size();
        if (b.size >= least) all.push_back(b);
    }
    std::sort(all.begin(), all.end(), [](const Box &a, const Box &b) { return a.size > b.size; });
    if (all.size() > 3) all.resize(3);
    return all;
}

template <class F> void rows(int n, F f) {
    std::vector<std::thread> t;
    for (int i = 0; i < 4; i++) t.emplace_back([=] { f(n * i / 4, n * (i + 1) / 4); });
    for (auto &x : t) x.join();
}
}  // namespace

void TouchPrepare() {
    std::lock_guard<std::mutex> g(lock);
    if (state != NONE) return;
    state = LOADING;
    std::thread(prepare).detach();
}

float TouchPass(uint8_t *yp, int ys, uint8_t *uv, int uvs, int w, int h, bool crFirst, const float *ai, bool person, int turn) {
    if (!yp || !uv || !ai || w < 640 || h < 640) return 0;
    TouchPrepare();
    const double t0 = now();
    std::unique_lock<std::mutex> g(lock);   // giữ khoá: mỗi lúc một ảnh
    if (!changed.wait_for(g, std::chrono::seconds(4), [] { return state != LOADING; }) || state != READY) return 0;
    const int n = net->side, pix = n * n;
    const float force = person ? .75f : 1;
    std::vector<float> grid(pix * 3), in(pix * 3), out(pix * 3), layer(pix * 3);
    double moved = 0, counted = 0;
    int done = 0;
    for (const Box &b : regions(person ? ai + CELL * CELL : ai, person ? 60 : 400)) {
        // nới khung cho mạng thấy cả mái tóc, cằm và nền
        const float grow = person ? .4f : .12f, bw = b.x1 - b.x0, bh = b.y1 - b.y0;
        const int x0 = std::max(0, (int)((b.x0 - grow * bw) * w / CELL)) & ~1, y0 = std::max(0, (int)((b.y0 - grow * bh) * h / CELL)) & ~1;
        const int x1 = std::min(w, (int)((b.x1 + grow * bw) * w / CELL)) & ~1, y1 = std::min(h, (int)((b.y1 + grow * bh) * h / CELL)) & ~1;
        const int cw = x1 - x0, ch = y1 - y0;
        if (std::min(cw, ch) < 160) continue;   // mặt quá nhỏ
        rows(n, [&](int from_, int to) {
            for (int j = from_; j < to; j++)
                for (int i = 0; i < n; i++) {
                    const int ax = x0 + (int64_t)i * cw / n, bx = std::max(ax + 1, x0 + (int)((int64_t)(i + 1) * cw / n));
                    const int ay = y0 + (int64_t)j * ch / n, by = std::max(ay + 1, y0 + (int)((int64_t)(j + 1) * ch / n));
                    const int dx = std::max(1, (bx - ax) / 4), dy = std::max(1, (by - ay) / 4);
                    int l = 0, cb = 0, cr = 0, m = 0;
                    for (int y = ay; y < by; y += dy)
                        for (int x = ax; x < bx; x += dx, m++) {
                            const uint8_t *z = uv + (size_t)(y / 2) * uvs + x / 2 * 2;
                            l += yp[(size_t)y * ys + x]; cb += z[crFirst]; cr += z[!crFirst];
                        }
                    const float Y = (float)l / m, B = (float)cb / m - 128, R = (float)cr / m - 128;
                    float *o = &grid[(j * n + i) * 3];
                    o[0] = Y + 1.402f * R; o[1] = Y - .344f * B - .714f * R; o[2] = Y + 1.772f * B;
                }
        });
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++)
                for (int c = 0; c < 3; c++) in[c * pix + y * n + x] = std::clamp(grid[from(turn, x, y, n) * 3 + c], 0.f, 255.f) / 127.5f - 1;
        if (!infer(*net, in, out)) {
            state = FAILED;
            LOG("mạng làm đều da lỗi, từ giờ bỏ qua");
            break;
        }
        for (int c = 0; c < 3; c++)
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++) layer[c * pix + from(turn, x, y, n)] = (2 * out[c * pix + y * n + x] - 1) * force;
        std::mutex add;
        rows(ch / 2, [&](int from_, int to) {
            double sum = 0, area = 0;
            for (int j = from_; j < to; j++) {
                const int y = y0 + j * 2;
                const float v = (j * 2 + 1.f) / ch;
                for (int x = x0; x < x1; x += 2) {
                    const float skin = step(at(ai, CELL, (x + 1.f) / w, (y + 1.f) / h), .25f, .75f);
                    if (skin <= 0) continue;
                    const float u = (x - x0 + 1.f) / cw;
                    // tan dần ở mép khung, trừ mép trùng với mép ảnh
                    float edge = 1;
                    if (x0 > 0) edge = std::min(edge, u * 10);
                    if (y0 > 0) edge = std::min(edge, v * 10);
                    if (x1 < (w & ~1)) edge = std::min(edge, (1 - u) * 10);
                    if (y1 < (h & ~1)) edge = std::min(edge, (1 - v) * 10);
                    const float k = skin * step(edge, 0, 1);
                    const float g[3] = {at(&layer[0], n, u, v) * k, at(&layer[pix], n, u, v) * k, at(&layer[2 * pix], n, u, v) * k};
                    uint8_t *z = uv + (size_t)(y / 2) * uvs + x;
                    const float B = z[crFirst] - 128.f, R = z[!crFirst] - 128.f;
                    const float add3[3] = {1.402f * R, -.344f * B - .714f * R, 1.772f * B};
                    float d[3] = {};
                    for (int q = 0; q < 4; q++) {
                        uint8_t &p = yp[(size_t)(y + q / 2) * ys + x + q % 2];
                        float e[3];
                        for (int c = 0; c < 3; c++) {
                            const float s = std::clamp((p + add3[c]) / 255, 0.f, 1.f);
                            e[c] = g[c] * (s - s * s) * 255;
                            d[c] += e[c] / 4;
                        }
                        p = (uint8_t)std::clamp(p + .299f * e[0] + .587f * e[1] + .114f * e[2] + .5f, 0.f, 255.f);
                    }
                    const float l = .299f * d[0] + .587f * d[1] + .114f * d[2];
                    z[crFirst] = (uint8_t)std::clamp(z[crFirst] + (d[2] - l) / 1.772f + .5f, 0.f, 255.f);
                    z[!crFirst] = (uint8_t)std::clamp(z[!crFirst] + (d[0] - l) / 1.402f + .5f, 0.f, 255.f);
                    sum += std::fabs(l) * k; area += k;
                }
            }
            std::lock_guard<std::mutex> a(add);
            moved += sum; counted += area;
        });
        done++;
    }
    const float mean = counted > 0 ? (float)(moved / counted) : 0;
    LOG("làm đều da trên %s: %d vùng, đổi trung bình %.2f, %.0f ms", net->gpu ? "GPU" : "CPU", done, mean, now() - t0);
    return mean;
}
