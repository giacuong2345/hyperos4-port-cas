// Nối bộ giải mã video C2 với dịch vụ VPP của Qualcomm (tăng cường hình ảnh AIE
// và bù khung hình FRC), để hai công tắc trong hộp công cụ video của HyperOS
// (debug.media.video.vpp, debug.media.video.frc) có tác dụng trở lại. Bản gốc chỉ
// hoạt động qua OMX, thứ Android 17 đã bỏ.
//
// Nguyên tắc: tắt công tắc thì khung hình đi thẳng, không qua luồng hay bộ đệm nào
// của lớp này. Bật mà VPP từ chối, lỗi, chậm hoặc treo thì trả khung hình gốc.
#include <C2AllocatorGralloc.h>
#include <C2Buffer.h>
#include <C2Component.h>
#include <C2Config.h>
#include <C2PlatformSupport.h>
#include <C2Work.h>
#include <cutils/native_handle.h>
#include <dlfcn.h>
#include <sys/system_properties.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "vpp_filter.h"

extern "C" int __android_log_print(int, const char*, const char*, ...)
        __attribute__((format(printf, 3, 4)));
#define LOGI(...) __android_log_print(4, "cas-vpp", __VA_ARGS__)
#define LOGW(...) __android_log_print(5, "cas-vpp", __VA_ARGS__)

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// ---- Giao diện nhị phân của libvppclient.so (bố cục lấy từ chính thư viện) ----

enum { PORT_IN = 0, PORT_OUT = 1 };
enum { FMT_NV12_UBWC = 3, FMT_TP10_UBWC = 5 };
enum { CTRL_AIE = 5, CTRL_FRC = 6 };
enum { PROP_CODEC = 0, PROP_FPS = 2 };
enum { EVENT_ERROR = 4 };

struct VppMem { int32_t fd; uint32_t offset, alloc, filled, valid; };
struct VppBuffer {
    VppMem pixel;
    uint32_t pad0[3];
    VppMem extra;
    uint32_t pad1[3];
    uint32_t flags;
    uint32_t pad2;
    uint64_t timestamp;
    void* cookieInToOut;
    void* cookie;
    native_handle_t* gralloc;
};
static_assert(offsetof(VppBuffer, extra) == 0x20 && offsetof(VppBuffer, flags) == 0x40 &&
              offsetof(VppBuffer, timestamp) == 0x48 && offsetof(VppBuffer, cookie) == 0x58 &&
              offsetof(VppBuffer, gralloc) == 0x60 && sizeof(VppBuffer) == 0x68);

struct VppCallbacks {
    void* self;
    void (*inputDone)(void*, VppBuffer*);
    void (*outputDone)(void*, VppBuffer*);
    void (*event)(void*, const uint32_t*);
};
struct VppPort { uint32_t height, width, stride, scanlines, format; };
struct VppProp { uint32_t type, value; };
struct FrcSegment { uint32_t mode, level, interp, reserved; uint64_t start, extra; };
struct VppControl {
    uint32_t mode, type;
    union {
        uint32_t aie[9];
        struct { FrcSegment* segments; uint32_t count; } frc;
        uint8_t raw[0x108];
    };
};
static_assert(sizeof(VppControl) == 0x110 && sizeof(VppPort) == 20);

struct VppApi {
    void (*ctor)(void*);
    void* (*init)(void*, uint32_t, const VppCallbacks*);
    void (*term)(void*);
    uint32_t (*setCtrl)(void*, const VppControl*, void*);
    uint32_t (*setParameter)(void*, uint32_t, const VppPort*);
    uint32_t (*setVidProp)(void*, VppProp);
    uint32_t (*queueBuf)(void*, uint32_t, VppBuffer*);
    uint32_t (*flush)(void*, uint32_t);
    void (*incStrong)(const void*, const void*);
    void (*decStrong)(const void*, const void*);

    static const VppApi* get() {
        static const VppApi* api = load();
        return api;
    }

private:
    static const VppApi* load() {
        static VppApi a;
        void* h = dlopen("libvppclient.so", RTLD_NOW);
        if (!h) {
            LOGW("libvppclient: %s", dlerror());
            return nullptr;
        }
        bool ok = true;
        auto sym = [&](auto& f, const char* n) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(h, n));
            ok = ok && f;
        };
        sym(a.ctor, "_ZN7android9VppClientC1Ev");
        sym(a.init, "_ZN7android9VppClient4initEj13vpp_callbacks");
        sym(a.term, "_ZN7android9VppClient4termEv");
        sym(a.setCtrl, "_ZN7android9VppClient7setCtrlE11hqv_controlP16vpp_requirements");
        sym(a.setParameter, "_ZN7android9VppClient12setParameterE8vpp_port14vpp_port_param");
        sym(a.setVidProp, "_ZN7android9VppClient10setVidPropE14video_property");
        sym(a.queueBuf, "_ZN7android9VppClient8queueBufE8vpp_portP10vpp_buffer");
        sym(a.flush, "_ZN7android9VppClient5flushE8vpp_port");
        sym(a.incStrong, "_ZNK7android7RefBase9incStrongEPKv");
        sym(a.decStrong, "_ZNK7android7RefBase9decStrongEPKv");
        if (!ok) LOGW("libvppclient: thiếu hàm");
        return ok ? &a : nullptr;
    }
};

// ---- Khung hình ----

