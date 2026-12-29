// Đứng trước thư viện xoá phông gốc của cas trong bộ camera (libmialgoengine.so).
//
// patch_engine.py đổi tên thư viện mà bộ camera gọi sang thư viện này và để trống bốn hàm làm
// đẹp, nên các hàm dưới đây được gọi trước. Hàm nào cũng gọi bản gốc; phần thêm vào lỗi thì
// ảnh vẫn ra như bản gốc.
#include <android/log.h>
#include <dlfcn.h>
#include <sys/system_properties.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

#include "blur.h"
#include "depth.h"
#include "enhance.h"
#include "enhance_gpu.h"
#include "merge.h"
#include "settle.h"
#include "skin.h"
#include "skin_net.h"
#include "skin_touch.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "CasBokeh", __VA_ARGS__)
#define EXPORT __attribute__((visibility("default")))

struct s_AlgoBokehImg { int w, h, stride, pad; uint8_t *data; int format, pad2; };   // 1 NV12, 2 NV21
struct AlgoBokehRect { int x, y, w, h, rot; };   // khung mặt; rot: góc xoay để ảnh đứng thẳng (JPEG_ORIENTATION)
struct AlgoBokehPoint { int x, y; };
struct AlgoBokehInterface { int af, aperture, v[6]; };   // aperture: thứ tự 0..24 từ f/1.0 tới f/16

int MialgoEnCodeData(uint8_t *, int, char *, int);   // libmiphone_bokeh_gpf.so
int MialgoDeCodeData(uint8_t *, int, char *, int);
int calKMP(char *, int, char *);

namespace {
double now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// setprop persist.vendor.camera.cas.<tên> 0 là tắt riêng phần đó, không cần build lại.
bool enabled(const char *name) {
    char v[PROP_VALUE_MAX] = "";
    return __system_property_get(name, v) <= 0 || v[0] != '0';
}

template <class F> F original(const char *name) {
    static void *lib = dlopen("libmiphone_bokeh_proc.so", RTLD_NOW);
    F f = lib ? (F)dlsym(lib, name) : nullptr;
    if (!f) LOG("thiếu %s", name);
    return f;
}

std::mutex lock;
struct Shot {
    void *owner = nullptr;
    int rot = 0;
    float x = .5f, y = .5f;
    std::vector<uint8_t> rgb;
} shot;

// Độ sâu của ảnh đang xử lý, giữ tới lúc xoá phông.
struct Depth {
    void *owner = nullptr;
    int w = 0, h = 0, rot = 0, aperture = 0;
    float x = .5f, y = .5f;
    bool human = false;
    std::vector<uint8_t> depth, person;
} deep;

// Ảnh chính thu về RGB 512x512: ảnh gốc bị giải phóng trước khi đo độ sâu.
void keep(void *owner, const s_AlgoBokehImg *in, AlgoBokehRect r, AlgoBokehPoint p, int aperture) {
    std::lock_guard<std::mutex> g(lock);
    shot.owner = deep.owner = nullptr;
    if (!in || !in->data || in->w < 512 || in->h < 512 || in->stride < in->w || (in->format != 1 && in->format != 2)) return;
    const uint8_t *uv = in->data + (size_t)in->stride * in->h;
    const int cr = in->format == 1, S = 512;
    shot.rgb.resize(S * S * 3);
    uint8_t *o = shot.rgb.data();
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++, o += 3) {
            const int x0 = (int64_t)i * in->w / S, y0 = (int64_t)j * in->h / S;
            const int n = std::max(1, std::min(in->w, in->h) / S / 2);
            int l = 0, c = 0;
            for (int b = 0; b < n; b++)
                for (int a = 0; a < n; a++, c++)
                    l += in->data[(size_t)std::min(y0 + b * 2, in->h - 1) * in->stride + std::min(x0 + a * 2, in->w - 1)];
            const uint8_t *z = uv + (size_t)(y0 / 2) * in->stride + x0 / 2 * 2;
            const float Y = (float)l / c, R = z[cr] - 128.f, B = z[1 - cr] - 128.f;
            o[0] = (uint8_t)std::clamp(Y + 1.402f * R, 0.f, 255.f);
            o[1] = (uint8_t)std::clamp(Y - .344f * B - .714f * R, 0.f, 255.f);
            o[2] = (uint8_t)std::clamp(Y + 1.772f * B, 0.f, 255.f);
        }
    shot.rot = r.rot == 90 || r.rot == 180 || r.rot == 270 ? r.rot : 0;
    deep.aperture = aperture;
    // Có mặt thì bộ camera đưa toạ độ điểm lấy nét chia đôi; lấy thẳng giữa khung mặt.
    if (r.w > 0 && r.h > 0) p = {r.x + r.w / 2, r.y + r.h / 2};
    shot.x = p.x > 0 && p.x < in->w ? (float)p.x / in->w : .5f;
    shot.y = p.y > 0 && p.y < in->h ? (float)p.y / in->h : .5f;
    shot.owner = owner;
}
}  // namespace

