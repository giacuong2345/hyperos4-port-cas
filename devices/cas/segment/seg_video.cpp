// Đứng thay libSEGModel.so trong plugin tách nền video của HyperOS 4 (hình nền video có chiều sâu).
//
// Bản gốc cần NPU của SM8750. Trình phát (libfastplayer.so) chỉ gọi 7 hàm C ở cuối file: đưa vào
// từng khung RGB24 đúng cỡ video, nhận mặt nạ 8 bit cùng cỡ. Ở đây mỗi khung chạy qua mạng tách
// nền ảnh trên NPU V66 (libmace_wrapper.so); NPU không dùng được thì qua thư viện GPU của plugin
// tách nền ảnh. Mặt nạ 256x256 được làm êm theo thời gian rồi phóng lên bám theo biên của ảnh.
#include <android/log.h>
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <string>
#include <vector>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "SegmentNPU", "video: " __VA_ARGS__)

extern "C" int SegmentNpu(const uint8_t *rgb, uint8_t *prob);

namespace {

constexpr int SIDE = 512, HALF = 256, CELLS = HALF * HALF;
// Ngưỡng của bản gốc: xét sau 10 khung, cần ít nhất 6 khung có chủ thể.
constexpr int CHECK_FRAMES = 10, NEED_FRAMES = 6;
using Plane = std::vector<float>;

double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

// ------------------------------------------------------------ đường GPU: libmiaimatting_v3_nova.so
struct MaskInfo {
    unsigned char *mask;
    std::vector<int> rect, contour;
};
static_assert(sizeof(MaskInfo) == 56, "bố cục MaskInfo");

struct Gpu {
    using Str = std::string;
    void *object = nullptr;
    int (*run)(void *, unsigned char *, int, int, std::vector<unsigned char *> &, bool, bool,
               std::vector<MaskInfo> &, int) = nullptr;
    int (*release)(void *) = nullptr;

    bool init(const Str &model) {
        void *lib = dlopen("libmiaimatting_v3_nova.so", RTLD_NOW);
        if (!lib) {
            LOG("không mở được đường GPU: %s", dlerror());
            return false;
        }
#define CLS "MIAICV_PLATFORM_INTERFACE_V3"
#define STR "NSt6__ndk112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE"
        auto vtable = (void **)dlsym(lib, "_ZTVN28" CLS "11MIAIMattingE");
        auto cache = (int (*)(void *, Str, Str, Str))dlsym(
            lib, "_ZN28" CLS "11MIAIMatting14Init_CachePathE" STR "S7_S7_");
        auto load = (int (*)(void *, bool, bool))dlsym(
            lib, "_ZN28" CLS "11MIAIMatting19Init_SubjectSegmentEbb");
        release = (int (*)(void *))dlsym(lib, "_ZN28" CLS "11MIAIMatting13Release_ModelEv");
        run = (decltype(run))dlsym(
            lib, "_ZN28" CLS "11MIAIMatting15SegmentMainFuncEPhiiRNSt6__ndk16vectorIS1_NS2_9allocator"
                 "IS1_EEEEbbRNS3_IN26MiaiLab_CVTeam_Data_Config8MaskInfoENS4_IS9_EEEEi");
        if (!vtable || !cache || !load || !release || !run) {
            LOG("thư viện GPU thiếu hàm");
            return false;
        }
        // Nơi để kernel OpenCL đã dịch: thư mục cache của app.
        const char *tmp = getenv("TMPDIR");
        object = calloc(1, 512);
        if (!object)
            return false;
        *(void ***)object = vtable + 2;
        int a = cache(object, tmp ? tmp : "", model.substr(0, model.rfind('/')), "BACKEND_GPU");
        int b = a ? -1 : load(object, false, true);
        LOG("đường GPU: %d %d", a, b);
        return !a && !b;
    }

    // Không thấy chủ thể thì mặt nạ rỗng.
    void segment(const std::vector<uint8_t> &rgb, uint8_t *prob) {
        std::vector<uint8_t> rgba(SIDE * SIDE * 4, 255);
        for (int i = 0; i < SIDE * SIDE; i++)
            memcpy(&rgba[i * 4], &rgb[i * 3], 3);
        std::vector<unsigned char *> out;
        std::vector<MaskInfo> info;
        run(object, rgba.data(), SIDE, SIDE, out, false, true, info, 0);
        memset(prob, 0, CELLS);
        if (!out.empty() && out[0])
            for (int y = 0; y < HALF; y++)
                for (int x = 0; x < HALF; x++) {
                    const uint8_t *a = out[0] + (y * 2 * SIDE + x * 2) * 4 + 3;
                    prob[y * HALF + x] = (a[0] + a[4] + a[SIDE * 4] + a[SIDE * 4 + 4] + 2) / 4;
                }
        for (auto p : out)
            delete[] p;
        for (auto &m : info)
            delete[] m.mask;
    }

