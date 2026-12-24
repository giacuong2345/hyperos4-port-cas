// Gộp loạt ảnh khi zoom, thay cho bộ siêu phân giải gốc (gốc làm nét quá tay, viền đen, còn nhiều hạt).
//
// 1. Chọn ảnh nét nhất làm gốc.
// 2. Tìm độ lệch của từng ảnh so với ảnh gốc: dịch chuyển thô, rồi biến dạng affine trên tháp ảnh,
//    cuối cùng là độ lệch riêng từng ô, đo tới phần nhỏ của điểm ảnh.
// 3. Cộng dồn vào lưới dày hơn. Tay rung làm mỗi ảnh lấy mẫu ở một chỗ hơi khác, nên lưới dày có chi
//    tiết thật. Chỗ có vật chuyển động thì ảnh lệch bị loại.
// 4. Lọc phần nhiễu còn lại theo mức nhiễu đo được, khôi phục nét có giới hạn viền, phóng ra cỡ đích.
//
// Cách làm dựa theo bài "Handheld Multi-Frame Super-Resolution" (Wronski và cộng sự, 2019), làm trên
// ảnh YUV thay cho RAW.
#include "merge.h"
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
const char *const SOURCE = R"CL(
#pragma OPENCL FP_CONTRACT ON
inline float ss(float x, float a, float b) { x = clamp((x - a) / (b - a), 0.f, 1.f); return x * x * (3 - 2 * x); }
inline float at(global const half *p, int w, int h, float2 q) {
    q = clamp(q, (float2)(0), (float2)(w - 1.001f, h - 1.001f));
    const int x = (int)q.x, y = (int)q.y, k = y * w + x;
    const float f = q.x - x, g = q.y - y;
    return mix(mix(vload_half(k, p), vload_half(k + 1, p), f), mix(vload_half(k + w, p), vload_half(k + w + 1, p), f), g);
}
// Độ lệch ở điểm p, nội suy từ lưới ô
inline float2 flow(global const float2 *g, int gw, int gh, float tile, float2 p) {
    p = clamp(p / tile - .5f, (float2)(0), (float2)(gw - 1.001f, gh - 1.001f));
    const int x = (int)p.x, y = (int)p.y, k = y * gw + x;
    const float f = p.x - x, e = p.y - y;
    return mix(mix(g[k], g[k + 1], f), mix(g[k + gw], g[k + gw + 1], f), e);
}

kernel void load(global const uchar *src, global half *out, int stride, int w, int h) {
    const int x = get_global_id(0), y = get_global_id(1), l = max(x - 1, 0), r = min(x + 1, w - 1);
    float s = 0;
    for (int j = -1; j <= 1; j++) {
        global const uchar *p = src + clamp(y + j, 0, h - 1) * stride;
        s += (j ? 1 : 2) * (p[l] + 2.f * p[x] + p[r]);
    }
    vstore_half(s / 16, y * w + x, out);
}

kernel void down(global const half *in, global half *out, int w, int h) {
    const int x = get_global_id(0) * 2, y = get_global_id(1) * 2, W = w / 2;
    const float k[4] = {.125f, .375f, .375f, .125f};
    float s = 0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++)
            s += k[i] * k[j] * vload_half(clamp(y + j - 1, 0, h - 1) * w + clamp(x + i - 1, 0, w - 1), in);
    vstore_half(s, y / 2 * W + x / 2, out);
}

// Tổng cho phép đo độ lệch Lucas-Kanade trong từng ô: xx, xy, yy, xt, yt, tt, độ sáng, số điểm
kernel void lk(global const half *ref, global const half *cur, global const float2 *disp, global float8 *out,
               int w, int h, int tile, int win, int step) {
    const int tx = get_global_id(0), ty = get_global_id(1), k = ty * get_global_size(0) + tx;
    const float2 d = disp[k];
    const int cx = tx * tile + tile / 2, cy = ty * tile + tile / 2;
    float8 s = 0;
    for (int y = max(cy - win, 1); y < min(cy + win, h - 1); y += step)
        for (int x = max(cx - win, 1); x < min(cx + win, w - 1); x += step) {
            const float2 q = (float2)(x, y) + d;
            if (q.x < 0 || q.y < 0 || q.x > w - 1 || q.y > h - 1) continue;
            const int i = y * w + x;
            const float r = vload_half(i, ref);
            const float gx = (vload_half(i + 1, ref) - vload_half(i - 1, ref)) * .5f, gy = (vload_half(i + w, ref) - vload_half(i - w, ref)) * .5f;
            const float t = at(cur, w, h, q) - r;
            s += (float8)(gx * gx, gx * gy, gy * gy, gx * t, gy * t, t * t, r, 1);
        }
    out[k] = s;
}