struct Geometry {
    uint32_t width = 0, height = 0, format = 0;
    bool operator==(const Geometry& o) const {
        return width == o.width && height == o.height && format == o.format;
    }
};

uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

VppPort portOf(const Geometry& g) {
    if (g.format == FMT_NV12_UBWC)
        return {g.height, g.width, alignUp(g.width, 128), alignUp(g.height, 32), g.format};
    return {g.height, g.width, alignUp(alignUp(g.width, 192) * 4 / 3, 256),
            alignUp(g.height, 16), g.format};
}

// Dung lượng khung UBWC: 2 mặt phẳng dữ liệu và 2 mặt phẳng mô tả nén.
uint32_t frameSize(const Geometry& g) {
    const VppPort p = portOf(g);
    const bool ten = g.format == FMT_TP10_UBWC;
    const uint32_t tw = ten ? 48 : 32, th = ten ? 4 : 8;
    const uint32_t hw = (g.width + 1) / 2, hh = (g.height + 1) / 2;
    auto page = [](uint32_t v) { return alignUp(v, 4096); };
    auto tiles = [](uint32_t v, uint32_t t) { return (v + t - 1) / t; };
    return page(p.stride * p.scanlines) + page(p.stride * alignUp(hh, ten ? 16 : 32)) +
           page(alignUp(tiles(g.width, tw), 64) * alignUp(tiles(g.height, th), 16)) +
           page(alignUp(tiles(hw, tw / 2), 64) * alignUp(tiles(hh, th), 16));
}

// Các số nguyên của private_handle_t (gralloc của Qualcomm), sau 2 fd.
enum { H_FD = 0, H_FLAGS = 3, H_FORMAT = 8, H_SIZE = 15, H_NUM = 16 };
constexpr int FLAG_UBWC = 0x08000000;

bool describe(const C2Handle* h, uint32_t width, uint32_t height, Geometry* g) {
    if (!h || h->numFds != 2 || h->numFds + h->numInts < H_NUM) return false;
    const uint32_t fmt = h->data[H_FORMAT];
    uint32_t vpp;
    if (fmt == 0x7FA30C06 || (fmt == 0x7FA30C04 && (h->data[H_FLAGS] & FLAG_UBWC)))
        vpp = FMT_NV12_UBWC;
    else if (fmt == 0x7FA30C09)
        vpp = FMT_TP10_UBWC;
    else
        return false;
    *g = {width, height, vpp};
    if (width < 64 || height < 64 || std::max(width, height) > 4096 ||
        std::min(width, height) > 2176)
        return false;
    return frameSize(*g) <= uint32_t(h->data[H_SIZE]);
}

struct Modes {
    bool aie = false, frc = false, sharp = false;
    bool enhance() const { return aie || sharp; }
    bool any() const { return enhance() || frc; }
    bool operator==(const Modes& o) const {
        return aie == o.aie && frc == o.frc && sharp == o.sharp;
    }
};

bool propOn(const char* name) {
    char v[PROP_VALUE_MAX] = {};
    __system_property_get(name, v);
    return !strcmp(v, "true") || !strcmp(v, "1");
}

// VPP của SM8250 không có bộ siêu phân giải (AIS). Nút đó dùng bộ làm nét chi tiết của AIE.
Modes requested() {
    return {propOn("debug.media.video.vpp"), propOn("debug.media.video.frc"),
            propOn("debug.media.video.ais")};
}

// ---- Phiên VPP ----

struct Buf {
    VppBuffer vb{};
    native_handle_t* handle = nullptr;
    std::shared_ptr<C2Buffer> in;
    std::shared_ptr<C2GraphicBlock> out;
    ~Buf() {
        if (handle) native_handle_delete(handle);  // fd thuộc khối C2, không đóng ở đây
    }
};

class Session {
public:
    struct Done { Buf* buf; bool output; };

    const Geometry geo;
    const Modes modes;
    const uint32_t codec, fps;
    enum State { OPENING, READY, FAILED };
    std::atomic<State> state{OPENING};

    Session(Geometry g, Modes m, uint32_t c, uint32_t f, std::function<void()> wake)
        : geo(g), modes(m), codec(c), fps(f), mWake(std::move(wake)) {}

    // Mở có thể mất vài chục ms (hoặc lâu hơn nếu dịch vụ chưa chạy) nên có luồng riêng.
    static void openAsync(const std::shared_ptr<Session>& s) {
        std::thread([s] {
            const bool ok = s->open();
            s->state = ok ? READY : FAILED;
            s->wake();
        }).detach();
    }

    ~Session() { close(); }

    void detachOwner() {
        std::lock_guard<std::mutex> l(mWakeLock);
        mWake = nullptr;
    }

    bool queue(uint32_t port, std::unique_ptr<Buf> b) {
        Buf* raw = b.get();
        {
            std::lock_guard<std::mutex> l(mLock);
            mHeld[raw] = std::move(b);
        }
        const uint32_t r = VppApi::get()->queueBuf(mClient, port, &raw->vb);
        if (r == 0) return true;
        LOGW("queueBuf(%u) lỗi %u", port, r);
        std::lock_guard<std::mutex> l(mLock);
        mHeld.erase(raw);
        return false;
    }