EXPORT int MIALGO_CaptureInitWhenLaunch(void **h, int a, int b, uint8_t *c, char *d, unsigned e, unsigned f, unsigned g,
                                        unsigned i, int j) {
    static const auto fn = original<int (*)(void **, int, int, uint8_t *, char *, unsigned, unsigned, unsigned, unsigned, int)>(
        "_Z28MIALGO_CaptureInitWhenLaunchPPviiPhPcjjjji");
    if (enabled("persist.vendor.camera.cas.depth")) DepthPrepare();
    return fn ? fn(h, a, b, c, d, e, f, g, i, j) : -1;
}

EXPORT int MIALGO_CaptureInitEachPic(void **h, s_AlgoBokehImg *in, s_AlgoBokehImg *aux, AlgoBokehRect r, AlgoBokehPoint p,
                                     AlgoBokehInterface &s, char *a, char *b) {
    static const auto fn = original<int (*)(void **, s_AlgoBokehImg *, s_AlgoBokehImg *, AlgoBokehRect, AlgoBokehPoint,
                                            AlgoBokehInterface &, char *, char *)>(
        "_Z25MIALGO_CaptureInitEachPicPPvP14s_AlgoBokehImgS2_13AlgoBokehRect14AlgoBokehPointR18AlgoBokehInterfacePcS7_");
    if (h && enabled("persist.vendor.camera.cas.depth")) keep(*h, in, r, p, s.aperture);
    return fn ? fn(h, in, aux, r, p, s, a, b) : -1;
}

EXPORT int MIALGO_CaptureGetDepthProc(void **h, uint8_t *blob, int size, s_AlgoBokehImg *mask) {
    static const auto fn = original<int (*)(void **, uint8_t *, int, s_AlgoBokehImg *)>(
        "_Z26MIALGO_CaptureGetDepthProcPPvPhiP14s_AlgoBokehImg");
    if (!fn) return -1;
    const int rc = fn(h, blob, size, mask);
    if (rc || !h || !blob || size < 1024) return rc;
    std::lock_guard<std::mutex> g(lock);
    if (!shot.owner || shot.owner != *h) return rc;
    shot.owner = nullptr;
    // 16 byte đầu để ngỏ, phần còn lại mã hoá. Giải trên bản sao, chỉ chép lại khi đã sửa xong.
    static char key[] = "91310104MA1FRF5J8GXMDSSFZczyd16";
    std::vector<uint8_t> b(blob, blob + size);
    MialgoEnCodeData(b.data(), 16, key, 32);
    MialgoDeCodeData(b.data(), size, key, 32);
    char tagI[16] = "MCINTERFACE", tagD[16] = "MCBOKEHDEPTH";
    const int i = calKMP((char *)b.data(), size, tagI), d = calKMP((char *)b.data(), size, tagD);
    if (i < 0 || d < 0 || i > size - 32 || d > size - 32) {
        LOG("không đọc được khối độ sâu (%d, %d)", i, d);
        return rc;
    }
    auto at = [&](int o) { int v; memcpy(&v, &b[o], 4); return v; };
    const int w = at(i + 0x14), ht = at(i + 0x18), n = at(d + 0x10);
    if (w < 64 || ht < 64 || w > 8192 || ht > 8192 || (int64_t)w * ht != n || n > size - d - 0x14) {
        LOG("cỡ độ sâu lạ: %dx%d, %d byte", w, ht, n);
        return rc;
    }
    uint8_t *map = &b[d + 0x14];
    deep.person.assign(n, 0);
    const bool better = DepthRefine(map, w, ht, shot.rgb.data(), shot.rot, shot.x, shot.y, deep.person.data(), &deep.human);
    deep.depth.assign(map, map + n);
    deep.w = w; deep.h = ht; deep.rot = shot.rot; deep.x = shot.x; deep.y = shot.y;
    deep.owner = *h;
    if (!better) return rc;
    MialgoEnCodeData(b.data(), size, key, 32);
    MialgoDeCodeData(b.data(), 16, key, 32);
    std::copy(b.begin(), b.end(), blob);
    return rc;
}

