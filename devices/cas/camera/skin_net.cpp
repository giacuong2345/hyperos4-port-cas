// Tách da mặt và da thân bằng mạng selfie_multiclass_256x256 của MediaPipe (Google, Apache 2.0),
// trọng số nén 8 bit, chạy trên CPU.
#include "skin_net.h"

#include <MNN/Interpreter.hpp>
#include <android/log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)

__asm__(".section .rodata\n.balign 64\nskin_model:\n.incbin \"skin_seg.mnn\"\nskin_model_end:\n.previous\n");
extern "C" {
__attribute__((visibility("hidden"))) extern const uint8_t skin_model[], skin_model_end[];
}

namespace {
using namespace MNN;
constexpr int SIDE = 256, PIX = SIDE * SIDE, KIND = 6, BODY = 2, FACE = 3;
std::mutex lock;
Interpreter *net;
Session *run;
bool tried;

bool ready() {   // đang giữ khoá
    if (tried) return run;
    tried = true;
    net = Interpreter::createFromBuffer(skin_model, skin_model_end - skin_model);
    if (!net) return false;
    BackendConfig b;
    b.precision = BackendConfig::Precision_Low;
    ScheduleConfig c;
    c.type = MNN_FORWARD_CPU;
    c.numThread = 4;
    c.backendConfig = &b;
    run = net->createSession(c);
    if (run) net->releaseModel();
    else LOG("không nạp được mạng tách da");
    return run;
}

// Điểm (x, y) của ảnh đã xoay ứng với điểm nào của ảnh gốc.
int from(int turn, int x, int y) {
    const int e = SIDE - 1;
    switch (turn) {
        case 1: return (e - x) * SIDE + y;
        case 2: return (e - y) * SIDE + e - x;
        case 3: return x * SIDE + e - y;
        default: return y * SIDE + x;
    }
}

// Đang giữ khoá và ready(). in: RGB 0..1; prob: điểm thô của 6 lớp, lớp 0 là nền.
bool infer(std::vector<float> &in, std::vector<float> &prob) {
    Tensor *ti = net->getSessionInput(run, nullptr), *to = net->getSessionOutput(run, nullptr);
    if (!ti || !to || ti->elementSize() < PIX * 3 || to->elementSize() < PIX * KIND) return false;
    std::unique_ptr<Tensor> hi(Tensor::create<float>({1, SIDE, SIDE, 3}, in.data(), Tensor::TENSORFLOW));
    std::unique_ptr<Tensor> ho(Tensor::create<float>({1, SIDE, SIDE, KIND}, prob.data(), Tensor::TENSORFLOW));
    return ti->copyFromHostTensor(hi.get()) && net->runSession(run) == NO_ERROR && to->copyToHostTensor(ho.get());
}
}  // namespace

bool PersonMask(const uint8_t *rgb, uint8_t *out) {
    std::lock_guard<std::mutex> g(lock);
    if (!ready()) return false;
    std::vector<float> in(PIX * 3), prob(PIX * KIND);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++)
            for (int c = 0; c < 3; c++) {
                const uint8_t *p = rgb + (y * 2 * SIDE * 2 + x * 2) * 3 + c;
                in[(y * SIDE + x) * 3 + c] = (p[0] + p[3] + p[SIDE * 6] + p[SIDE * 6 + 3]) / 1020.f;
            }
    if (!infer(in, prob)) return false;
    for (int k = 0; k < PIX; k++) {
        const float *p = &prob[k * KIND], top = *std::max_element(p, p + KIND);
        float all = 0;
        for (int c = 0; c < KIND; c++) all += std::exp(p[c] - top);
        out[k] = (uint8_t)std::lround(255 * (1 - std::exp(p[0] - top) / all));
    }
    return true;
}

void SkinPrepare() {
    std::thread([] {
        std::lock_guard<std::mutex> g(lock);
        ready();
    }).detach();
}