    // Lấy các bộ đệm VPP đã trả.
    std::vector<std::pair<std::unique_ptr<Buf>, bool>> take() {
        std::vector<std::pair<std::unique_ptr<Buf>, bool>> r;
        std::lock_guard<std::mutex> l(mLock);
        for (const Done& d : mDone) {
            auto it = mHeld.find(d.buf);
            if (it == mHeld.end()) continue;
            r.emplace_back(std::move(it->second), d.output);
            mHeld.erase(it);
        }
        mDone.clear();
        return r;
    }

    bool error() const { return mError; }

    // Đòi lại mọi bộ đệm đang nằm trong VPP.
    bool flush() {
        const VppApi* api = VppApi::get();
        api->flush(mClient, PORT_IN);
        api->flush(mClient, PORT_OUT);
        std::unique_lock<std::mutex> l(mLock);
        const bool ok = mReturned.wait_for(l, milliseconds(300),
                                           [&] { return mDone.size() >= mHeld.size(); });
        for (const Done& d : mDone) mHeld.erase(d.buf);
        mDone.clear();
        return ok;
    }

private:
    bool open() {
        const VppApi* api = VppApi::get();
        if (!api) return false;
        // Kích thước thật của VppClient khoảng 0x250 byte; cấp dư.
        mClient = ::operator new(4096);
        memset(mClient, 0, 4096);
        api->ctor(mClient);
        api->incStrong(mClient, this);
        const VppCallbacks cb = {
            this,
            [](void* s, VppBuffer* b) { static_cast<Session*>(s)->done(b, false); },
            [](void* s, VppBuffer* b) { static_cast<Session*>(s)->done(b, true); },
            [](void* s, const uint32_t* e) {
                if (e[0] != EVENT_ERROR) return;
                static_cast<Session*>(s)->mError = true;
                static_cast<Session*>(s)->wake();
            }};
        if (!api->init(mClient, 0, &cb)) {
            LOGW("VPP từ chối mở phiên");
            return false;
        }
        mInited = true;

        alignas(8) uint8_t req[0x200] = {};
        uint32_t r = 0;
        FrcSegment seg = {1, uint32_t(modes.frc ? 3 : 0), uint32_t(modes.frc), 0, 0, 0};
        VppControl c{};
        c.mode = 2;
        c.type = CTRL_FRC;
        c.frc = {&seg, 1};
        if (modes.frc) r |= api->setCtrl(mClient, &c, req);
        c = {};
        c.mode = 2;
        c.type = CTRL_AIE;
        aieLevels(c.aie);
        if (modes.enhance()) r |= api->setCtrl(mClient, &c, req);
        r |= api->setVidProp(mClient, {PROP_CODEC, codec});
        const VppPort p = portOf(geo);
        const uint32_t out = api->setParameter(mClient, PORT_OUT, &p);
        const uint32_t in = api->setParameter(mClient, PORT_IN, &p);
        const uint32_t f = api->setVidProp(mClient, {PROP_FPS, fps});
        uint64_t latency;
        memcpy(&latency, req + 0x40, 8);
        LOGI("mở %ux%u fmt=%u fps=%u aie=%d nét=%d frc=%d: ctrl=%u cổng=%u/%u fps=%u trễ=%llu",
             geo.width, geo.height, geo.format, fps, modes.aie, modes.sharp, modes.frc, r, in, out, f,
             (unsigned long long)latency);
        return r == 0 && in == 0 && out == 0;
    }

    // Mức tăng cường theo độ phân giải, đúng bảng của Xiaomi cho máy này.
    void aieLevels(uint32_t* v) const {
        static constexpr struct { uint32_t pixels, cade, sat, ace, bright; } kTable[] = {
            {352 * 288, 6, 55, 35, 10},   {640 * 480, 7, 55, 36, 15},
            {448 * 960, 8, 55, 37, 20},   {1280 * 720, 8, 55, 38, 20},
            {1920 * 1088, 8, 58, 40, 20}, {4096 * 2160, 8, 60, 41, 20},
            {~0u, 8, 62, 41, 20}};
        const auto* t = kTable;
        while (geo.width * geo.height > t->pixels) ++t;
        // Bảng của Xiaomi chỉ làm nét rất nhẹ (thang 0-100). Chỉ mỗi nút siêu phân giải
        // thì làm nét mà không đụng tới màu và độ sáng.
        const uint32_t cade = modes.sharp ? 30 : t->cade;
        const uint32_t level[9] = {2, 1, cade, modes.aie, t->sat, t->sat, t->ace, t->bright, 0};
        memcpy(v, level, sizeof(level));
    }

    void close() {
        if (!mClient) return;
        const VppApi* api = VppApi::get();
        if (mInited) {
            if (!flush()) LOGW("VPP không trả đủ bộ đệm khi đóng");
            api->term(mClient);
        }
        api->decStrong(mClient, this);
        mClient = nullptr;
    }

    void done(VppBuffer* b, bool output) {
        {
            std::lock_guard<std::mutex> l(mLock);
            mDone.push_back({static_cast<Buf*>(b->cookie), output});
            mReturned.notify_all();
        }
        wake();
    }

    void wake() {
        std::lock_guard<std::mutex> l(mWakeLock);
        if (mWake) mWake();
    }

    void* mClient = nullptr;
    bool mInited = false;
    std::atomic<bool> mError{false};
    std::mutex mLock;
    std::condition_variable mReturned;
    std::map<Buf*, std::unique_ptr<Buf>> mHeld;
    std::vector<Done> mDone;
    std::mutex mWakeLock;
    std::function<void()> mWake;
};

