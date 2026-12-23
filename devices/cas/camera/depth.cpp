// Sửa độ sâu của ảnh chân dung bằng mạng của Xiaomi 15, chạy trên GPU của cas (dự phòng CPU).
//
// Bản đồ độ sâu gốc đo từ hai ống kính nên hay thủng, lem viền và sai ở vùng trơn. Mạng này nhận
// ảnh màu, độ sâu thô và mặt nạ người, trả về độ sâu bám đúng mép vật. Sau đó vùng quanh chủ
// thể được nới ra để vật ở cùng khoảng cách không bị mờ oan.
#include "depth.h"

#include <MNN/Interpreter.hpp>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "depth_golden.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)

__asm__(".section .rodata\n.balign 64\n.global depth_model\n.hidden depth_model\ndepth_model:\n"
        ".ascii \"MNNDEPTHSLOT0001\"\n.long " STR(DEPTH_MODEL_SIZE) "\n.zero " STR(DEPTH_MODEL_SIZE) "-20\n.previous\n");
extern "C" const uint8_t depth_model[];

namespace {
using namespace MNN;
constexpr int SIDE = 512, PIX = SIDE * SIDE;
#ifndef STATE_DIR
#define STATE_DIR "/data/data/com.android.camera/cache"
#endif
const char *const MARK = STATE_DIR "/cas_depth_gpu", *const CACHE = STATE_DIR "/cas_depth_cl.bin";

double now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Net {
    std::unique_ptr<Interpreter> net;
    Session *run = nullptr;
    bool gpu = false;
};

struct Input {
    std::vector<float> rgb = std::vector<float>(PIX * 3), depth = std::vector<float>(PIX),
                       mask = std::vector<float>(PIX), out = std::vector<float>(PIX);
};

bool infer(Net &n, Input &io) {
    const char *names[] = {"inputs1", "inputs2", "inputs3"};
    float *data[] = {io.rgb.data(), io.depth.data(), io.mask.data()};
    for (int i = 0; i < 3; i++) {
        Tensor *t = n.net->getSessionInput(n.run, names[i]);
        if (!t) return false;
        std::unique_ptr<Tensor> host(Tensor::create<float>({1, i ? 1 : 3, SIDE, SIDE}, data[i], Tensor::CAFFE));
        if (!t->copyFromHostTensor(host.get())) return false;
    }
    if (n.net->runSession(n.run) != NO_ERROR) return false;
    Tensor *t = n.net->getSessionOutput(n.run, "outputs");
    std::unique_ptr<Tensor> host(Tensor::create<float>({1, 1, SIDE, SIDE}, io.out.data(), Tensor::CAFFE));
    return t && t->copyToHostTensor(host.get());
}

// Ảnh mẫu bằng số nguyên; phải khớp với lúc tạo depth_golden.h.
void sample(Input &io) {
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const int k = y * SIDE + x, dx = x - 256, dy = y - 290, r = dx * dx + dy * dy, in = r < 130 * 130, s = r / 170;
            const int c[3] = {in ? 250 - s : 30 + y / 16, in ? 150 - s : 70 + x / 16, in ? 40 : 110 + y / 8};
            const float mean[3] = {.485f, .456f, .406f}, dev[3] = {.229f, .224f, .225f};
            for (int i = 0; i < 3; i++) io.rgb[i * PIX + k] = (c[i] / 255.f - mean[i]) / dev[i];
            io.depth[k] = r < 110 * 110 ? 24 : 6;   // độ sâu thô hụt mất viền
            io.mask[k] = in;
        }
}

bool check(Net &n) {
    Input io;
    sample(io);
    const double t = now();
    if (!infer(n, io)) return false;
    float worst = 0;
    for (int b = 0; b < 256; b++) {
        float s = 0;
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) s += io.out[(b / 16 * 32 + y) * SIDE + b % 16 * 32 + x];
        worst = std::max(worst, std::fabs(s / 1024 - depth_golden[b]));
    }
    LOG("mạng độ sâu trên %s: %.0f ms, lệch mẫu %.3f", n.gpu ? "GPU" : "CPU", now() - t, worst);
    return worst < .6f;   // NaN cũng rơi vào sai
}

