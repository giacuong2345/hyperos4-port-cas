// EnhanceCpu viết lại bằng OpenCL. libOpenCL nạp lúc chạy; máy từ chối thì dùng CPU.
// Trước lần dùng đầu tự thử trên một ảnh nhỏ và so với CPU, lệch là bỏ GPU cho tới khi mở lại camera.
// GPU làm sập app thì bỏ hẳn, xem gpu_trial.h.
#include "enhance_gpu.h"
#include "gpu_trial.h"

#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)
#else
#include <cstdio>
#define LOG(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#endif

namespace {
const int PAD = 5, TILE = 512;

const char *const SOURCE = R"CL(
#define PAD 5
#pragma OPENCL FP_CONTRACT ON
inline float ss(float x, float a, float b) { x = clamp((x - a) / (b - a), 0.f, 1.f); return x * x * (3 - 2 * x); }

kernel void across(global const uchar *src, global half *tmp, int ys, int w, int h, int y0) {
    const int x = get_global_id(0), j = get_global_id(1);
    global const uchar *s = src + clamp(y0 - PAD + j, 0, h - 1) * ys;
    #define S(i) convert_float(s[clamp(x + (i), 0, w - 1)])
    vstore_half(.28f * S(0) + .22f * (S(-1) + S(1)) + .11f * (S(-2) + S(2)) + .03f * (S(-3) + S(3)), j * w + x, tmp);
    #undef S
}

kernel void detail(global const uchar *src, global const half *tmp, global half *det, int ys, int w, int h, int y0) {
    const int x = get_global_id(0), j = get_global_id(1), k = j * w + x;
    #define T(i) vload_half(k + (i) * w, tmp)
    const float s = src[clamp(y0 - PAD + j, 0, h - 1) * ys + x];
    vstore_half(s - (.28f * T(0) + .22f * (T(-1) + T(1)) + .11f * (T(-2) + T(2)) + .03f * (T(-3) + T(3))), k, det);
    #undef T
}

kernel void amount(global const half *det, global half *act, int w) {
    const int k = get_global_id(1) * w + get_global_id(0);
    float a = 0;
    for (int i = -2; i <= 2; i++) a += fabs(vload_half(k + i * w, det));
    vstore_half(a, k, act);
}

// Trung bình dọc theo sợi, xem glide() trong enhance.cpp
inline float glide(global const uchar *s, int ys, int w, int h, int x, int y, float2 t) {
    const float len = sqrt(dot(t, t)), here = s[y * ys + x];
    if (len < .05f) return here;
    t /= len;
    const float c = sqrt(max(.5f * (1 + t.x), 0.f)), n = copysign(sqrt(max(.5f * (1 - t.x), 0.f)), t.y);
    float sum = .28f * here;
    #define P(j, k) convert_float(s[clamp(y + (k), 0, h - 1) * ys + clamp(x + (j), 0, w - 1)])
    for (int i = 1; i <= 2; i++) {
        const float u = i * 1.3f * c, v = i * 1.3f * n, fx = u - floor(u), fy = v - floor(v);
        const int dx = (int)floor(u), dy = (int)floor(v);
        const float a = (P(dx, dy) + P(-dx, -dy)) * (1 - fx) + (P(dx + 1, dy) + P(-dx - 1, -dy)) * fx;
        const float b = (P(dx, dy + 1) + P(-dx, -dy - 1)) * (1 - fx) + (P(dx + 1, dy + 1) + P(-dx - 1, -dy - 1)) * fx;
        sum += (i == 1 ? .23f : .13f) * (a * (1 - fy) + b * fy);
    }
    #undef P
    return sum;
}

kernel void finish(global const uchar *src, global const half *det, global const half *act, global const float *lc,
                   global const float *keep, global const float *strand, global const float2 *turn, constant float *curve, constant float *calm, global uchar *out, int ys, int w, int h, int y0,
                   int q, int W, int H, float lo, float hi, float power, float grain, float fine) {
    const int x = get_global_id(0), y = y0 + get_global_id(1), k = (y - y0 + PAD) * w;
    const float u = clamp((x + .5f) / q - .5f, 0.f, W - 1.001f), v = clamp((y + .5f) / q - .5f, 0.f, H - 1.001f);
    const int i = (int)u, o = (int)v * W + i;
    const float f = u - i, g = v - (int)v;
    const float add0 = mix(mix(lc[o], lc[o + 1], f), mix(lc[o + W], lc[o + W + 1], f), g);
    const float kp = mix(mix(keep[o], keep[o + 1], f), mix(keep[o + W], keep[o + W + 1], f), g);
    const float st = mix(mix(strand[o], strand[o + 1], f), mix(strand[o + W], strand[o + W + 1], f), g);
    float a = 0;
    for (int d = -2; d <= 2; d++) a += vload_half(k + clamp(x + d, 0, w - 1), act);
    a *= .04f;
    const float real = max(ss(a, lo, hi), .8f * st);
    const float gain = power * real * (1 - .75f * ss(a, 6.5f, 17)) * kp - calm[src[y * ys + x]] * (1 - real) * (1 - st);
    const int l = max(x - 1, 0), e = min(x + 1, w - 1), row = y * ys;
    const float c = src[row + x];
    // điểm ảnh trừ trung bình chín ô (1 2 1): gần như chỉ còn nét mảnh nhất
    #define R(j) convert_float3((uchar3)(src[clamp(y + (j), 0, h - 1) * ys + l], src[clamp(y + (j), 0, h - 1) * ys + x], src[clamp(y + (j), 0, h - 1) * ys + e]))
    const float3 near = R(-1) + 2 * R(0) + R(1);
    #undef R
    const float thin = fine * real * (1 - .8f * ss(a, 5, 14)) * kp * kp * (c - (near.x + 2 * near.y + near.z) * .0625f);
    float add = clamp(vload_half(k + x, det) * gain + thin, -14.f, 11.f);
    const float along = grain * st;
    if (along > .02f)
        add += along * (glide(src, ys, w, h, x, y, mix(mix(turn[o], turn[o + 1], f), mix(turn[o + W], turn[o + W + 1], f), g)) - src[y * ys + x]);
    const float s1 = src[row + l], s2 = src[row + e], s3 = src[max(y - 1, 0) * ys + x], s4 = src[min(y + 1, h - 1) * ys + x];
    const float mx = max(max(max(s1, s2), max(s3, s4)), c), mn = min(min(min(s1, s2), min(s3, s4)), c);
    const float t = clamp(c + add, mn - 5 * (1 - ss(mx, 212, 238)), mx + 4) + add0 + curve[(int)c] * kp;
    out[y * w + x] = (uchar)clamp(t + .5f, 0.f, 255.f);
}

kernel void colour(global const uchar *uv, global const uchar *luma, global const float *keep, constant float *night, constant float *calm,
                   global const char *table, global uchar *out, int uvs, int w, int h, int q, int W, int H, int cb) {
    const int i = get_global_id(0), x = i * 2, y = get_global_id(1);
    const uchar L = luma[y * 2 * w + x];
    float2 c = convert_float2(vload2(0, uv + y * uvs + x));
    if (cb) c = c.yx;
    float3 s = (float3)(c, 1);
    for (int j = -2; j <= 2; j++)
        for (int n = -2; n <= 2; n++) {
            if (!j && !n) continue;
            const int X = clamp(i + n * 2, 0, w / 2 - 1) * 2, V = clamp(y + j * 2, 0, h / 2 - 1);
            float2 t = convert_float2(vload2(0, uv + V * uvs + X));
            if (cb) t = t.yx;
            const float d = (float)luma[V * 2 * w + X] - L;
            const float a = 1 / (1 + dot(t - c, t - c) * .04f + d * d * .008f);
            s += (float3)(t, 1) * a * a;
        }
    c += (s.xy / s.z - c) * calm[L];
    const int2 o = convert_int2(c + .5f);
    const int at = (o.x * 256 + o.y) * 2;
    const float2 p = convert_float2(vload2(0, table + at)), e = convert_float2(vload2(0, table + at + 131072));
    const float k = keep[min(y * 2 / q, H - 1) * W + min(x / q, W - 1)] / 8, n = ((x * 97 + y * 57) & 255) / 256.f;
    c = clamp(c + (p + (e - p) * night[L]) * k + n, 0.f, 255.f);
    vstore2(convert_uchar2(cb ? c.yx : c), 0, out + y * uvs + x);
}
)CL";