// ---- Bộ giải mã đã bọc ----

constexpr size_t kDepthAie = 3;       // số khung hình chờ trong VPP
constexpr size_t kDepthFrc = 4;
constexpr uint32_t kExtraAie = 6;     // bộ đệm màn hình xin thêm khi bật
constexpr uint32_t kExtraFrc = 12;
constexpr int kMaxFailures = 3;

// Đang ở trong luồng của bộ giải mã: không được huỷ nó ngay tại đây.
thread_local int tInDecoder = 0;
struct InDecoder {
    InDecoder() { ++tInDecoder; }
    ~InDecoder() { --tInDecoder; }
};

class Decoder : public C2Component, public std::enable_shared_from_this<Decoder> {
public:
    static std::shared_ptr<Decoder> make(std::shared_ptr<C2Component> inner, uint32_t codec) {
        return std::shared_ptr<Decoder>(new Decoder(std::move(inner), codec), [](Decoder* d) {
            if (tInDecoder) std::thread([d] { delete d; }).detach();
            else delete d;
        });
    }

    ~Decoder() override {
        // Bộ giải mã phải dừng gọi vào đây trước khi luồng xử lý kết thúc.
        mInner.reset();
        {
            std::lock_guard<std::mutex> l(mLock);
            mExit = true;
            mWakeup.notify_all();
        }
        if (mThread.joinable()) mThread.join();
    }

    c2_status_t setListener_vb(const std::shared_ptr<Listener>& listener,
                               c2_blocking_t mayBlock) override {
        std::shared_ptr<Listener> hook;
        if (listener) hook = std::make_shared<Hook>(weak_from_this());
        {
            std::lock_guard<std::mutex> l(mListenerLock);
            mListener = listener;
        }
        return mInner->setListener_vb(hook, mayBlock);
    }
    c2_status_t queue_nb(std::list<std::unique_ptr<C2Work>>* const items) override {
        return mInner->queue_nb(items);
    }
    c2_status_t announce_nb(const std::vector<C2WorkOutline>& items) override {
        return mInner->announce_nb(items);
    }
    c2_status_t flush_sm(flush_mode_t mode,
                         std::list<std::unique_ptr<C2Work>>* const flushed) override {
        const c2_status_t r = mInner->flush_sm(mode, flushed);
        std::list<std::unique_ptr<C2Work>> mine;
        command(FLUSH, &mine);
        if (flushed) flushed->splice(flushed->begin(), mine);
        return r;
    }
    c2_status_t drain_nb(drain_mode_t mode) override { return mInner->drain_nb(mode); }
    c2_status_t start() override { return mInner->start(); }
    c2_status_t stop() override { return end(mInner->stop()); }
    c2_status_t reset() override { return end(mInner->reset()); }
    c2_status_t release() override { return end(mInner->release()); }
    std::shared_ptr<C2ComponentInterface> intf() override { return mInner->intf(); }

    void setPool(const std::shared_ptr<C2BlockPool>& pool) {
        std::lock_guard<std::mutex> l(mLock);
        mPool = pool;
    }

private:
    Decoder(std::shared_ptr<C2Component> inner, uint32_t codec)
        : mInner(std::move(inner)), mCodec(codec) {}

    enum Command { NONE, FLUSH, END };

    struct Hook : Listener {
        std::weak_ptr<Decoder> owner;
        explicit Hook(std::weak_ptr<Decoder> o) : owner(std::move(o)) {}
        void onWorkDone_nb(std::weak_ptr<C2Component>,
                           std::list<std::unique_ptr<C2Work>> items) override {
            const InDecoder guard;
            if (auto o = owner.lock()) o->onWorkDone(std::move(items));
        }
        void onTripped_nb(std::weak_ptr<C2Component>,
                          std::vector<std::shared_ptr<C2SettingResult>> r) override {
            const InDecoder guard;
            if (auto o = owner.lock())
                if (auto l = o->listener()) l->onTripped_nb(o, std::move(r));
        }
        void onError_nb(std::weak_ptr<C2Component>, uint32_t code) override {
            const InDecoder guard;
            if (auto o = owner.lock())
                if (auto l = o->listener()) l->onError_nb(o, code);
        }
    };

    struct Item {
        std::unique_ptr<C2Work> work;
        uint64_t ts = 0;
        bool pending = false;
        Clock::time_point since;
        std::shared_ptr<C2GraphicBlock> out;
        std::vector<std::pair<uint64_t, std::shared_ptr<C2GraphicBlock>>> between;
    };

    std::shared_ptr<Listener> listener() {
        std::lock_guard<std::mutex> l(mListenerLock);
        return mListener;
    }

    void send(std::list<std::unique_ptr<C2Work>> items) {
        if (items.empty()) return;
        if (auto l = listener()) l->onWorkDone_nb(weak_from_this(), std::move(items));
    }

    // Luồng của bộ giải mã.
    void onWorkDone(std::list<std::unique_ptr<C2Work>> items) {
        std::lock_guard<std::mutex> order(mOrderLock);
        if (!mActive) {
            if ((mPoll++ & 15) == 0 && requested().any()) {
                activate();
            } else {
                send(std::move(items));
                return;
            }
        }
        std::lock_guard<std::mutex> l(mLock);
        for (auto& w : items) mIn.push_back(std::move(w));
        mWakeup.notify_all();
    }