// Mức khác biệt so với ảnh gốc, tính theo số lần nhiễu, ở nửa độ phân giải
kernel void differ(global const half *ref, global const half *cur, global const float2 *disp, global half *out,
                   constant float *var, int w, int h, int gw, int gh, float tile, float gain) {
    const int x = get_global_id(0) * 2, y = get_global_id(1) * 2, i = y * w + x;
    const float2 p = (float2)(x, y);
    const float r = vload_half(i, ref), c = at(cur, w, h, p + flow(disp, gw, gh, tile, p + .5f)) * gain;
    const int a = max(x - 1, 0) - x, b = min(x + 1, w - 1) - x, u = (max(y - 1, 0) - y) * w, v = (min(y + 1, h - 1) - y) * w;
    const float p1 = vload_half(i + a, ref), p2 = vload_half(i + b, ref), p3 = vload_half(i + u, ref), p4 = vload_half(i + v, ref);
    const float edge = max(max(p1, p2), max(p3, p4)) - min(min(p1, p2), min(p3, p4));
    vstore_half((r - c) * (r - c) / (var[(int)clamp(r, 0.f, 255.f)] + .010f * edge * edge), (y / 2) * (w / 2) + x / 2, out);
}

kernel void trust(global const half *in, global half *out, int w, int h) {
    const int x = get_global_id(0), y = get_global_id(1);
    float s = 0, m = 0;
    for (int j = -2; j <= 2; j++)
        for (int i = -2; i <= 2; i++) {
            const float e = min(vload_half(clamp(y + j, 0, h - 1) * w + clamp(x + i, 0, w - 1), in), 30.f);
            s += e;
            if (abs(i) < 2 && abs(j) < 2) m += e;
        }
    vstore_half(1 - ss(max(s / 25, m / 14), 1.8f, 4.0f), y * w + x, out);
}

kernel void add_y(global const uchar *src, global const float2 *disp, global const half *ok, global float2 *acc,
                  int stride, int w, int h, int gw, int gh, float tile, int left, int top, float sx, float sy,
                  int GW, float sharp, float weight, float gain) {
    const int x = get_global_id(0), y = get_global_id(1), k = y * GW + x;
    const float2 p = (float2)((x + .5f) * sx + left, (y + .5f) * sy + top);        // toạ độ trong ảnh gốc, mép là 0
    const float2 q = p + flow(disp, gw, gh, tile, p) - .5f;
    const float o = weight * at(ok, w / 2, h / 2, (p - 1) * .5f);
    if (o < .01f) return;
    const int cx = (int)floor(q.x + .5f), cy = (int)floor(q.y + .5f);
    float s = 0, t = 0;
    if (cx < 1 || cy < 1 || cx > w - 2 || cy > h - 2) {
        if (cx < 0 || cy < 0 || cx > w - 1 || cy > h - 1) return;
        s = src[cy * stride + cx]; t = 1;
    } else {
        const float2 f = q - (float2)(cx, cy);
        const float3 ax = exp(-sharp * (float3)((f.x + 1) * (f.x + 1), f.x * f.x, (f.x - 1) * (f.x - 1)));
        const float3 ay = exp(-sharp * (float3)((f.y + 1) * (f.y + 1), f.y * f.y, (f.y - 1) * (f.y - 1)));
        global const uchar *c = src + (cy - 1) * stride + cx - 1;
        s += ay.x * dot(ax, convert_float3(vload3(0, c)));
        s += ay.y * dot(ax, convert_float3(vload3(0, c + stride)));
        s += ay.z * dot(ax, convert_float3(vload3(0, c + 2 * stride)));
        t = (ax.x + ax.y + ax.z) * (ay.x + ay.y + ay.z);
    }
    acc[k] += (float2)(s * gain, t) * o;
}

// Màu ở nửa độ phân giải của lưới, lọc rộng hơn độ sáng
kernel void add_uv(global const uchar *src, global const float2 *disp, global const half *ok, global float4 *acc,
                   int stride, int w, int h, int gw, int gh, float tile, int left, int top, float sx, float sy,
                   int GW, float sharp, float weight) {
    const int x = get_global_id(0), y = get_global_id(1), k = y * GW + x;
    const float2 p = (float2)((x + .5f) * 2 * sx + left, (y + .5f) * 2 * sy + top);
    const float2 q = (p + flow(disp, gw, gh, tile, p)) * .5f - .5f;
    const float o = weight * at(ok, w / 2, h / 2, (p - 1) * .5f);
    if (o < .01f) return;
    const int cx = (int)floor(q.x + .5f), cy = (int)floor(q.y + .5f);
    float2 s = 0;
    float t = 0;
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            const float2 e = q - (float2)(cx + i, cy + j);
            const float a = exp(-sharp * dot(e, e));
            s += a * convert_float2(vload2(clamp(cx + i, 0, w / 2 - 1), src + clamp(cy + j, 0, h / 2 - 1) * stride));
            t += a;
        }
    acc[k] += (float4)(s, t, 0) * o;
}

// Ảnh trung bình, và phương sai nhiễu còn lại (số lần cộng ít thì còn nhiều nhiễu)
kernel void mean(global const float2 *acc, global half *out) {
    const int k = get_global_id(0);
    vstore_half(acc[k].x / max(acc[k].y, 1e-4f), k, out);
}

kernel void blur(global const half *in, global half *out, int w, int h, int dx, int dy, float c0, float c1, float c2, float c3) {
    const int x = get_global_id(0), y = get_global_id(1);
    const float c[4] = {c0, c1, c2, c3};
    float s = c0 * vload_half(y * w + x, in);
    for (int i = 1; i < 4; i++)
        s += c[i] * (vload_half(clamp(y - i * dy, 0, h - 1) * w + clamp(x - i * dx, 0, w - 1), in) +
                     vload_half(clamp(y + i * dy, 0, h - 1) * w + clamp(x + i * dx, 0, w - 1), in));
    vstore_half(s, y * w + x, out);
}