#define FUNCS(F) F(clGetPlatformIDs) F(clGetDeviceIDs) F(clGetDeviceInfo) F(clCreateContext) F(clCreateCommandQueue) \
    F(clCreateProgramWithSource) F(clBuildProgram) F(clCreateKernel) F(clCreateBuffer) F(clSetKernelArg) \
    F(clEnqueueNDRangeKernel) F(clEnqueueReadBuffer) F(clFlush) F(clFinish) F(clReleaseMemObject)
#define DECL(f) decltype(&::f) f = nullptr;
struct Api { FUNCS(DECL) } cl;

struct Gpu {
    cl_context ctx = nullptr;
    cl_command_queue queue = nullptr;
    cl_kernel across = nullptr, detail = nullptr, amount = nullptr, finish = nullptr, colour = nullptr;
};

bool open(Gpu &g) {
    void *lib = nullptr;
    for (const char *n : {"libOpenCL.so", "libOpenCL.so.1"})
        if ((lib = dlopen(n, RTLD_NOW | RTLD_LOCAL))) break;
    if (!lib) return false;
#define LOAD(f) if (!(cl.f = reinterpret_cast<decltype(cl.f)>(dlsym(lib, #f)))) return false;
    FUNCS(LOAD)
    cl_platform_id p;
    cl_device_id d;
    cl_int e;
    cl_uint n = 0;
    if (cl.clGetPlatformIDs(1, &p, &n) || !n) return false;
#ifdef __ANDROID__
    const cl_device_type type = CL_DEVICE_TYPE_GPU;
#else
    const cl_device_type type = CL_DEVICE_TYPE_ALL;
#endif
    if (cl.clGetDeviceIDs(p, type, 1, &d, &n) || !n) return false;
    g.ctx = cl.clCreateContext(nullptr, 1, &d, nullptr, nullptr, &e);
    if (e) return false;
    g.queue = cl.clCreateCommandQueue(g.ctx, d, 0, &e);
    if (e) return false;
    const char *s = SOURCE;
    cl_program prog = cl.clCreateProgramWithSource(g.ctx, 1, &s, nullptr, &e);
    if (e || cl.clBuildProgram(prog, 1, &d, "-cl-mad-enable", nullptr, nullptr)) return false;
    auto get = [&](cl_kernel &k, const char *name) { k = cl.clCreateKernel(prog, name, &e); return !e; };
    return get(g.across, "across") && get(g.detail, "detail") && get(g.amount, "amount") && get(g.finish, "finish") && get(g.colour, "colour");
}