    void activate() {
        C2PortActualDelayTuning::output delay(0u);
        mDelay = mInner->intf()->query_vb({&delay}, {}, C2_MAY_BLOCK, nullptr) == C2_OK
                         ? delay.value : 0;
        mActive = true;
        std::lock_guard<std::mutex> l(mLock);
        if (!mThread.joinable()) mThread = std::thread([this] { run(); });
        LOGI("bật xử lý video, độ trễ gốc %u khung", mDelay);
    }

    c2_status_t end(c2_status_t r) {
        std::list<std::unique_ptr<C2Work>> dropped;
        command(END, &dropped);
        std::lock_guard<std::mutex> order(mOrderLock);
        mActive = false;
        mPoll = 0;
        return r;
    }

    void command(Command c, std::list<std::unique_ptr<C2Work>>* out) {
        std::unique_lock<std::mutex> l(mLock);
        if (!mThread.joinable()) return;
        mCommand = c;
        mWakeup.notify_all();
        mAck.wait(l, [&] { return mCommand == NONE; });
        out->splice(out->end(), mReturned);
    }

    // ---- Từ đây trở xuống chỉ chạy trên luồng xử lý ----

    void run() {
        std::unique_lock<std::mutex> l(mLock);
        while (!mExit) {
            if (mCommand != NONE) {
                const Command c = mCommand;
                l.unlock();
                std::list<std::unique_ptr<C2Work>> all;
                for (Item& i : mItems) all.push_back(std::move(i.work));
                mItems.clear();
                if (c == END) {
                    dropSession();
                    resetStats();
                } else if (mSession && mSession->state == Session::READY) {
                    mSession->flush();
                    mOutQueued = 0;
                }
                mLastTs = mLastMain = 0;
                l.lock();
                for (auto& w : mIn) all.push_back(std::move(w));
                mIn.clear();
                for (auto& w : all)
                    for (auto& wl : w->worklets)
                        if (wl) wl->output.buffers.clear();
                mReturned = std::move(all);
                mCommand = NONE;
                mAck.notify_all();
                continue;
            }
            std::unique_ptr<C2Work> work;
            const bool room = pendingCount() < depth();
            const size_t backlog = mIn.size();
            if (!mIn.empty() && room) {
                work = std::move(mIn.front());
                mIn.pop_front();
            } else if (!mSignal) {
                const auto wait = mItems.empty() ? milliseconds(1000) : milliseconds(20);
                mWakeup.wait_for(l, wait, [&] {
                    return mExit || mSignal || mCommand != NONE || (!mIn.empty() && room);
                });
            }
            mSignal = false;
            l.unlock();
            collect();
            if (work) admit(std::move(work));
            watch(backlog);
            emit();
            l.lock();
        }
        l.unlock();
        mItems.clear();
        dropSession();
    }

    size_t pendingCount() const {
        return std::count_if(mItems.begin(), mItems.end(), [](const Item& i) { return i.pending; });
    }

    size_t depth() const {
        return mSession && mSession->modes.frc ? kDepthFrc : kDepthAie;
    }

    void resetStats() {
        mFailures = 0;
        mNoFrc = false;
        mAnnounced = false;
        mFps = mFpsCount = 0;
        mModes = {};
        mFrames = 0;
    }

    static std::shared_ptr<C2Buffer> graphicOf(const C2Work& w) {
        if (w.worklets.size() != 1 || !w.worklets.front()) return nullptr;
        const auto& bufs = w.worklets.front()->output.buffers;
        if (bufs.size() != 1 || !bufs[0] || bufs[0]->data().type() != C2BufferData::GRAPHIC ||
            bufs[0]->data().graphicBlocks().size() != 1)
            return nullptr;
        return bufs[0];
    }

    void admit(std::unique_ptr<C2Work> work) {
        Item item;
        item.since = Clock::now();
        std::shared_ptr<C2Buffer> buf = graphicOf(*work);
        if (buf) {
            if ((mFrames++ & 7) == 0) {
                const Modes now = requested();
                if (!(now == mModes)) {  // người dùng vừa gạt công tắc: thử lại từ đầu
                    mFailures = 0;
                    mNoFrc = false;
                }
                mModes = now;
            }
            item.ts = work->worklets.front()->output.ordinal.timestamp.peekull();
            measure(item.ts);
            if (prepare(*buf)) item.pending = submit(buf, item.ts);
        }
        item.work = std::move(work);
        mItems.push_back(std::move(item));
    }

    // Ước lượng tốc độ khung hình từ mốc thời gian (micro giây).
    void measure(uint64_t ts) {
        if (mLastTs && ts > mLastTs && ts - mLastTs < 1000000) {
            const uint32_t fps = uint32_t((1000000 + (ts - mLastTs) / 2) / (ts - mLastTs));
            if (mFpsCount && fps + 2 >= mFps && fps <= mFps + 2) {
                if (mFpsCount < 100) ++mFpsCount;
            } else {
                mFps = fps;
                mFpsCount = 1;
            }
        }
        mLastTs = ts;
    }