// Lọc nhiễu còn lại rồi khôi phục nét. b: ảnh mờ bằng đúng độ nhoè của ống kính và cảm biến.
kernel void restore(global const half *in, global const half *b, global const half *b2, global const float2 *acc, global half *out,
                    constant float *var, int w, int h, float full, float power, float left) {
    const int x = get_global_id(0), y = get_global_id(1), k = y * w + x;
    const float v = vload_half(k, in), m = vload_half(k, b), m2 = vload_half(k, b2);
    const float n = clamp(full / max(acc[k].y, full * .02f), 1.f, 40.f);            // 1: đủ mọi ảnh
    const float noise = var[(int)clamp(m2, 0.f, 255.f)] * left * n;
    float lo = v, hi = v, e = 0;
    for (int j = -2; j <= 2; j++)
        for (int i = -2; i <= 2; i++) {
            const int o = clamp(y + j, 0, h - 1) * w + clamp(x + i, 0, w - 1);
            const float c = vload_half(o, in), d = c - vload_half(o, b2);
            e += d * d;
            if (abs(i) + abs(j) < 3) { lo = min(lo, c); hi = max(hi, c); }
        }
    e /= 25;
    const float real = max(e - noise, 0.f), pass = real / (real + noise + .05f);    // Wiener theo từng vùng
    const float d1 = v - m, d2 = m - m2;
    const float r = m2 + d2 * (pass + .5f * power * pass) + d1 * pass * (1 + power * pass);
    const float room = .12f * (hi - lo) + 1.5f;
    vstore_half(clamp(r, lo - room, hi + room), k, out);
}

inline float4 cubic(float f) {
    const float g = 1 - f;
    return (float4)(-.5f * g * g * f, 1 + f * f * (1.5f * f - 2.5f), 1 + g * g * (1.5f * g - 2.5f), -.5f * f * f * g);
}
kernel void out_y(global const half *in, global uchar *out, int w, int h, float sx, float sy) {
    const int x = get_global_id(0), y = get_global_id(1), W = get_global_size(0);
    const float u = (x + .5f) * sx - .5f, v = (y + .5f) * sy - .5f;
    const int i = (int)floor(u), j = (int)floor(v);
    const float4 a = cubic(u - i), b = cubic(v - j);
    float s = 0;
    for (int t = 0; t < 4; t++) {
        const int o = clamp(j + t - 1, 0, h - 1) * w;
        s += b[t] * dot(a, (float4)(vload_half(o + clamp(i - 1, 0, w - 1), in), vload_half(o + clamp(i, 0, w - 1), in),
                                    vload_half(o + clamp(i + 1, 0, w - 1), in), vload_half(o + clamp(i + 2, 0, w - 1), in)));
    }
    const float n = ((x * 97 + y * 57) & 255) / 256.f;      // rải sai số làm tròn, khỏi thấy bậc màu
    out[y * W + x] = (uchar)clamp(s + n, 0.f, 255.f);
}
kernel void out_uv(global const float4 *in, global uchar *out, int w, int h, float sx, float sy) {
    const int x = get_global_id(0), y = get_global_id(1), W = get_global_size(0);
    const float u = clamp((x + .5f) * sx - .5f, 0.f, w - 1.001f), v = clamp((y + .5f) * sy - .5f, 0.f, h - 1.001f);
    const int i = (int)u, j = (int)v;
    float2 s = 0;
    float t = 0;
    const float2 c = in[(int)(v + .5f) * w + (int)(u + .5f)].xy / max(in[(int)(v + .5f) * w + (int)(u + .5f)].z, 1e-4f);
    for (int b = -1; b <= 2; b++)
        for (int a = -1; a <= 2; a++) {
            const float4 q = in[clamp(j + b, 0, h - 1) * w + clamp(i + a, 0, w - 1)];
            const float2 z = q.xy / max(q.z, 1e-4f), e = z - c, r = (float2)(u - i - a, v - j - b);
            const float k = exp(-.7f * dot(r, r) - dot(e, e) * .02f);
            s += z * k; t += k;
        }
    s /= t;
    const float n = ((x * 57 + y * 97) & 255) / 256.f;
    vstore2(convert_uchar2(clamp(s + n, 0.f, 255.f)), y * W + x, out);
}
)CL";

#define FUNCS(F) F(clGetPlatformIDs) F(clGetDeviceIDs) F(clCreateContext) F(clCreateCommandQueue) \
    F(clCreateProgramWithSource) F(clBuildProgram) F(clGetProgramBuildInfo) F(clCreateKernel) F(clCreateBuffer) F(clSetKernelArg) \
    F(clEnqueueNDRangeKernel) F(clEnqueueReadBuffer) F(clEnqueueWriteBuffer) F(clEnqueueFillBuffer) F(clFlush) F(clFinish) F(clReleaseMemObject)