template <class... A> bool set(cl_kernel k, const A &...a) {
    cl_uint i = 0;
    cl_int e = 0;
    ((e |= cl.clSetKernelArg(k, i++, sizeof(a), &a)), ...);
    return !e;
}

struct Mem {
    std::vector<cl_mem> all;
    ~Mem() { for (cl_mem m : all) cl.clReleaseMemObject(m); }
    cl_mem make(cl_context c, cl_mem_flags f, size_t n, const void *from = nullptr) {
        cl_int e;
        cl_mem m = cl.clCreateBuffer(c, f | (from ? CL_MEM_COPY_HOST_PTR : 0), n, const_cast<void *>(from), &e);
        if (e || !m) return nullptr;
        all.push_back(m);
        return m;
    }
};

bool run(const Gpu &g, const EnhanceJob &j) {
    const size_t N = (size_t)j.W * j.H * 4, strip = (size_t)j.w * (TILE + 2 * PAD) * 2, area = (size_t)j.w * j.h;
    const size_t uvn = (size_t)j.uvs * (j.h / 2 - 1) + j.w;
    Mem m;
    const cl_mem src = m.make(g.ctx, CL_MEM_READ_ONLY, (size_t)j.ys * (j.h - 1) + j.w, j.y), uv = m.make(g.ctx, CL_MEM_READ_ONLY, uvn, j.uv), uvo = m.make(g.ctx, CL_MEM_READ_WRITE, uvn);
    const cl_mem lc = m.make(g.ctx, CL_MEM_READ_ONLY, N, j.lc), keep = m.make(g.ctx, CL_MEM_READ_ONLY, N, j.keep), strand = m.make(g.ctx, CL_MEM_READ_ONLY, N, j.strand), turn = m.make(g.ctx, CL_MEM_READ_ONLY, 2 * N, j.turn);
    const cl_mem curve = m.make(g.ctx, CL_MEM_READ_ONLY, 1024, j.curve), night = m.make(g.ctx, CL_MEM_READ_ONLY, 1024, j.night);
    const cl_mem calm = m.make(g.ctx, CL_MEM_READ_ONLY, 1024, j.calm), calmC = m.make(g.ctx, CL_MEM_READ_ONLY, 1024, j.calmC);
    const cl_mem table = m.make(g.ctx, CL_MEM_READ_ONLY, 4 * 65536, j.table), out = m.make(g.ctx, CL_MEM_READ_WRITE | CL_MEM_ALLOC_HOST_PTR, area);
    const cl_mem tmp = m.make(g.ctx, CL_MEM_READ_WRITE, strip), det = m.make(g.ctx, CL_MEM_READ_WRITE, strip), act = m.make(g.ctx, CL_MEM_READ_WRITE, strip);
    if (m.all.size() != 16) return false;
    auto go = [&](cl_kernel k, size_t from, size_t w, size_t h) {
        const size_t o[2] = {0, from}, s[2] = {w, h};
        return !cl.clEnqueueNDRangeKernel(g.queue, k, 2, o, s, nullptr, 0, nullptr, nullptr);
    };
    const size_t w = j.w;
    bool ok = true;
    for (int y0 = 0; y0 < j.h && ok; y0 += TILE) {   // từng dải để khung ngắm chen vào vẽ được
        const size_t n = std::min(TILE, j.h - y0);
        ok = set(g.across, src, tmp, j.ys, j.w, j.h, y0) && go(g.across, 0, w, n + 2 * PAD) &&
             set(g.detail, src, tmp, det, j.ys, j.w, j.h, y0) && go(g.detail, 3, w, n + 2 * PAD - 6) &&
             set(g.amount, det, act, j.w) && go(g.amount, PAD, w, n) &&
             set(g.finish, src, det, act, lc, keep, strand, turn, curve, calm, out, j.ys, j.w, j.h, y0, j.q, j.W, j.H, j.lo, j.hi, j.power, j.grain, j.fine) &&
             go(g.finish, 0, w, n) && !cl.clFlush(g.queue);
    }
    for (int y0 = 0; y0 < j.h / 2 && ok; y0 += TILE)
        ok = set(g.colour, uv, out, keep, night, calmC, table, uvo, j.uvs, j.w, j.h, j.q, j.W, j.H, j.cb) &&
             go(g.colour, y0, w / 2, std::min(TILE, j.h / 2 - y0)) && !cl.clFlush(g.queue);
    // Đọc hết ra bản riêng rồi mới ghi vào ảnh: lỗi giữa chừng thì ảnh vẫn nguyên.
    std::vector<uint8_t> y(ok ? area : 0), c(ok ? uvn : 0);
    ok = ok && !cl.clEnqueueReadBuffer(g.queue, out, CL_TRUE, 0, area, y.data(), 0, nullptr, nullptr) &&
         !cl.clEnqueueReadBuffer(g.queue, uvo, CL_TRUE, 0, uvn, c.data(), 0, nullptr, nullptr);
    if (cl.clFinish(g.queue) || !ok) return false;
    for (int i = 0; i < j.h; i++) memcpy(j.y + (size_t)i * j.ys, &y[(size_t)i * w], w);
    for (int i = 0; i < j.h / 2; i++) memcpy(j.uv + (size_t)i * j.uvs, &c[(size_t)i * j.uvs], w & ~(size_t)1);
    return true;
}