    ~Gpu() {
        if (object && release)
            release(object);
        free(object);
    }
};

// ------------------------------------------------------------ xử lý ảnh
// Thu về 512x512 bằng trung bình vùng, cùng cách co giãn hai chiều như plugin tách nền ảnh.
void shrink(const uint8_t *src, int w, int h, std::vector<uint8_t> &dst) {
    std::vector<uint32_t> sum(w * 3);
    std::vector<int> edge(SIDE + 1);
    for (int x = 0; x <= SIDE; x++)
        edge[x] = (int)((int64_t)x * w / SIDE);
    uint8_t *out = dst.data();
    for (int y = 0; y < SIDE; y++) {
        int y0 = (int)((int64_t)y * h / SIDE);
        int y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * h / SIDE));
        std::fill(sum.begin(), sum.end(), 0);
        for (int r = y0; r < y1; r++) {
            const uint8_t *p = src + (size_t)r * w * 3;
            for (int i = 0; i < w * 3; i++)
                sum[i] += p[i];
        }
        for (int x = 0; x < SIDE; x++, out += 3) {
            int x0 = edge[x], x1 = std::max(x0 + 1, edge[x + 1]);
            uint32_t s[3] = {}, n = (uint32_t)(x1 - x0) * (y1 - y0);
            for (int i = x0; i < x1; i++)
                for (int c = 0; c < 3; c++)
                    s[c] += sum[i * 3 + c];
            for (int c = 0; c < 3; c++)
                out[c] = (uint8_t)((s[c] + n / 2) / n);
        }
    }
}

// Trung bình cửa sổ (2r+1)x(2r+1), mép ảnh chỉ tính phần nằm trong.
void box(Plane &p) {
    constexpr int R = 4;
    Plane t(CELLS);
    for (int pass = 0; pass < 2; pass++) {   // mỗi lượt lấy trung bình theo hàng rồi chuyển vị
        for (int y = 0; y < HALF; y++) {
            const float *in = &p[y * HALF];
            float s = 0;
            for (int x = 0; x < R; x++)
                s += in[x];
            for (int x = 0; x < HALF; x++) {
                if (x + R < HALF) s += in[x + R];
                if (x - R - 1 >= 0) s -= in[x - R - 1];
                t[x * HALF + y] = s / (std::min(x + R, HALF - 1) - std::max(x - R, 0) + 1);
            }
        }
        p.swap(t);
    }
}

struct Axis {   // vị trí nội suy song tuyến từ lưới 256 lên n điểm
    std::vector<int> at;
    Plane part;
    explicit Axis(int n) : at(n), part(n) {
        for (int i = 0; i < n; i++) {
            float f = std::clamp((i + 0.5f) * HALF / n - 0.5f, 0.0f, HALF - 1.001f);
            at[i] = (int)f;
            part[i] = f - at[i];
        }
    }
};

// Guided filter (He và cộng sự, bản nhanh): hệ số tính ở 256x256, áp lên độ sáng cỡ thật.
void refine(const std::vector<uint8_t> &small, const Plane &prob, const uint8_t *src, uint8_t *dst,
            int w, int h) {
    constexpr float EPS = 1e-3f;
    Plane i(CELLS), p = prob, ii(CELLS), ip(CELLS), a(CELLS), b(CELLS);
    for (int y = 0; y < HALF; y++)
        for (int x = 0; x < HALF; x++) {
            const uint8_t *s = &small[(y * 2 * SIDE + x * 2) * 3];
            int sum = 0;
            for (int k : {0, 3, SIDE * 3, SIDE * 3 + 3})
                sum += 77 * s[k] + 150 * s[k + 1] + 29 * s[k + 2];
            i[y * HALF + x] = sum / (4 * 256 * 255.0f);
        }
    for (int k = 0; k < CELLS; k++) {
        ii[k] = i[k] * i[k];
        ip[k] = i[k] * p[k];
    }
    for (Plane *m : {&i, &p, &ii, &ip})
        box(*m);
    for (int k = 0; k < CELLS; k++) {
        a[k] = (ip[k] - i[k] * p[k]) / (ii[k] - i[k] * i[k] + EPS);
        b[k] = p[k] - a[k] * i[k];
    }
    box(a);
    box(b);
    Axis ax(w), ay(h);
    Plane ra(HALF), rb(HALF);
    for (int y = 0; y < h; y++) {
        const float *a0 = &a[ay.at[y] * HALF], *b0 = &b[ay.at[y] * HALF], fy = ay.part[y];
        for (int x = 0; x < HALF; x++) {   // chia 255*256 sẵn vì độ sáng bên dưới là số nguyên
            ra[x] = (a0[x] + (a0[x + HALF] - a0[x]) * fy) / (255 * 256);
            rb[x] = b0[x] + (b0[x + HALF] - b0[x]) * fy;
        }
        for (int x = 0; x < w; x++, src += 3) {
            int k = ax.at[x];
            float f = ax.part[x], luma = 77 * src[0] + 150 * src[1] + 29 * src[2];
            float q = (ra[k] + (ra[k + 1] - ra[k]) * f) * luma + rb[k] + (rb[k + 1] - rb[k]) * f;
            q = (q - 0.06f) * (255 / 0.88f);   // bỏ phần mờ rất nhẹ ở hai đầu
            *dst++ = q <= 0 ? 0 : q >= 255 ? 255 : (uint8_t)(q + 0.5f);
        }
    }
}