int SkinMask(const uint8_t *yp, int ys, const uint8_t *uv, int uvs, int w, int h, bool crFirst, float *out, int *turned) {
    if (!yp || !uv || w < SIDE || h < SIDE) return false;
    std::lock_guard<std::mutex> g(lock);
    if (!ready()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<float> rgb(PIX * 3), in(PIX * 3), prob(PIX * KIND);
    for (int j = 0; j < SIDE; j++)
        for (int i = 0; i < SIDE; i++) {
            // Trung bình một lưới điểm trong ô.
            const int x0 = (int64_t)i * w / SIDE, x1 = (int64_t)(i + 1) * w / SIDE;
            const int y0 = (int64_t)j * h / SIDE, y1 = (int64_t)(j + 1) * h / SIDE;
            const int dx = std::max(1, (x1 - x0) / 4), dy = std::max(1, (y1 - y0) / 4);
            int l = 0, b = 0, r = 0, n = 0;
            for (int y = y0; y < y1; y += dy)
                for (int x = x0; x < x1; x += dx, n++) {
                    const uint8_t *z = uv + (size_t)std::min(y / 2, h / 2 - 1) * uvs + std::min(x / 2, w / 2 - 1) * 2;
                    l += yp[(size_t)y * ys + x]; b += z[crFirst]; r += z[!crFirst];
                }
            const float Y = (float)l / n, B = (float)b / n - 128, R = (float)r / n - 128;
            float *o = &rgb[(j * SIDE + i) * 3];
            o[0] = std::clamp(Y + 1.402f * R, 0.f, 255.f) / 255;
            o[1] = std::clamp(Y - .344f * B - .714f * R, 0.f, 255.f) / 255;
            o[2] = std::clamp(Y + 1.772f * B, 0.f, 255.f) / 255;
        }
    // Mạng học trên ảnh đủ sáng: ảnh tối, ám đèn thì nó phân vân, da lem ra tường và lỗ chỗ trên tay. Chỉ bản đưa
    // cho mạng được làm sáng và gỡ bớt ám, ảnh thật không đổi.
    {
        float top[3];
        std::vector<float> v(PIX);
        for (int c = 0; c < 3; c++) {
            for (int k = 0; k < PIX; k++) v[k] = rgb[k * 3 + c];
            std::nth_element(v.begin(), v.begin() + PIX * 95 / 100, v.end());
            top[c] = std::max(v[PIX * 95 / 100], .05f);
        }
        const float all = std::max({top[0], top[1], top[2]}), gain = std::clamp(.88f / all, 1.f, 5.f);
        if (gain > 1.05f)
            for (int c = 0; c < 3; c++) {
                const float g = gain * std::min(std::sqrt(all / top[c]), 1.3f);
                for (int k = 0; k < PIX; k++) rgb[k * 3 + c] = std::min(rgb[k * 3 + c] * g, 1.f);
            }
    }
    // Máy cầm dọc thì ảnh trong bộ nhớ nằm ngang, mạng lại chỉ quen người đứng thẳng: thử cả
    // bốn chiều, lấy chiều thấy rõ da mặt nhất.
    int best = -1;
    double score = 0, face = 0;
    for (int turn = 0; turn < 4; turn++) {
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) std::copy_n(&rgb[from(turn, x, y) * 3], 3, &in[(y * SIDE + x) * 3]);
        if (!infer(in, prob)) return false;
        double sum = 0, seen = 0;
        for (int k = 0; k < PIX; k++) {
            float *p = &prob[k * KIND], top = *std::max_element(p, p + KIND), all = 0;
            for (int c = 0; c < KIND; c++) all += p[c] = std::exp(p[c] - top);
            p[BODY] /= all; p[FACE] /= all;
            if (p[FACE] > .6f) seen += p[FACE];
            if (p[BODY] > .8f) sum += .1 * p[BODY];
        }
        sum += seen;
        if (!(sum > score * 1.02)) continue;
        score = sum;
        *turned = best = turn;
        face = seen;
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                const float *p = &prob[(y * SIDE + x) * KIND];
                out[from(turn, x, y)] = p[BODY] + p[FACE];
                out[PIX + from(turn, x, y)] = p[FACE];
            }
    }
    // Mảng rời nhỏ xíu so với người trong ảnh, không phải mặt, là mạng nhầm (một đốm trên tường): bỏ.
    if (face > 200) {
        std::vector<int> run, id(PIX, -1);
        std::vector<std::vector<int>> all;
        size_t most = 0;
        for (int k0 = 0; k0 < PIX; k0++) {
            if (id[k0] >= 0 || out[k0] < .3f) continue;
            run.assign(1, k0); id[k0] = 1;
            for (size_t i = 0; i < run.size(); i++) {
                const int k = run[i], x = k % SIDE, y = k / SIDE;
                const int near[4] = {x ? k - 1 : -1, x < SIDE - 1 ? k + 1 : -1, y ? k - SIDE : -1, y < SIDE - 1 ? k + SIDE : -1};
                for (const int n : near) if (n >= 0 && id[n] < 0 && out[n] >= .3f) { id[n] = 1; run.push_back(n); }
            }
            most = std::max(most, run.size());
            all.push_back(run);
        }
        for (const auto &a : all) {
            float top = 0;
            for (const int k : a) top = std::max(top, out[PIX + k]);
            if (a.size() >= most / 50 || top >= .5f) continue;
            for (const int k : a) out[k] = out[PIX + k] = 0;
            for (const int k : a)   // cả phần mờ quanh nó
                for (int y = std::max(k / SIDE - 5, 0); y <= std::min(k / SIDE + 5, SIDE - 1); y++)
                    for (int x = std::max(k % SIDE - 5, 0); x <= std::min(k % SIDE + 5, SIDE - 1); x++)
                        if (out[y * SIDE + x] < .3f) out[y * SIDE + x] = 0;
        }
    }
    LOG("tách da: chiều %d, điểm %.0f, %.0f ms", best * 90, score,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return score <= 40 ? 0 : face > 200 ? 2 : 1;
}