bool same(const Gpu &g) {
    const int w = 520, h = 1030, s = 544, W = w / 2, H = h / 2;
    std::vector<uint8_t> y((size_t)s * h), c((size_t)s * h / 2);
    unsigned r = 1;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < s; i++) {
            r = r * 1103515245 + 12345;
            y[(size_t)j * s + i] = (uint8_t)std::clamp(120 + 70 * std::sin(i * .05 + j * .02) + ((i / 40 + j / 40) & 1) * 45 + (int)(r >> 28) - 8, 0., 255.);
        }
    for (size_t i = 0; i < c.size(); i++) c[i] = (uint8_t)(128 + 60 * std::sin(i * .013));
    std::vector<float> lc((size_t)W * H), keep(lc.size()), strand(lc.size()), turn(2 * lc.size()), curve(256), night(256), calm(256);
    for (size_t i = 0; i < lc.size(); i++) { lc[i] = 8 * std::sin(i * .01f); keep[i] = .6f + .4f * std::cos(i * .003f); strand[i] = std::max(0.f, std::sin(i * .007f)); turn[2 * i] = std::cos(i * .0004f); turn[2 * i + 1] = std::sin(i * .0004f); }
    for (int i = 0; i < 256; i++) { curve[i] = 3 * std::sin(i * .05f); night[i] = i / 255.f; calm[i] = 1 - i / 300.f; }
    std::vector<int8_t> table(4 * 65536);
    for (size_t i = 0; i < table.size(); i++) table[i] = (int8_t)(100 * std::sin((i >> 9) * .05f + (i & 510) * .02f + (i & 1) + (i >> 17)));
    std::vector<uint8_t> y2(y), c2(c);
    EnhanceJob j{y.data(), s, c.data(), s, w, h, 1, 2, W, H, lc.data(), keep.data(), strand.data(), turn.data(), .8f, 1.8f, 5, .9f, .7f, curve.data(), night.data(), calm.data(), calm.data(), table.data()};
    if (!run(g, j)) return false;
    j.y = y2.data(); j.uv = c2.data();
    EnhanceCpu(j);
    int worst = 0;
    size_t off = 0;
    for (size_t i = 0; i < y.size(); i++) { const int d = std::abs(y[i] - y2[i]); worst = std::max(worst, d); off += d > 1; }
    for (size_t i = 0; i < c.size(); i++) worst = std::max(worst, std::abs(c[i] - c2[i]));
    LOG("GPU so với CPU: lệch nhiều nhất %d, %zu điểm quá 1", worst, off);
    return worst <= 3 && off < y.size() / 1000;
}