EXPORT int MIALGO_CaptureBokehEffectProc(void **h, s_AlgoBokehImg *in, uint8_t *blob, int size, s_AlgoBokehImg *out,
                                         s_AlgoBokehImg *a, s_AlgoBokehImg *b) {
    static const auto fn = original<int (*)(void **, s_AlgoBokehImg *, uint8_t *, int, s_AlgoBokehImg *, s_AlgoBokehImg *,
                                            s_AlgoBokehImg *)>("_Z29MIALGO_CaptureBokehEffectProcPPvP14s_AlgoBokehImgPhiS2_S2_S2_");
    if (h && in && out && (in->format == 1 || in->format == 2) && enabled("persist.vendor.camera.cas.blur")) {
        std::lock_guard<std::mutex> g(lock);
        if (deep.owner && deep.owner == *h) {
            deep.owner = nullptr;
            const BlurImage i{in->w, in->h, in->stride, in->data, in->format == 2}, o{out->w, out->h, out->stride, out->data, out->format == 2};
            if (BlurXi15(i, o, {deep.depth.data(), deep.human ? deep.person.data() : nullptr, deep.w, deep.h}, deep.rot, deep.aperture,
                         deep.x, deep.y))
                return 0;
        }
    }
    return fn ? fn(h, in, blob, size, out, a, b) : -1;
}

EXPORT int MIALGO_CaptureDestoryWhenClose(void **h) {
    static const auto fn = original<int (*)(void **)>("_Z30MIALGO_CaptureDestoryWhenClosePPv");
    BlurClose();
    return fn ? fn(h) : -1;
}

// ---------------------------------------------------------------- làm đẹp
// Các hàm này nằm trong chính libmialgoengine.so. Địa chỉ gốc tính từ hàm now_ms cạnh đó;
// patch_engine.py kiểm khoảng cách trước khi vá.
namespace mialgo {
struct MiImageBuffer { int format, w, h, strideY, strideUV, pad[5]; uint8_t *y, *uv; };
struct SkinBeautifier {
    double now_ms();
    int processYUVArcsoft(MiImageBuffer *in, MiImageBuffer *out);
    void setUi9_BeautyParamsValue(bool, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int);
};
struct MiaNodeSkinBeautifier {
    bool isNodeEnabled(void *meta);
    void updateBeautyParams(void *meta);
};
}  // namespace mialgo
extern "C" char engine_mark[] __asm__("_ZN6mialgo14SkinBeautifier6now_msEv");
#define AT_YUV (0x5cd84 - 0x5dd18)
#define AT_SET (0x5bd5c - 0x5dd18)
#define AT_ON (0x5aeec - 0x5dd18)
#define AT_UPDATE (0x5b460 - 0x5dd18)
#define AT_STILL (0x9cd9c - 0x5dd18)

static int smooth;     // thanh "Mịn da" của app Camera
extern "C" void *meta_utils() __asm__("_ZN6mialgo13MetadataUtils11getInstanceEv");
extern "C" void meta_tag(void *self, void *meta, unsigned tag, void **data) __asm__("_ZN6mialgo13MetadataUtils11getTagValueEPvjPS1_");
static float focal;    // mm, 0 nếu không rõ. Ống 5x khoảng 22, ba ống kia đều dưới 9.
static bool natural;   // "Làm đẹp" đang tắt: không gọi bộ làm đẹp gốc, chỉ chạy phần thêm vào

static bool always() {
    return enabled("persist.vendor.camera.cas.auto") &&
           (enabled("persist.vendor.camera.cas.skin") || enabled("persist.vendor.camera.cas.enhance"));
}

// Bộ camera bỏ qua cả khâu làm đẹp khi mọi thanh trượt bằng 0. Khâu này chỉ có ở ảnh chụp.
EXPORT bool mialgo::MiaNodeSkinBeautifier::isNodeEnabled(void *meta) {
    return ((bool (*)(MiaNodeSkinBeautifier *, void *))(engine_mark + AT_ON))(this, meta) || always();
}

EXPORT void mialgo::MiaNodeSkinBeautifier::updateBeautyParams(void *meta) {
    ((void (*)(MiaNodeSkinBeautifier *, void *))(engine_mark + AT_UPDATE))(this, meta);
    bool &wanted = *((bool *)this + 0x1a18);   // có thanh nào khác 0 không
    natural = !wanted && always();
    void *lens = nullptr;
    if (meta) meta_tag(meta_utils(), meta, 0x80002, &lens);   // ANDROID_LENS_FOCAL_LENGTH
    focal = lens ? *(const float *)lens : 0;
    if (natural) wanted = true;
    if (enabled("persist.vendor.camera.cas.skin") && enabled("persist.vendor.camera.cas.touch")) TouchPrepare();
    if (enabled("persist.vendor.camera.cas.enhance") && enabled("persist.vendor.camera.cas.gpu")) {
        EnhanceWarm();
        if (enabled("persist.vendor.camera.cas.zoom")) MergeWarm();
    }
}