#define DECL(f) decltype(&::f) f = nullptr;
struct Api { FUNCS(DECL) } cl;
#define KERNELS(F) F(load) F(down) F(lk) F(differ) F(trust) F(add_y) F(add_uv) F(mean) F(blur) F(restore) F(out_y) F(out_uv)
#define KDECL(k) cl_kernel k = nullptr;
struct Gpu {
    cl_context ctx = nullptr;
    cl_command_queue queue = nullptr;
    KERNELS(KDECL)
} gpu;

bool open() {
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
    gpu.ctx = cl.clCreateContext(nullptr, 1, &d, nullptr, nullptr, &e);
    if (e) return false;
    gpu.queue = cl.clCreateCommandQueue(gpu.ctx, d, 0, &e);
    if (e) return false;
    const char *s = SOURCE;
    cl_program prog = cl.clCreateProgramWithSource(gpu.ctx, 1, &s, nullptr, &e);
    if (e) return false;
    if (cl.clBuildProgram(prog, 1, &d, "-cl-mad-enable", nullptr, nullptr)) {
        char log[900] = "";
        cl.clGetProgramBuildInfo(prog, d, CL_PROGRAM_BUILD_LOG, sizeof log - 1, log, nullptr);
        LOG("gộp ảnh: GPU không dịch được: %s", log);
        return false;
    }
#define KLOAD(k) gpu.k = cl.clCreateKernel(prog, #k, &e); if (e) return false;
    KERNELS(KLOAD)
    return true;
}

template <class... A> bool run(cl_kernel k, size_t w, size_t h, const A &...a) {
    cl_uint i = 0;
    cl_int e = 0;
    ((e |= cl.clSetKernelArg(k, i++, sizeof(a), &a)), ...);
    const size_t s[2] = {w, h};
    // chia dải để khung ngắm chen vào vẽ được
    for (size_t y = 0; y < h && !e; y += 512) {
        const size_t o[2] = {0, y}, z[2] = {w, std::min<size_t>(512, h - y)};
        if (h <= 512) e = cl.clEnqueueNDRangeKernel(gpu.queue, k, 2, nullptr, s, nullptr, 0, nullptr, nullptr);
        else e = cl.clEnqueueNDRangeKernel(gpu.queue, k, 2, o, z, nullptr, 0, nullptr, nullptr);
        if (!e) cl.clFlush(gpu.queue);
    }
    return !e;
}

struct Mem {
    std::vector<cl_mem> all;
    bool ok = true;
    ~Mem() { for (cl_mem m : all) cl.clReleaseMemObject(m); }
    cl_mem make(size_t n) {
        cl_int e;
        cl_mem m = cl.clCreateBuffer(gpu.ctx, CL_MEM_READ_WRITE, std::max<size_t>(n, 64), nullptr, &e);
        if (e || !m) { ok = false; return nullptr; }
        all.push_back(m);
        return m;
    }
};
bool put(cl_mem m, const void *p, size_t n) { return !cl.clEnqueueWriteBuffer(gpu.queue, m, CL_TRUE, 0, n, p, 0, nullptr, nullptr); }
bool get(cl_mem m, void *p, size_t n) { return !cl.clEnqueueReadBuffer(gpu.queue, m, CL_TRUE, 0, n, p, 0, nullptr, nullptr); }

struct F2 { float x, y; };
struct Affine {   // độ lệch = (a b; c d) * vị trí tính từ tâm + (e f)
    double a = 0, b = 0, c = 0, d = 0, e = 0, f = 0;
    F2 at(double x, double y) const { return {(float)(a * x + b * y + e), (float)(c * x + d * y + f)}; }
};

// Giải hệ n ẩn đối xứng, khử Gauss
bool solve(double *m, double *v, int n) {
    for (int i = 0; i < n; i++) {
        int p = i;
        for (int j = i + 1; j < n; j++) if (std::fabs(m[j * n + i]) > std::fabs(m[p * n + i])) p = j;
        if (std::fabs(m[p * n + i]) < 1e-9) return false;
        if (p != i) { for (int k = 0; k < n; k++) std::swap(m[p * n + k], m[i * n + k]); std::swap(v[p], v[i]); }
        for (int j = i + 1; j < n; j++) {
            const double f = m[j * n + i] / m[i * n + i];
            for (int k = i; k < n; k++) m[j * n + k] -= f * m[i * n + k];
            v[j] -= f * v[i];
        }
    }
    for (int i = n - 1; i >= 0; i--) {
        for (int k = i + 1; k < n; k++) v[i] -= m[i * n + k] * v[k];
        v[i] /= m[i * n + i];
    }
    return true;
}

const int LEVELS = 5, TILE = 32;