std::mutex lock;
int state;   // 0 chưa dựng, 1 dùng được, -1 bỏ
Gpu gpu;

bool ready() {   // đang giữ lock
    if (!state) {
        GpuTrial t(STATE_DIR "/cas_enhance_gpu");
        if (!t) LOG("làm nét, màu: GPU từng làm sập app hoặc không ghi được dấu");
        state = t && open(gpu) && same(gpu) ? 1 : -1;
        LOG("làm nét, màu chạy bằng %s", state > 0 ? "GPU" : "CPU");
    }
    return state > 0;
}
}  // namespace

bool EnhanceGpu(const EnhanceJob &j) {
    std::lock_guard<std::mutex> l(lock);
    if (!ready()) return false;
    // Ảnh thật đầu tiên lớn hơn ảnh thử nhiều nên canh thêm lần nữa, bằng tệp dấu riêng.
    static bool proven;
    if (proven ? run(gpu, j) : [&] { GpuTrial t(STATE_DIR "/cas_enhance_gpu_photo"); return t && run(gpu, j); }())
        return proven = true;
    state = -1;
    LOG("GPU báo lỗi, chuyển sang CPU");
    return false;
}

void EnhanceWarm() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread([] { std::lock_guard<std::mutex> l(lock); ready(); }).detach(); });
}
