// Gọi bộ xoá phông ảnh chụp của Xiaomi 15 trên cas.
//
// Phần OpenCL của nó chạy trên Adreno 650, còn phần vốn chạy ở DSP v68 được dịch sang C lúc port
// (thư mục xi15) vì DSP của cas là v66. Độ sâu và mặt nạ người lấy từ depth.cpp.
#include "blur.h"

#include <android/log.h>
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "gpu_trial.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)
#ifndef BLUR_DIR
#define BLUR_DIR "/vendor/lib64"
#endif

int MialgoEnCodeData(uint8_t *, int, char *, int);   // libmiphone_bokeh_gpf.so

namespace {
double now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct PreParam { int model, pad; const char *json, *dir; long rest[8]; };
struct LaunchParam { const char *json; int w, h; long pad; int gainW, gainH, more[2]; long rest[8]; };
struct Image { int format, w, h, pad, pitch[4], rows[4]; long pad2[2]; uint8_t *plane[4]; int fd, pad3; long rest[3]; };
static_assert(sizeof(void *) != 8 || (offsetof(Image, plane) == 0x40 && offsetof(Image, fd) == 0x60), "");
struct Shot { int aperture, x, y, pad; long rest[10]; };
struct Images {
    Image *in, *depth; int size, pad; Image *out; int *extra; Image *gainIn, *gainOut; void *ev; float ratio; char flag, pad2[3]; long rest[8];
};
static_assert(sizeof(void *) != 8 || offsetof(Images, ratio) == 0x40, "");

struct Lib {
    int (*preLaunch)(void **, PreParam *), (*launch)(void **, LaunchParam *), (*process)(void **, Shot *, Images *);
    int (*destroy)(void **), (*preDestroy)(void **);
    bool ok;
};

const Lib &lib() {
    static const Lib l = [] {
        Lib r{};
        void *h = dlopen(BLUR_DIR "/libmiphone_capture_bokeh.so", RTLD_NOW | RTLD_LOCAL);
        if (!h) { LOG("xoá phông Xiaomi 15: %s", dlerror()); return r; }
        r.preLaunch = (decltype(r.preLaunch))dlsym(h, "MialgoCaptureBokehPreLaunch");
        r.launch = (decltype(r.launch))dlsym(h, "MialgoCaptureBokehLaunch");
        r.process = (decltype(r.process))dlsym(h, "MialgoCaptureBokehProcess");
        r.destroy = (decltype(r.destroy))dlsym(h, "MialgoCaptureBokehDestory");
        r.preDestroy = (decltype(r.preDestroy))dlsym(h, "MialgoCaptureBokehPreDestory");
        r.ok = r.preLaunch && r.launch && r.process && r.destroy && r.preDestroy;
        return r;
    }();
    return l;
}

std::mutex lock;
void *pre, *handle;
int madeW, madeH, madeLevel;
bool proven;   // đã có ảnh chạy trọn trong lần mở app này

void close() {
    if (handle) lib().destroy(&handle);
    if (pre) lib().preDestroy(&pre);
    handle = pre = nullptr;
}

bool open(int w, int h, int level) {
    if (handle && madeW == w && madeH == h && madeLevel == level) return true;
    if (handle) { lib().destroy(&handle); handle = nullptr; }
    if (!pre) {
        PreParam p{};
        p.json = BLUR_DIR "/dualcam_prebokeh_params_pro.json";
        p.dir = BLUR_DIR;
        if (const int rc = lib().preLaunch(&pre, &p)) { LOG("xoá phông Xiaomi 15: PreLaunch %d", rc); pre = nullptr; return false; }
    }
    // Đường tính này của Xiaomi 15 không xét khẩu độ, chỉ có mức mờ tối đa trong tệp thông số; make.py tạo
    // sẵn mỗi mức một tệp.
    char json[128];
    snprintf(json, sizeof json, BLUR_DIR "/cas_bokeh_%d.json", level);
    LaunchParam q{};
    q.json = json;
    q.w = w; q.h = h;
    if (const int rc = lib().launch(&handle, &q)) { LOG("xoá phông Xiaomi 15: Launch %d", rc); handle = nullptr; return false; }
    madeW = w; madeH = h; madeLevel = level;
    return true;
}

// Khối độ sâu đúng định dạng thư viện đọc: từng phần có tên, rồi mã hoá như bản gốc của cas.
std::vector<uint8_t> pack(const BlurImage &in, const BlurDepth &d, int rot, int x, int y) {
    const int n = d.w * d.h, info = 0x140;
    size_t size = 0x20 + 0x14 + info + 0x14 + n + 2 * (0x1c + n) + 64;
    size = (size + 255) & ~(size_t)255;
    std::vector<uint8_t> b(size);
    size_t o = 0x20;
    auto put = [&](size_t at, int v) { memcpy(&b[at], &v, 4); };
    auto tag = [&](const char *t) { memcpy(&b[o], t, strlen(t)); };
    tag("MCINTERFACE");
    put(o + 0x10, 0x104);
    const size_t q = o + 0x14;
    put(q, d.w); put(q + 4, d.h); put(q + 8, in.w); put(q + 0xc, in.h);
    put(q + 0x20, rot);
    // Khung mặt chỉ dùng để chọn đường cong theo cỡ mặt; mặt lớn thì độ mờ lên tới mức tối đa ở trên.
    const int side = std::min(1200, std::min(in.w, in.h) / 2);
    put(q + 0x2c, std::clamp(x - side / 2, 0, in.w - side)); put(q + 0x30, std::clamp(y - side / 2, 0, in.h - side));
    put(q + 0x34, side); put(q + 0x38, side);
    put(q + 0x4c, 1);                       // tính theo tiêu cự và mặt, không cần thông số hai ống kính
    const float focal = 48;
    memcpy(&b[q + 0xe4], &focal, 4);
    o = q + info;
    tag("MCBOKEHDEPTH");
    put(o + 0x10, n);
    memcpy(&b[o + 0x14], d.depth, n);
    o += 0x14 + n;
    if (d.person)
        for (const char *t : {"MCBOKEHAIMASK", "MCBOKEHMIMASK"}) {
            tag(t);
            put(o + 0x10, d.w); put(o + 0x14, d.h); put(o + 0x18, n);
            memcpy(&b[o + 0x1c], d.person, n);
            o += 0x1c + n;
        }
    static char key[] = "91310104MA1FRF5J8GXMDSSFZczyd16";
    MialgoEnCodeData(b.data(), (int)size, key, 32);
    return b;
}

// Trung bình độ sáng theo ô lưới: xoá phông không đổi độ sáng từng vùng lớn, GPU tính sai thì đổi.
bool plausible(const BlurImage &a, const BlurImage &b) {
    constexpr int GX = 12, GY = 12;
    float sum = 0, worst = 0;
    for (int j = 0; j < GY; j++)
        for (int i = 0; i < GX; i++) {
            int s = 0, t = 0, c = 0;
            for (int y = a.h * j / GY; y < a.h * (j + 1) / GY; y += 9)
                for (int x = a.w * i / GX; x < a.w * (i + 1) / GX; x += 9, c++) {
                    s += a.data[(size_t)y * a.stride + x];
                    t += b.data[(size_t)y * b.stride + x];
                }
            const float e = std::fabs((float)(s - t)) / c;
            sum += e;
            worst = std::max(worst, e);
        }
    if (sum / (GX * GY) < 7 && worst < 60) return true;
    LOG("xoá phông Xiaomi 15: ảnh ra lạ (%.1f, %.1f), dùng bộ gốc", sum / (GX * GY), worst);
    return false;
}

// Chủ thể rộng gấp đôi vùng mẫu quanh (x, y) thì giữ điểm đó, không thì dời vào giữa phần người gần nhất.
void focus(const BlurDepth &d, float &x, float &y) {
    if (!d.person) return;
    auto solid = [&](int cx, int cy) {
        const int r = std::max(4, std::min(d.w, d.h) / 40);
        if (cx < r || cy < r || cx >= d.w - r || cy >= d.h - r) return false;
        for (int j = -r; j <= r; j += 2)
            for (int i = -r; i <= r; i += 2)
                if (d.person[(cy + j) * d.w + cx + i] < 230) return false;
        return true;
    };
    if (solid((int)(x * d.w), (int)(y * d.h))) return;
    float best = 1e9f, bx = x, by = y;
    for (int cy = 0; cy < d.h; cy += 6)
        for (int cx = 0; cx < d.w; cx += 6) {
            const float dx = (float)cx / d.w - x, dy = (float)cy / d.h - y, e = dx * dx + dy * dy;
            if (e < best && solid(cx, cy)) { best = e; bx = (float)cx / d.w; by = (float)cy / d.h; }
        }
    x = bx; y = by;
}

bool run(const BlurImage &in, const BlurImage &out, const BlurDepth &d, int rot, int aperture, float x, float y) {
    const double t = now();
    aperture = std::clamp(aperture, 0, 24);
    const int level = 8 * (int)std::lround(10 * (1 - .7 * std::pow(aperture / 24., 1.5)));   // f/1.0: 80, f/4: 64, f/16: 24
    focus(d, x, y);
    const int px = std::clamp((int)(x * in.w), 0, in.w - 1), py = std::clamp((int)(y * in.h), 0, in.h - 1);
    std::vector<uint8_t> blob = pack(in, d, rot, px, py);
    if (!open(in.w, in.h, level)) return false;
    const double t1 = now();
    auto image = [](const BlurImage &i) {
        Image r{};
        r.format = i.crFirst ? 2001 : 2000;
        r.w = i.w; r.h = i.h;
        r.pitch[0] = r.pitch[1] = i.stride;
        r.rows[0] = i.h; r.rows[1] = i.h / 2;
        r.plane[0] = i.data; r.plane[1] = i.data + (size_t)i.stride * i.h;
        return r;
    };
    Image a = image(in), b = image(out), c{};
    c.format = 1000; c.w = c.pitch[0] = (int)blob.size(); c.h = c.rows[0] = 1; c.plane[0] = blob.data();
    int extra[16] = {};
    Shot s{};
    s.aperture = aperture; s.x = px; s.y = py;
    Images m{};
    m.in = &a; m.depth = &c; m.size = (int)blob.size(); m.out = &b; m.extra = extra; m.ratio = 1;
    const int rc = lib().process(&handle, &s, &m);
    LOG("xoá phông Xiaomi 15: %dx%d, khẩu độ số %d (mức %d), xoay %d, nét tại %.2f,%.2f, kết quả %d, %.0f + %.0f ms", in.w, in.h,
        aperture, level, rot, x, y, rc, t1 - t, now() - t1);
    if (rc) close();   // lần sau dựng lại từ đầu
    return !rc && plausible(in, out);
}
}  // namespace

bool BlurXi15(const BlurImage &in, const BlurImage &out, const BlurDepth &d, int rot, int aperture, float x, float y) {
    if (in.w < 1024 || in.h < 1024 || in.w != out.w || in.h != out.h || (in.w | in.h) & 1 || in.crFirst != out.crFirst ||
        in.stride < in.w || out.stride < out.w || !in.data || !out.data || in.data == out.data) return false;
    std::lock_guard<std::mutex> g(lock);
    if (!lib().ok) return false;
    if (proven) return run(in, out, d, rot, aperture, x, y);
    GpuTrial t(STATE_DIR "/cas_blur_gpu");
    if (!t) { LOG("xoá phông Xiaomi 15 từng làm sập app, dùng bộ gốc"); return false; }
    return proven = run(in, out, d, rot, aperture, x, y);
}

void BlurClose() {
    std::lock_guard<std::mutex> g(lock);
    close();
}