// Từ tổng của các ô, tìm phần affine còn thiếu; ô lệch hẳn so với số đông (vật chuyển động) bị giảm ảnh hưởng.
bool fit(const std::vector<float> &s, int gw, int gh, double tile, double cx, double cy, Affine &add) {
    std::vector<double> r(gw * gh, 1);
    for (int it = 0; it < 6; it++) {
        double m[36] = {}, v[6] = {};
        for (int j = 0, k = 0; j < gh; j++)
            for (int i = 0; i < gw; i++, k++) {
                const float *t = &s[k * 8];
                if (t[7] < 40) continue;
                const double x = ((i + .5) * tile - cx) / 1000, y = ((j + .5) * tile - cy) / 1000, w = r[k];
                const double J[2][6] = {{x, y, 0, 0, 1, 0}, {0, 0, x, y, 0, 1}};
                const double A[3] = {t[0] * w, t[1] * w, t[2] * w}, B[2] = {-t[3] * w, -t[4] * w};
                for (int a = 0; a < 6; a++) {
                    v[a] += J[0][a] * B[0] + J[1][a] * B[1];
                    for (int b = 0; b < 6; b++)
                        m[a * 6 + b] += J[0][a] * (A[0] * J[0][b] + A[1] * J[1][b]) + J[1][a] * (A[1] * J[0][b] + A[2] * J[1][b]);
                }
            }
        const double tr = m[28] + m[35];
        for (int a = 0; a < 6; a++) m[a * 7] += a < 4 ? tr * 2e-3 : tr * 1e-6 + 1e-3;
        if (!solve(m, v, 6)) return false;
        add.a = v[0] / 1000; add.b = v[1] / 1000; add.c = v[2] / 1000; add.d = v[3] / 1000; add.e = v[4]; add.f = v[5];
        for (int j = 0, k = 0; j < gh; j++)
            for (int i = 0; i < gw; i++, k++) {
                const float *t = &s[k * 8];
                if (t[7] < 40) continue;
                const F2 d = add.at((i + .5) * tile - cx, (j + .5) * tile - cy);
                // sai số còn lại sau khi dịch thêm d, so với sai số tốt nhất ô này đạt được
                const double e = t[5] + 2 * (d.x * t[3] + d.y * t[4]) + d.x * d.x * t[0] + 2 * d.x * d.y * t[1] + d.y * d.y * t[2];
                const double det = (double)t[0] * t[2] - (double)t[1] * t[1] + 1e-3;
                const double bx = -(t[2] * (double)t[3] - t[1] * (double)t[4]) / det, by = -(t[0] * (double)t[4] - t[1] * (double)t[3]) / det;
                const double best = std::max(0., t[5] + bx * t[3] + by * t[4]);
                r[k] = 1 / (1 + std::max(0., e - best) / (best + t[7] * .5)) / (best / t[7] + 1);
            }
    }
    return std::isfinite(add.e) && std::isfinite(add.f) && std::fabs(add.a) + std::fabs(add.b) + std::fabs(add.c) + std::fabs(add.d) < .1;
}

struct Pyramid { cl_mem l[LEVELS]; };
int state;   // 0 chưa dựng, 1 dùng được, -1 bỏ