bool load(Net &n, bool gpu) {
    n.net.reset(Interpreter::createFromBuffer(depth_model, DEPTH_MODEL_SIZE));
    if (!n.net) return false;
    BackendConfig b;
    b.precision = BackendConfig::Precision_Low;
    ScheduleConfig c;
    c.type = gpu ? MNN_FORWARD_OPENCL : MNN_FORWARD_CPU;
    c.backupType = MNN_FORWARD_CPU;
    if (gpu) c.mode = MNN_GPU_TUNING_FAST | MNN_GPU_MEMORY_IMAGE;
    else c.numThread = 4;
    c.backendConfig = &b;
    if (gpu) n.net->setCacheFile(CACHE);
    n.run = n.net->createSession(c);
    if (!n.run) return false;
    int kind[8] = {};
    n.net->getSessionInfo(n.run, Interpreter::BACKENDS, kind);
    n.gpu = kind[0] == MNN_FORWARD_OPENCL;
    if (gpu && !n.gpu) return false;   // không có OpenCL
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
    // Driver GPU sập giữa chừng thì cả app sập theo. Dấu này còn lại nghĩa là lần trước đã
    // sập ở đây: từ đó dùng CPU. Xoá bộ nhớ đệm của app Camera là thử lại GPU.
    if (access(MARK, F_OK)) {
        if (FILE *f = fopen(MARK, "w")) {
            fclose(f);
            ok = load(*n, true);
            unlink(MARK);
        }
    } else {
        LOG("lần trước GPU làm sập app, dùng CPU");
    }
    if (!ok) {
        delete n;
        n = new Net;
        ok = load(*n, false);
    }
    std::lock_guard<std::mutex> g(lock);
    net = n;
    state = ok ? READY : FAILED;
    if (!ok) LOG("không chạy được mạng độ sâu, giữ độ sâu gốc");
    changed.notify_all();
}

// Mặt nạ người 256x256 từ NPU (mạng tách nền đã chuyển sang V66).
bool person(const uint8_t *rgb, uint8_t *prob) {
    using Fn = int (*)(const uint8_t *, uint8_t *);
    static const Fn fn = [] {
        void *h = dlopen("libcas_segment.so", RTLD_NOW);
        return h ? (Fn)dlsym(h, "SegmentNpu") : nullptr;
    }();
    return fn && fn(rgb, prob);
}

float median(std::vector<float> &v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

float step(float x, float a, float b) {
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}

// Toạ độ trong ảnh đứng (0..1) -> trong ảnh gốc.
void turn(int rot, float u, float v, float &x, float &y) {
    switch (rot) {
        case 90: x = v; y = 1 - u; break;
        case 180: x = 1 - u; y = 1 - v; break;
        case 270: x = 1 - v; y = u; break;
        default: x = u; y = v;
    }
}

template <class T> float at(const T *p, int w, int h, float x, float y) {   // x, y: 0..1
    x = std::clamp(x * w - .5f, 0.f, w - 1.001f); y = std::clamp(y * h - .5f, 0.f, h - 1.001f);
    const int i = (int)x, j = (int)y;
    const float a = x - i, b = y - j;
    p += (size_t)j * w + i;
    return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[w] * (1 - a) + p[w + 1] * a) * b;
}
}  // namespace

void DepthPrepare() {
    std::lock_guard<std::mutex> g(lock);
    if (state != NONE) return;
    state = LOADING;
    std::thread(prepare).detach();
    std::thread([] { person(nullptr, nullptr); }).detach();   // NULL: chỉ chuẩn bị NPU
}