struct Engine {
    Gpu *gpu = nullptr;
    std::string model;
    std::vector<uint8_t> small = std::vector<uint8_t>(SIDE * SIDE * 3);
    Plane last;
    int frames = 0, found = 0;
    double spent = 0;

    void reset() {
        if (frames)
            LOG("%d khung, %.0f ms mỗi khung", frames, spent / frames);
        last.clear();
        frames = found = 0;
        spent = 0;
    }

    bool open_gpu() {
        if (gpu)
            return true;
        gpu = new Gpu;
        if (gpu->init(model))
            return true;
        delete gpu;
        gpu = nullptr;
        return false;
    }

    int segment(const uint8_t *src, int h, int w, uint8_t *dst, int dh, int dw) {
        if (!src || !dst || w < 2 || h < 2 || dw != w || dh != h)
            return -1;
        double t0 = now();
        std::vector<uint8_t> raw(CELLS);
        shrink(src, w, h, small);
        if (gpu || !SegmentNpu(small.data(), raw.data())) {
            if (!open_gpu())
                return -1;
            gpu->segment(small, raw.data());
        }
        Plane prob(CELLS);
        int inside = 0;
        for (int k = 0; k < CELLS; k++) {
            prob[k] = raw[k] / 255.0f;
            inside += raw[k] > 127;
        }
        if (frames < CHECK_FRAMES && inside > CELLS / 100 && inside < CELLS / 100 * 92)
            found++;
        // Chỗ gần như đứng yên thì trộn với khung trước cho khỏi nhấp nháy; chỗ đổi nhiều là vật
        // đang chuyển động, lấy khung mới để mặt nạ không kéo đuôi.
        if (!last.empty())
            for (int k = 0; k < CELLS; k++) {
                float d = fabsf(prob[k] - last[k]);
                float keep = 0.6f * std::max(0.0f, 1 - d / 0.4f);
                prob[k] += (last[k] - prob[k]) * keep;
            }
        refine(small, prob, src, dst, w, h);
        last.swap(prob);
        double t = now() - t0;
        if (!frames++)
            LOG("%dx%d, khung đầu %.0f ms, chạy bằng %s", w, h, t, gpu ? "GPU" : "NPU");
        spent += t;
        return 0;
    }

    ~Engine() {
        reset();
        delete gpu;
    }
};

}  // namespace

#define API extern "C" __attribute__((visibility("default")))

API void *create() { return new Engine; }

API int destroy(void *h) {
    delete (Engine *)h;
    return 0;
}

// Tham số là std::string truyền theo địa chỉ, đường dẫn tới file mô hình GPU (seg.minn).
API int init(void *h, const std::string &model) {
    auto e = (Engine *)h;
    e->model = model;
    return SegmentNpu(nullptr, nullptr) || e->open_gpu() ? 0 : -1;
}

API int segment(void *h, unsigned char *src, int rows, int cols, unsigned char *dst, int drows,
                int dcols) {
    return ((Engine *)h)->segment(src, rows, cols, dst, drows, dcols);
}

// 0 thì trình phát dừng và báo hình nền không hỗ trợ.
API int support(void *h) {
    auto e = (Engine *)h;
    return e->frames < CHECK_FRAMES || e->found >= NEED_FRAMES;
}

API void flush(void *h) { ((Engine *)h)->reset(); }

// Loại chủ thể: -1 chưa biết, 0 không có, 1 có. Mạng này không phân biệt người và thú.
API int classfun(void *h) {
    auto e = (Engine *)h;
    return e->frames < CHECK_FRAMES ? -1 : e->found >= NEED_FRAMES;
}