bool merge(const MergeJob &J, MergeInfo &info) {
    // Chỉ dùng phần quanh vùng cắt
    const int M = 48, x0 = std::max(0, J.left - M) & ~1, y0 = std::max(0, J.top - M) & ~1;
    const int w = (std::min(J.w, J.left + J.cw + M) - x0) & ~31, h = (std::min(J.h, J.top + J.ch + M) - y0) & ~31;
    const int left = J.left - x0, top = J.top - y0;
    if (w < 320 || h < 320) return false;
    const float zoom = (float)J.W / J.cw, dense = zoom < 1.25f ? 1 : std::min(zoom, 2.f);
    const bool direct = zoom <= 2.f && zoom >= 1.25f;
    const int GW = zoom < 1.25f ? J.cw & ~1 : direct ? J.W : (int)(J.cw * dense) & ~1, GH = zoom < 1.25f ? J.ch & ~1 : direct ? J.H : (int)(J.ch * dense) & ~1;
    const float sx = (float)J.cw / GW, sy = (float)J.ch / GH;
    const int gw = w / TILE, gh = h / TILE;
    const size_t yn = (size_t)J.ys * (h - 1) + w, un = (size_t)J.uvs * (h / 2 - 1) + w;

    Mem m;
    Pyramid ref, cur;
    for (int i = 0; i < LEVELS; i++) {
        const size_t n = (size_t)(w >> i) * (h >> i) * 2;
        ref.l[i] = m.make(n); cur.l[i] = m.make(n);
    }
    const cl_mem sy_ = m.make(yn), su = m.make(un), disp = m.make((size_t)gw * gh * 8), sums = m.make((size_t)gw * gh * 32);
    const cl_mem diff = m.make((size_t)w * h / 2), ok = m.make((size_t)w * h / 2), var = m.make(1024);
    const cl_mem ay = m.make((size_t)GW * GH * 8), au = m.make((size_t)(GW / 2) * (GH / 2) * 16);
    if (!m.ok) return false;

    auto pyramid = [&](const Pyramid &p, int f) {
        bool r = put(sy_, J.frame[f].y + (size_t)y0 * J.ys + x0, yn) && run(gpu.load, w, h, sy_, p.l[0], J.ys, w, h);
        for (int i = 1; i < LEVELS; i++) r = r && run(gpu.down, w >> i, h >> i, p.l[i - 1], p.l[i], w >> (i - 1), h >> (i - 1));
        return r;
    };
    // Độ nét và ảnh thu nhỏ của từng ảnh, tính thẳng bằng CPU trên các dòng thưa
    const int cw = w >> 4, ch = h >> 4;
    std::vector<std::vector<float>> small(J.n, std::vector<float>((size_t)cw * ch));
    std::vector<double> sharp(J.n), level(J.n);
    std::vector<std::thread> pool;
    for (int t = 0; t < 4; t++)
        pool.emplace_back([&, t] {
            for (int f = t; f < J.n; f += 4) {
                const uint8_t *y = J.frame[f].y + (size_t)y0 * J.ys + x0;
                double g = 0, l = 0;
                for (int j = 2; j < h - 2; j += 4)
                    for (int i = 2; i < w - 2; i += 2) {
                        const uint8_t *q = y + (size_t)j * J.ys + i;
                        // gộp hai điểm cho bớt nhiễu rồi lấy hiệu
                        const int a = q[0] + q[1] - q[-1] - q[-2], b = q[0] + q[1] - q[-2 * J.ys] - q[1 - 2 * J.ys];
                        g += a * a + b * b;
                        l += q[0];
                    }
                sharp[f] = g; level[f] = l;
                for (int j = 0; j < ch; j++)
                    for (int i = 0; i < cw; i++) {
                        int s = 0;
                        for (int b = 1; b < 16; b += 3) for (int a = 1; a < 16; a += 3) s += y[(size_t)(j * 16 + b) * J.ys + i * 16 + a];
                        small[f][(size_t)j * cw + i] = s / 25.f;
                    }
            }
        });
    for (auto &t : pool) t.join();
    // Ảnh gốc: nét nhất, ưu tiên ảnh chụp sớm khi ngang nhau
    int R = 0;
    for (int f = 1; f < J.n; f++) if (sharp[f] * (1 - .004 * f) > sharp[R] * (1 - .004 * R)) R = f;
    info = {R, 1, 0, 0, 0};
    if (!pyramid(ref, R)) return false;

    std::vector<float> s((size_t)gw * gh * 8);
    std::vector<F2> grid((size_t)gw * gh);
    struct Match { int f; float weight, gain; std::vector<F2> disp; };
    std::vector<Match> all;
    std::vector<std::pair<float, float>> res;   // (độ sáng, phương sai của hiệu hai ảnh)
    for (int f = 0; f < J.n; f++) {
        if (f == R) continue;
        const float gain = (float)(level[R] / std::max(level[f], 1.));
        if (gain < .93f || gain > 1.075f) { LOG("gộp ảnh: ảnh %d sáng khác %.3f, bỏ", f, gain); continue; }
        if (!pyramid(cur, f)) return false;
        // Dịch thô: dò hết trong phạm vi 8 điểm của ảnh nhỏ (128 điểm của ảnh thật)
        double best = 1e30;
        int bx = 0, by = 0;
        for (int dy = -8; dy <= 8; dy++)
            for (int dx = -8; dx <= 8; dx++) {
                double e = 0;
                int n = 0;
                for (int j = std::max(0, -dy); j < std::min(ch, ch - dy); j++)
                    for (int i = std::max(0, -dx); i < std::min(cw, cw - dx); i++, n++) {
                        const float d = small[f][(size_t)(j + dy) * cw + i + dx] - small[R][(size_t)j * cw + i];
                        e += std::min(std::fabs(d), 40.f);
                    }
                e = e / n * (1 + .002 * std::hypot(dx, dy));
                if (e < best) { best = e; bx = dx; by = dy; }
            }
        Affine a;
        a.e = bx * 16; a.f = by * 16;
        bool good = true;
        for (int i = LEVELS - 1; i >= 0 && good; i--) {
            const int lw = w >> i, lh = h >> i, tile = i > 2 ? 8 : i ? 16 : TILE, tw = lw / tile, th = lh / tile;
            for (int it = 0; it < (i ? 3 : 2) && good; it++) {
                for (int j = 0, k = 0; j < th; j++)
                    for (int c = 0; c < tw; c++, k++) {
                        const F2 d = a.at(((c + .5) * tile) * (1 << i) - w / 2., ((j + .5) * tile) * (1 << i) - h / 2.);
                        grid[k] = {d.x / (1 << i), d.y / (1 << i)};
                    }
                if (!put(disp, grid.data(), (size_t)tw * th * 8) ||
                    !run(gpu.lk, tw, th, ref.l[i], cur.l[i], disp, sums, lw, lh, tile, tile / 2, i ? 1 : 2) || !get(sums, s.data(), (size_t)tw * th * 32))
                    return false;
                Affine add;
                good = fit(s, tw, th, tile, lw / 2., lh / 2., add);
                a.a += add.a; a.b += add.b; a.c += add.c; a.d += add.d; a.e += add.e * (1 << i); a.f += add.f * (1 << i);
            }
        }
        if (!good) { LOG("gộp ảnh: không căn được ảnh %d", f); continue; }
        // Độ lệch riêng từng ô, bám theo mức chung khi ô không đủ vân
        auto base = [&](int i, int j) { return a.at((i + .5) * TILE - w / 2., (j + .5) * TILE - h / 2.); };
        for (int j = 0, k = 0; j < gh; j++) for (int i = 0; i < gw; i++, k++) grid[k] = base(i, j);
        for (int it = 0; it < 3; it++) {
            if (!put(disp, grid.data(), grid.size() * 8) ||
                !run(gpu.lk, gw, gh, ref.l[0], cur.l[0], disp, sums, w, h, TILE, TILE, 2) || !get(sums, s.data(), s.size() * 4))
                return false;
            if (it == 2) break;
            for (int j = 0, k = 0; j < gh; j++)
                for (int i = 0; i < gw; i++, k++) {
                    const float *t = &s[(size_t)k * 8];
                    if (t[7] < 100) continue;
                    const F2 g = base(i, j);
                    const double noise = t[5] / t[7] + .3, l = noise * 4 / .16;   // lệch riêng cỡ 0,4 điểm ảnh
                    const double A = t[0] + l, B = t[1], C = t[2] + l, p = -t[3] + l * (g.x - grid[k].x), q = -t[4] + l * (g.y - grid[k].y);
                    const double det = A * C - B * B;
                    grid[k].x = std::clamp(grid[k].x + (float)((C * p - B * q) / det), g.x - 4, g.x + 4);
                    grid[k].y = std::clamp(grid[k].y + (float)((A * q - B * p) / det), g.y - 4, g.y + 4);
                }
        }
        for (size_t k = 0; k < grid.size(); k++)
            if (s[k * 8 + 7] > 200) res.emplace_back(s[k * 8 + 6] / s[k * 8 + 7], s[k * 8 + 5] / s[k * 8 + 7]);
        const float weight = (float)std::pow(std::min(1., sharp[f] / sharp[R]), 3);
        info.shift = std::max(info.shift, (float)std::hypot(a.e, a.f));
        if (weight > .05f) all.push_back({f, weight, gain, grid});
    }
    if (all.size() < 2) { LOG("gộp ảnh: chỉ căn được %zu ảnh", all.size()); return false; }

    // Nhiễu theo độ sáng: trong mỗi khoảng sáng lấy nhóm ô khớp nhất
    std::sort(res.begin(), res.end());
    std::vector<std::pair<float, float>> knot;
    const size_t bin = std::max<size_t>(res.size() / 10, 40);
    for (size_t i = 0; i + bin / 2 < res.size(); i += bin) {
        const size_t e = std::min(i + bin, res.size());
        std::vector<float> v;
        for (size_t k = i; k < e; k++) v.push_back(res[k].second);
        std::nth_element(v.begin(), v.begin() + v.size() / 5, v.end());
        knot.emplace_back(res[(i + e) / 2].first, v[v.size() / 5]);
    }
    if (knot.empty()) return false;
    std::vector<float> table(256);
    for (int i = 0; i < 256; i++) {
        size_t k = 0;
        while (k < knot.size() && knot[k].first < i) k++;
        const auto &p = knot[k ? k - 1 : 0], &q = knot[std::min(k, knot.size() - 1)];
        const float f = q.first > p.first ? std::clamp((i - p.first) / (q.first - p.first), 0.f, 1.f) : 0;
        table[i] = p.second + (q.second - p.second) * f + .08f;
    }
    if (!put(var, table.data(), 1024)) return false;
    for (float v : table) info.noise += std::sqrt(v) / 256;

    const float zero = 0;
    bool r = !cl.clEnqueueFillBuffer(gpu.queue, ay, &zero, 4, 0, (size_t)GW * GH * 8, 0, nullptr, nullptr) &&
             !cl.clEnqueueFillBuffer(gpu.queue, au, &zero, 4, 0, (size_t)(GW / 2) * (GH / 2) * 16, 0, nullptr, nullptr);
    // Bề rộng hạt lọc: hẹp khi có nhiều ảnh, rộng hơn khi ít ảnh hoặc nhiễu nặng
    float total = 1;
    for (const auto &a : all) total += a.weight;
    const float sig = std::clamp(.40f + .25f / total + .010f * info.noise, .40f, .60f), ky = .5f / (sig * sig), ku = .5f / (.75f * .75f);
    auto add = [&](int f, float weight, float gain) {
        return put(sy_, J.frame[f].y + (size_t)y0 * J.ys + x0, yn) && put(su, J.frame[f].uv + (size_t)(y0 / 2) * J.uvs + x0, un) &&
               run(gpu.add_y, GW, GH, sy_, disp, ok, ay, J.ys, w, h, gw, gh, (float)TILE, left, top, sx, sy, GW, ky, weight, gain) &&
               run(gpu.add_uv, GW / 2, GH / 2, su, disp, ok, au, J.uvs, w, h, gw, gh, (float)TILE, left, top, sx, sy, GW / 2, ku, weight);
    };
    std::fill(grid.begin(), grid.end(), F2{0, 0});
    const uint16_t one = 0x3c00;
    r = r && put(disp, grid.data(), grid.size() * 8) && !cl.clEnqueueFillBuffer(gpu.queue, ok, &one, 2, 0, (size_t)w * h / 2, 0, nullptr, nullptr) && add(R, 1, 1);
    for (const auto &a : all) {
        if (!r) return false;
        r = pyramid(cur, a.f) && put(disp, a.disp.data(), a.disp.size() * 8) &&
            run(gpu.differ, w / 2, h / 2, ref.l[0], cur.l[0], disp, diff, var, w, h, gw, gh, (float)TILE, a.gain) &&
            run(gpu.trust, w / 2, h / 2, diff, ok, w / 2, h / 2) && add(a.f, a.weight, a.gain);
        info.used++;
    }
    if (!r) return false;

    const cl_mem avg = m.make((size_t)GW * GH * 2), t1 = m.make((size_t)GW * GH * 2), b1 = m.make((size_t)GW * GH * 2), b2 = m.make((size_t)GW * GH * 2),
                 done = m.make((size_t)GW * GH * 2), oy = m.make((size_t)J.W * J.H), ouv = m.make((size_t)J.W * J.H / 2);
    if (!m.ok) return false;
    auto soften = [&](cl_mem in, cl_mem out, float g) {
        float c[4] = {1, std::exp(-.5f / (g * g)), std::exp(-2 / (g * g)), std::exp(-4.5f / (g * g))};
        const float t = c[0] + 2 * (c[1] + c[2] + c[3]);
        for (float &v : c) v /= t;
        return run(gpu.blur, GW, GH, in, t1, GW, GH, 1, 0, c[0], c[1], c[2], c[3]) && run(gpu.blur, GW, GH, t1, out, GW, GH, 0, 1, c[0], c[1], c[2], c[3]);
    };
    const float den = 1 / sx;                                    // số điểm lưới trên một điểm ảnh thật
    const float full = total * 6.2832f * sig * sig * .5f;        // tổng trọng số khi mọi ảnh đều khớp
    const float leftn = .5f / total * 1.6f;                      // bảng nhiễu là của hiệu hai ảnh đã làm mịn 3x3
    const float power = 1;                                       // EnhancePass còn làm nét thêm sau đó
    r = run(gpu.mean, (size_t)GW * GH, 1, ay, avg) && soften(avg, b1, .65f * den) && soften(b1, b2, 1.0f * den) &&
        run(gpu.restore, GW, GH, avg, b1, b2, ay, done, var, GW, GH, full, power, leftn) &&
        run(gpu.out_y, J.W, J.H, done, oy, GW, GH, (float)GW / J.W, (float)GH / J.H) &&
        run(gpu.out_uv, J.W / 2, J.H / 2, au, ouv, GW / 2, GH / 2, (float)(GW / 2) / (J.W / 2), (float)(GH / 2) / (J.H / 2));
    std::vector<uint8_t> y((size_t)J.W * J.H), c(y.size() / 2);
    if (!r || !get(oy, y.data(), y.size()) || !get(ouv, c.data(), c.size()) || cl.clFinish(gpu.queue)) return false;
    // Driver có thể tính sai mà không báo lỗi: so ảnh ra với ảnh gốc ở mức thô
    double off = 0, offc = 0;
    for (int j = 0; j < 48; j++)
        for (int i = 0; i < 48; i++) {
            const int X = J.W * (2 * i + 1) / 96 & ~1, Y = J.H * (2 * j + 1) / 96 & ~1;
            const int u = J.left + (int)((X + .5f) / J.W * J.cw), v = J.top + (int)((Y + .5f) / J.H * J.ch);
            const auto &f = J.frame[R];
            off += std::min(std::abs(y[(size_t)Y * J.W + X] - f.y[(size_t)v * J.ys + u]), 40);
            for (int k = 0; k < 2; k++) offc += std::min(std::abs(c[(size_t)(Y / 2) * J.W + X + k] - f.uv[(size_t)(v / 2) * J.uvs + (u & ~1) + k]), 40);
        }
    if (off > 2304 * (8 + 2 * info.noise) || offc > 4608 * (5 + info.noise)) {
        LOG("gộp ảnh: kết quả lệch ảnh gốc (%.1f, %.1f), bỏ", off / 2304, offc / 4608);
        state = -1;
        return false;
    }
    for (int i = 0; i < J.H; i++) memcpy(J.oy + (size_t)i * J.oys, &y[(size_t)i * J.W], J.W);
    for (int i = 0; i < J.H / 2; i++) memcpy(J.ouv + (size_t)i * J.ouvs, &c[(size_t)i * J.W], J.W);
    info.sharp = sig;
    return true;
}