    // Phiên VPP hợp với khung hình này đã sẵn sàng chưa.
    bool prepare(const C2Buffer& buf) {
        const C2ConstGraphicBlock block = buf.data().graphicBlocks().front();
        Geometry g;
        Modes m = mModes;
        const bool usable = describe(block.handle(), block.width(), block.height(), &g);
        const uint32_t longSide = std::max(g.width, g.height), shortSide = std::min(g.width, g.height);
        // Điều kiện của bản gốc: bù khung hình chỉ cho video 8 bit, tối đa 30 hình/giây.
        if (g.format != FMT_NV12_UBWC || longSide > 1920 || shortSide > 1280 || shortSide <= 300 ||
            longSide <= 400 || mNoFrc)
            m.frc = false;
        if (longSide > 1920 || shortSide > 1088) m.sharp = false;  // video 2K trở lên đã đủ nét
        if (mSession) {
            // Giữ quyết định về tốc độ của phiên đang mở, tránh mở đi mở lại.
            if (m.frc) m.frc = mSession->modes.frc || (mFpsCount >= 3 && mFps <= 30);
            if (usable && mSession->geo == g && mSession->modes == m) {
                if (mSession->state == Session::FAILED) {
                    // Không bù được khung hình thì vẫn thử tăng cường hình ảnh.
                    if (m.frc && m.enhance()) mNoFrc = true;
                    return false;
                }
                return mSession->state == Session::READY;
            }
            releasePending();
            dropSession();
        }
        if (m.frc && mFpsCount >= 3 && mFps > 30) m.frc = false;
        if (!usable || !m.any() || mFailures >= kMaxFailures || mFpsCount < 3) return false;
        {
            std::lock_guard<std::mutex> l(mLock);
            if (mPool.expired()) return false;
        }
        mSession = std::make_shared<Session>(g, m, mCodec, mFps, [this] {
            std::lock_guard<std::mutex> l(mLock);
            mSignal = true;
            mWakeup.notify_all();
        });
        Session::openAsync(mSession);
        return false;
    }

    std::unique_ptr<Buf> wrap(const C2Handle* h, uint64_t ts, bool input) {
        auto b = std::make_unique<Buf>();
        b->handle = android::UnwrapNativeCodec2GrallocHandle(h);
        if (!b->handle) return nullptr;
        const uint32_t size = h->data[H_SIZE], used = frameSize(mSession->geo);
        b->vb.pixel = {h->data[H_FD], 0, size, input ? used : 0, input ? used : size};
        b->vb.extra.fd = -1;
        b->vb.flags = input ? 0x40 : 0;
        b->vb.timestamp = input ? ts : 0;
        b->vb.cookie = b.get();
        b->vb.gralloc = b->handle;
        return b;
    }

    bool addOutput(const C2ConstGraphicBlock& like) {
        std::shared_ptr<C2BlockPool> pool;
        {
            std::lock_guard<std::mutex> l(mLock);
            pool = mPool.lock();
        }
        if (!pool) return false;
        uint32_t w, h, format, stride, generation, slot;
        uint64_t usage, id;
        android::_UnwrapNativeCodec2GrallocMetadata(like.handle(), &w, &h, &format, &usage, &stride,
                                                    &generation, &id, &slot);
        std::shared_ptr<C2GraphicBlock> block;
        c2_status_t r = C2_BLOCKING;
        for (int i = 0; i < 3 && r == C2_BLOCKING; ++i)
            r = pool->fetchGraphicBlock(w, h, format, android::C2AndroidMemoryUsage::FromGrallocUsage(usage),
                                        &block);
        Geometry g;
        if (r != C2_OK || !block || !describe(block->handle(), w, h, &g) || !(g == mSession->geo))
            return false;
        auto b = wrap(block->handle(), 0, false);
        if (!b) return false;
        b->out = block;
        if (!mSession->queue(PORT_OUT, std::move(b))) return false;
        ++mOutQueued;
        return true;
    }

    bool submit(const std::shared_ptr<C2Buffer>& buf, uint64_t ts) {
        const C2ConstGraphicBlock block = buf->data().graphicBlocks().front();
        const size_t need = (pendingCount() + 1) * (mSession->modes.frc ? 2 : 1);
        while (mOutQueued < need)
            if (!addOutput(block)) break;
        if (mOutQueued < pendingCount() + 1) {
            if (mStarved++ % 60 == 0) LOGW("thiếu bộ đệm màn hình, khung hình đi thẳng");
            return false;
        }
        auto b = wrap(block.handle(), ts, true);
        if (!b) return false;
        b->in = buf;
        return mSession->queue(PORT_IN, std::move(b));
    }

    // Nhận kết quả từ VPP.
    void collect() {
        if (!mSession || mSession->state != Session::READY) return;
        for (auto& [buf, output] : mSession->take()) {
            if (!output) continue;
            if (mOutQueued) --mOutQueued;
            if (buf->vb.pixel.filled == 0) continue;
            const uint64_t ts = buf->vb.timestamp;
            auto same = std::find_if(mItems.begin(), mItems.end(),
                                     [&](const Item& i) { return i.pending && i.ts == ts; });
            if (same != mItems.end()) {
                same->out = buf->out;
                same->pending = false;
                if (mBusyFrames) ++mBusyFrames;
                if (++mProcessed == 1) LOGI("VPP đã trả khung hình đầu tiên");
                if (++mGood >= 600) mFailures = 0;  // chạy ổn lâu mới quên lỗi cũ
                continue;
            }
            // Khung hình nội suy: hiện trước khung hình thật kế tiếp.
            auto next = std::find_if(mItems.begin(), mItems.end(),
                                     [&](const Item& i) { return i.pending && i.ts > ts; });
            if (next != mItems.end() && ts > mLastMain && mSession->modes.frc)
                next->between.emplace_back(ts, buf->out);
        }
    }