bool DepthRefine(uint8_t *depth, int w, int h, const uint8_t *src, int rot, float tx, float ty) {
    if (w < 64 || h < 64) return false;
    DepthPrepare();
    const double t0 = now();
    std::unique_lock<std::mutex> g(lock);
    if (!changed.wait_for(g, std::chrono::seconds(4), [] { return state != LOADING; }) || state != READY) {
        LOG("mạng độ sâu chưa sẵn sàng, dùng độ sâu gốc");
        return false;
    }
    // giữ khoá: mỗi lúc một ảnh
    Input io;
    std::vector<uint8_t> rgb(PIX * 3), prob(256 * 256);
    int hist[256] = {};
    for (int i = 0; i < w * h; i++) hist[depth[i]]++;
    int lo = 0, hi = 255;
    for (int s = 0; lo < 255 && (s += hist[lo]) < w * h / 100;) lo++;
    for (int s = 0; hi > 0 && (s += hist[hi]) < w * h / 100;) hi--;
    if (hi - lo < 8) return false;   // cảnh phẳng, không có gì để sửa
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            const int k = y * SIDE + x;
            float u, v;
            turn(rot, (x + .5f) / SIDE, (y + .5f) / SIDE, u, v);
            const uint8_t *p = src + 3 * (std::min((int)(v * SIDE), SIDE - 1) * SIDE + std::min((int)(u * SIDE), SIDE - 1));
            for (int i = 0; i < 3; i++) rgb[k * 3 + i] = p[i];
            io.depth[k] = at(depth, w, h, u, v);
        }
    bool human = person(rgb.data(), prob.data());
    float sign = 1;   // giá trị lớn = gần
    if (human) {
        // Chỉ tin mặt nạ khi nó khớp với độ sâu đo được: mạng tách người nhận nhầm khi ảnh
        // không có người, lúc đó hai vùng không tách bạch.
        std::vector<float> in, out;
        for (int k = 0; k < PIX; k += 7) {
            const uint8_t p = prob[(k / SIDE / 2) * 256 + k % SIDE / 2];
            if (p > 200) in.push_back(io.depth[k]);
            else if (p < 50) out.push_back(io.depth[k]);
        }
        const size_t n = PIX / 7;
        human = in.size() > n / 50 && out.size() > n / 12;
        if (human) {
            const float a = median(in), b = median(out);
            size_t near = 0;
            for (float d : in) near += std::fabs(d - a) < .15f * (hi - lo);
            human = std::fabs(a - b) > .12f * (hi - lo) && near > in.size() * .6;
            if (human && a < b) sign = -1;
        }
    }
    const float mean[3] = {.485f, .456f, .406f}, dev[3] = {.229f, .224f, .225f};
    const float gain = 26.f / (hi - lo);   // đưa về dải mạng đã học
    for (int k = 0; k < PIX; k++) {
        for (int i = 0; i < 3; i++) io.rgb[i * PIX + k] = (rgb[k * 3 + i] / 255.f - mean[i]) / dev[i];
        const float d = std::clamp((io.depth[k] - lo) * gain, -2.f, 30.f);
        io.depth[k] = 6 + (sign > 0 ? d : 26 - d);
        io.mask[k] = human ? at(prob.data(), 256, 256, (k % SIDE + .5f) / SIDE, (k / SIDE + .5f) / SIDE) / 255 : 0;
    }
    if (!infer(*net, io)) {
        state = FAILED;
        LOG("mạng độ sâu lỗi, từ giờ dùng độ sâu gốc");
        return false;
    }
    // Kết quả phải cùng bố cục với số đo, nếu không thì bỏ.
    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    const int m = PIX / 5;
    for (int k = 0; k < m * 5; k += 5) {
        const double a = io.depth[k], b = io.out[k];
        sa += a; sb += b; saa += a * a; sbb += b * b; sab += a * b;
    }
    const double corr = (sab - sa * sb / m) / std::sqrt(std::max(1e-6, (saa - sa * sa / m) * (sbb - sb * sb / m)));
    if (!(corr > .55)) {
        LOG("độ sâu mới lệch hẳn số đo (%.2f), giữ bản gốc", corr);
        return false;
    }
    // Độ sâu chủ thể: trung vị trong người, hoặc quanh điểm lấy nét.
    std::vector<float> pick;
    for (int k = 0; k < PIX; k += 3) {
        const float x = (k % SIDE + .5f) / SIDE, y = (k / SIDE + .5f) / SIDE;
        float u, v;
        turn(rot, x, y, u, v);
        if (human ? io.mask[k] > .8f : std::hypot(u - tx, v - ty) < .035f) pick.push_back(io.out[k]);
    }
    const bool focus = pick.size() > 50;
    const float subject = focus ? median(pick) : 0;
    const float band = 1.7f;   // 6,5% dải độ sâu: coi như cùng khoảng cách với chủ thể
    if (focus)
        for (int k = 0; k < PIX; k++) {
            float d = io.out[k] - subject;
            const float e = std::fabs(d);
            d *= .2f + .8f * step(e, band, 3 * band);
            if (human && e < 5 * band) d *= 1 - .8f * step(io.mask[k], .5f, .9f);   // người luôn nét
            io.out[k] = subject + d;
        }
    // Ảnh đứng -> ảnh gốc: phép xoay ngược.
    const int back = (360 - rot) % 360;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float u, v;
            turn(back, (x + .5f) / w, (y + .5f) / h, u, v);
            float d = at(io.out.data(), SIDE, SIDE, u, v) - 6;
            if (sign < 0) d = 26 - d;
            depth[y * w + x] = (uint8_t)std::clamp(lo + d / gain + .5f, 0.f, 255.f);
        }
    LOG("sửa độ sâu %dx%d trên %s: %.0f ms, người %s, khớp số đo %.2f", w, h, net->gpu ? "GPU" : "CPU",
        now() - t0, human ? "có" : "không", corr);
    return true;
}