EXPORT void mialgo::SkinBeautifier::setUi9_BeautyParamsValue(bool m, int slim, int eye, int skin, int a, int b, int c, int d,
                                                             int e, int f, int g, int h, int i, int j, int k, int l) {
    smooth = natural ? 40 : skin;
    static std::once_flag once;
    if (enabled("persist.vendor.camera.cas.skin")) std::call_once(once, SkinPrepare);
    if (enabled("persist.vendor.camera.cas.skin") && enabled("persist.vendor.camera.cas.touch")) TouchPrepare();
    using Fn = void (*)(SkinBeautifier *, bool, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int);
    // Bộ làm đẹp gốc xoá hết vân da; để nó làm nhẹ, phần da do SkinPass lo.
    const int own = enabled("persist.vendor.camera.cas.skin") ? (skin + 4) / 8 : skin;
    ((Fn)(engine_mark + AT_SET))(this, m, slim, eye, own, a, b, c, d, e, f, g, h, i, j, k, l);
}

EXPORT int mialgo::SkinBeautifier::processYUVArcsoft(MiImageBuffer *in, MiImageBuffer *out) {
    using Fn = int (*)(SkinBeautifier *, MiImageBuffer *, MiImageBuffer *);
    // Bộ camera đưa vào và nhận ra cùng một vùng nhớ, nên bỏ qua bộ gốc thì ảnh vẫn nguyên.
    const bool skip = natural && in && out && in->y == out->y;
    const int rc = skip ? 0 : ((Fn)(engine_mark + AT_YUV))(this, in, out);
    if (!out || !out->y || !out->uv || (out->format != 0x23 && out->format != 0x11)) return rc;
    const double t = now();
    const bool crFirst = out->format == 0x11;
    std::vector<float> ai(2 * 256 * 256);
    int turn = 0;
    const int known = SkinMask(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, ai.data(), &turn);
    float white = 0, skin = 0, noise = 0, soft = 0;
    const bool tele = focal > 14 && focal < 60;
    bool gpu = false;
    const int w = out->w, h = out->h;
    const size_t area = (size_t)w * h, whole = area + (size_t)w * (h / 2);
    // Có người: nhánh da và nhánh nét cùng nhìn một ảnh gốc, chạy song song, rồi Settle gộp và soát lại với
    // ảnh gốc. Cần thêm hai bản sao nên ảnh quá lớn, hoặc hết bộ nhớ, thì chạy nối đuôi như trước.
    std::unique_ptr<uint8_t[]> first, detail;
    if (known && area <= 20000000 && w >= 512 && h >= 512 && !(w & 1) && !(h & 1) && out->strideY >= w && out->strideUV >= w &&
        enabled("persist.vendor.camera.cas.cross") && enabled("persist.vendor.camera.cas.skin") && enabled("persist.vendor.camera.cas.enhance")) {
        first.reset(new (std::nothrow) uint8_t[whole]);
        detail.reset(new (std::nothrow) uint8_t[whole]);
    }
    const bool cross = first && detail;
    std::thread other;
    if (known && enabled("persist.vendor.camera.cas.skin")) {   // không có người thì không đoán da theo màu
        const float level = std::clamp(smooth, 0, 100) / 100.f;
        white = WhitePass(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, 1, ai.data());
        if (cross) {
            for (int y = 0; y < h; y++) memcpy(&first[(size_t)y * w], out->y + (size_t)y * out->strideY, w);
            for (int y = 0; y < h / 2; y++) memcpy(&first[area + (size_t)y * w], out->uv + (size_t)y * out->strideUV, w);
            memcpy(detail.get(), first.get(), whole);
            const bool useGpu = enabled("persist.vendor.camera.cas.gpu");
            other = std::thread([&, useGpu] { noise = EnhancePass(detail.get(), w, &detail[area], w, w, h, crFirst, ai.data(), useGpu, &gpu, &soft, tele); });
        }
        if (enabled("persist.vendor.camera.cas.touch"))
            TouchPass(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, ai.data(), known == 2, turn);
        skin = SkinPass(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, level, ai.data(), known == 2);
    }
    if (!known && enabled("persist.vendor.camera.cas.enhance"))   // cảnh không người: chỉ gỡ ám màu
        white = WhitePass(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, 1);
    const double t2 = now();
    if (cross) {
        other.join();
        const double t3 = now();
        SettleInfo i;
        Settle(first.get(), &first[area], detail.get(), &detail[area], out->y, out->strideY, out->uv, out->strideUV, w, h, crFirst, ai.data(), &i);
        LOG("soát chéo: chờ %.0f ms, gộp %.0f ms, bớt trùng %.1f, vân da %.2f -> %.2f, kéo lại %.0f%% da, bù sắc %.1f", t3 - t2, now() - t3, i.twice, i.before, i.after, i.back * 100, i.life);
    } else if (enabled("persist.vendor.camera.cas.enhance"))
        noise = EnhancePass(out->y, out->strideY, out->uv, out->strideUV, out->w, out->h, crFirst, known ? ai.data() : nullptr,
                            enabled("persist.vendor.camera.cas.gpu"), &gpu, &soft, tele);
    LOG("ảnh %dx%d: ống %.1f mm, %s, người %d, mịn da %d, chỉnh trắng %.1f, da %.1f%%, nhiễu %.2f, độ mềm %.2f, %.0f + %.0f ms (%s)", out->w, out->h, focal,
        natural ? "mặc định" : "làm đẹp", known, smooth, white, skin * 100, noise, soft, t2 - t, now() - t2, gpu ? "GPU" : "CPU");
    return rc;
}