    // Không để khung hình nào bị giữ lâu.
    void watch(size_t backlog) {
        if (!mSession) return;
        if (mSession->state == Session::READY && mSession->error()) {
            fail("VPP báo lỗi");
            return;
        }
        // Khi VPP làm việc liên tục mà số hình mỗi giây vẫn thấp hơn video thì bỏ.
        if (backlog == 0 && pendingCount() < depth()) {
            mBusyFrames = 0;
            mSlow = 0;
        } else if (mBusyFrames == 0) {
            mBusySince = Clock::now();
            mBusyFrames = 1;
        } else if (mBusyFrames > 30) {
            const double sec = std::chrono::duration<double>(Clock::now() - mBusySince).count();
            mSlow = (mBusyFrames - 1) / sec < 0.9 * mFps ? mSlow + 1 : 0;
            mBusyFrames = 0;
            if (mSlow >= 2) {
                mFailures = kMaxFailures;
                fail("VPP không theo kịp video, tắt cho lần phát này");
                return;
            }
        }
        const auto first = std::find_if(mItems.begin(), mItems.end(),
                                        [](const Item& i) { return i.pending; });
        if (first == mItems.end()) return;
        const auto& last = mItems.back();
        const bool eos = !last.work->worklets.empty() && last.work->worklets.back() &&
                         (last.work->worklets.back()->output.flags & C2FrameData::FLAG_END_OF_STREAM);
        if (Clock::now() - first->since < milliseconds(eos ? 120 : 400)) return;
        // FRC giữ lại một khung hình chờ khung sau là bình thường.
        if (eos || (mSession->modes.frc && pendingCount() == 1))
            releasePending();
        else
            fail("VPP không trả khung hình");
    }

    void releasePending() {
        for (Item& i : mItems) i.pending = false;
    }

    void fail(const char* why) {
        LOGW("%s", why);
        ++mFailures;
        mGood = 0;
        releasePending();
        dropSession();
    }

    void dropSession() {
        if (!mSession) return;
        mSession->detachOwner();
        mSession.reset();
        mOutQueued = 0;
        mSlow = 0;
        mBusyFrames = 0;
    }

    static std::shared_ptr<C2Buffer> rebuild(const C2Buffer& from,
                                             const std::shared_ptr<C2GraphicBlock>& block) {
        const C2ConstGraphicBlock old = from.data().graphicBlocks().front();
        auto b = C2Buffer::CreateGraphicBuffer(block->share(old.crop(), C2Fence()));
        for (const auto& info : from.info()) b->setInfo(std::const_pointer_cast<C2Info>(info));
        return b;
    }

    void emit() {
        std::list<std::unique_ptr<C2Work>> ready;
        while (!mItems.empty() && !mItems.front().pending) {
            Item item = std::move(mItems.front());
            mItems.pop_front();
            if (item.work->worklets.empty() || !item.work->worklets.front()) {
                ready.push_back(std::move(item.work));
                continue;
            }
            C2FrameData& out = item.work->worklets.front()->output;
            if (item.out) {
                const std::shared_ptr<C2Buffer> old = out.buffers[0];
                for (auto& [ts, block] : item.between) {
                    auto w = std::make_unique<C2Work>();
                    w->input.flags = C2FrameData::flags_t(0);
                    w->input.ordinal = item.work->input.ordinal;
                    w->worklets.emplace_back(new C2Worklet);
                    C2FrameData& o = w->worklets.front()->output;
                    o.flags = C2FrameData::FLAG_INCOMPLETE;
                    o.ordinal = out.ordinal;
                    o.ordinal.timestamp = ts;
                    o.buffers.push_back(rebuild(*old, block));
                    w->workletsProcessed = 1;
                    w->result = C2_OK;
                    ready.push_back(std::move(w));
                }
                out.buffers[0] = rebuild(*old, item.out);
            }
            if (item.ts) mLastMain = item.ts;
            raiseDelay(&out);
            ready.push_back(std::move(item.work));
        }
        send(std::move(ready));
    }

    // Báo trình phát dành thêm bộ đệm màn hình cho phần đang nằm trong VPP.
    void raiseDelay(C2FrameData* out) {
        const uint32_t extra = mModes.frc ? kExtraFrc : kExtraAie;
        bool found = false;
        for (auto& p : out->configUpdate) {
            C2PortActualDelayTuning::output delay(0u);
            if (!p || !delay.updateFrom(*p)) continue;
            mDelay = delay.value;
            delay.value += extra;
            p = C2Param::Copy(delay);
            found = true;
        }
        if (!found && (!mAnnounced || mExtra != extra)) {
            C2PortActualDelayTuning::output delay(mDelay + extra);
            out->configUpdate.push_back(C2Param::Copy(delay));
        }
        mAnnounced = true;
        mExtra = extra;
    }

    std::shared_ptr<C2Component> mInner;
    const uint32_t mCodec;

    std::mutex mListenerLock;
    std::shared_ptr<Listener> mListener;

    std::mutex mOrderLock;  // giữ thứ tự khung hình khi chuyển chế độ
    bool mActive = false;
    uint32_t mPoll = 0;