std::mutex lock;

bool ready() {   // đang giữ lock
    if (!state) {
        GpuTrial t(STATE_DIR "/cas_merge_gpu");
        state = t && open() ? 1 : -1;
        LOG("gộp ảnh khi zoom: %s", state > 0 ? "bộ mới, GPU" : "bộ gốc");
    }
    return state > 0;
}
}  // namespace

bool MergeBurst(const MergeJob &j, MergeInfo *info) {
    if (j.n < 3 || j.n > 16 || j.w < 320 || j.h < 320 || (j.W | j.H) & 1 || j.W < 320 || j.H < 320 || j.cw < 160 || j.ch < 160 ||
        j.left < 0 || j.top < 0 || j.left + j.cw > j.w || j.top + j.ch > j.h || j.ys < j.w || j.uvs < j.w || j.oys < j.W || j.ouvs < j.W)
        return false;
    std::lock_guard<std::mutex> l(lock);
    if (!ready()) return false;
    MergeInfo i{};
    static bool proven;
    const bool done = proven ? merge(j, i) : [&] { GpuTrial t(STATE_DIR "/cas_merge_gpu_photo"); return t && merge(j, i); }();
    if (done) proven = true;
    if (info) *info = i;
    return done;
}

void MergeWarm() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread([] { std::lock_guard<std::mutex> l(lock); ready(); }).detach(); });
}