// ---------------------------------------------------------------- gộp ảnh khi zoom
// Từ 2x trở lên app chụp liền 10 ảnh rồi giao cho hàm này (mialgo::SR::process_still).
struct ZoomRect { void *vt; unsigned w, h, left, top; };
struct ZoomConfig { const char *name, *path; int camera; };
using Buffer = mialgo::MiImageBuffer;
static_assert(offsetof(Buffer, y) == 0x28 && offsetof(Buffer, uv) == 0x30, "");
extern "C" EXPORT void zoom_still(void *self, Buffer *in, Buffer *out, unsigned n, const ZoomRect *r, unsigned iso, unsigned long exposure,
                                  const ZoomConfig *cfg, int ten, bool last)
    __asm__("_ZN6mialgo2SR13process_stillEPNS_13MiImageBufferES2_jN9almalence4RectEjmPK10ConfigInfoib");

extern "C" EXPORT void zoom_still(void *self, Buffer *in, Buffer *out, unsigned n, const ZoomRect *r, unsigned iso, unsigned long exposure,
                                  const ZoomConfig *cfg, int ten, bool last) {
    const double t = now();
    const bool moon = cfg && cfg->name && !strcmp(cfg->name, "moon");
    if (enabled("persist.vendor.camera.cas.zoom") && enabled("persist.vendor.camera.cas.gpu") && in && out && r && !ten && !last && !moon && n >= 3 && n <= 16) {
        MergeJob j{};
        bool ok = out->y && out->uv && (out->format == 0x23 || out->format == 0x11);
        for (unsigned k = 0; k < n; k++) {   // mảng gốc, mỗi phần tử 0x50 byte
            const Buffer &b = *(const Buffer *)((const char *)in + k * 0x50);
            ok = ok && b.y && b.uv && b.format == out->format && b.w == in->w && b.h == in->h && b.strideY == in->strideY;
            j.frame[k] = {b.y, b.uv};
        }
        j.n = (int)n; j.w = in->w; j.h = in->h; j.ys = j.uvs = in->strideY;
        j.left = (int)r->left; j.top = (int)r->top; j.cw = (int)r->w; j.ch = (int)r->h;
        j.oy = out->y; j.ouv = out->uv; j.W = out->w; j.H = out->h; j.oys = j.ouvs = out->strideY;
        MergeInfo i{};
        if (ok && MergeBurst(j, &i)) {
            LOG("zoom: %d/%u ảnh, gốc %d, %dx%d -> %dx%d, ISO %u, nhiễu %.2f, rung %.1f, %.0f ms", i.used, n, i.ref, j.cw, j.ch, j.W, j.H,
                iso, i.noise, i.shift, now() - t);
            return;
        }
        LOG("zoom: để bộ gốc làm (%u ảnh %dx%d, vùng %d,%d %dx%d)", n, in->w, in->h, j.left, j.top, j.cw, j.ch);
    }
    using Fn = void (*)(void *, Buffer *, Buffer *, unsigned, const ZoomRect *, unsigned, unsigned long, const ZoomConfig *, int, bool);
    ((Fn)(engine_mark + AT_STILL))(self, in, out, n, r, iso, exposure, cfg, ten, last);
}