    std::mutex mLock;
    std::condition_variable mWakeup, mAck;
    std::deque<std::unique_ptr<C2Work>> mIn;
    std::list<std::unique_ptr<C2Work>> mReturned;
    std::weak_ptr<C2BlockPool> mPool;
    Command mCommand = NONE;
    bool mSignal = false, mExit = false;
    std::thread mThread;

    std::deque<Item> mItems;
    std::shared_ptr<Session> mSession;
    Modes mModes;
    uint32_t mFrames = 0, mFps = 0, mFpsCount = 0, mDelay = 0, mExtra = 0;
    uint64_t mLastTs = 0, mLastMain = 0, mProcessed = 0, mStarved = 0, mGood = 0;
    size_t mOutQueued = 0;
    int mFailures = 0, mSlow = 0, mBusyFrames = 0;
    Clock::time_point mBusySince;
    bool mAnnounced = false, mNoFrc = false;
};

std::mutex gLock;
std::map<const C2Component*, std::weak_ptr<Decoder>> gDecoders;

uint32_t codecOf(const std::string& name) {
    static const std::map<std::string, uint32_t> k = {
        {"c2.qti.avc.decoder", 1},  {"c2.qti.mpeg2.decoder", 6}, {"c2.qti.hevc.decoder", 10},
        {"c2.qti.vp8.decoder", 11}, {"c2.qti.vp9.decoder", 12}};
    const auto it = k.find(name);
    return it == k.end() ? 0 : it->second;
}

class Store : public C2ComponentStore {
public:
    explicit Store(std::shared_ptr<C2ComponentStore> s) : mInner(std::move(s)) {}
    C2String getName() const override { return mInner->getName(); }
    c2_status_t createComponent(C2String name, std::shared_ptr<C2Component>* const c) override {
        const c2_status_t r = mInner->createComponent(name, c);
        const uint32_t codec = codecOf(name);
        if (r == C2_OK && c && *c && codec) {
            auto d = Decoder::make(*c, codec);
            std::lock_guard<std::mutex> l(gLock);
            for (auto it = gDecoders.begin(); it != gDecoders.end();)
                it = it->second.expired() ? gDecoders.erase(it) : std::next(it);
            gDecoders[c->get()] = d;
            *c = d;
        }
        return r;
    }
    c2_status_t createInterface(C2String name,
                                std::shared_ptr<C2ComponentInterface>* const i) override {
        return mInner->createInterface(name, i);
    }
    std::vector<std::shared_ptr<const C2Component::Traits>> listComponents() override {
        return mInner->listComponents();
    }
    c2_status_t copyBuffer(std::shared_ptr<C2GraphicBuffer> src,
                           std::shared_ptr<C2GraphicBuffer> dst) override {
        return mInner->copyBuffer(src, dst);
    }
    c2_status_t query_sm(const std::vector<C2Param*>& stack, const std::vector<C2Param::Index>& idx,
                         std::vector<std::unique_ptr<C2Param>>* const heap) const override {
        return mInner->query_sm(stack, idx, heap);
    }
    c2_status_t config_sm(const std::vector<C2Param*>& p,
                          std::vector<std::unique_ptr<C2SettingResult>>* const f) override {
        return mInner->config_sm(p, f);
    }
    std::shared_ptr<C2ParamReflector> getParamReflector() const override {
        return mInner->getParamReflector();
    }
    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const p) const override {
        return mInner->querySupportedParams_nb(p);
    }
    c2_status_t querySupportedValues_sm(std::vector<C2FieldSupportedValuesQuery>& f) const override {
        return mInner->querySupportedValues_sm(f);
    }

private:
    const std::shared_ptr<C2ComponentStore> mInner;
};

}  // namespace

// Vùng đệm màn hình được đăng ký theo đối tượng đã bọc, còn bộ giải mã hỏi bằng
// chính nó. Hàm này nằm ở tệp chạy nên được chọn trước bản trong libcodec2_vndk;
// nó chỉ đổi tên người hỏi rồi gọi bản gốc.
namespace android {
__attribute__((visibility("default")))
c2_status_t GetCodec2BlockPool(C2BlockPool::local_id_t id,
                               std::shared_ptr<const C2Component> component,
                               std::shared_ptr<C2BlockPool>* pool) {
    using Fn = c2_status_t (*)(C2BlockPool::local_id_t, std::shared_ptr<const C2Component>,
                               std::shared_ptr<C2BlockPool>*);
    const InDecoder guard;
    static const Fn real = reinterpret_cast<Fn>(dlsym(
            RTLD_NEXT, "_ZN7android18GetCodec2BlockPoolEmNSt3__110shared_ptrIK11C2ComponentEE"
                       "PNS1_I11C2BlockPoolEE"));
    if (!real) return C2_CORRUPTED;
    std::shared_ptr<Decoder> d;
    {
        std::lock_guard<std::mutex> l(gLock);
        const auto it = gDecoders.find(component.get());
        if (it != gDecoders.end()) d = it->second.lock();
    }
    if (!d) return real(id, component, pool);
    const c2_status_t r = real(id, d, pool);
    if (r == C2_OK && pool && *pool &&
        (*pool)->getAllocatorId() == C2PlatformAllocatorStore::BUFFERQUEUE)
        d->setPool(*pool);
    return r;
}
}  // namespace android

std::shared_ptr<C2ComponentStore> wrapWithVpp(std::shared_ptr<C2ComponentStore> store) {
    return std::make_shared<Store>(std::move(store));
}
