// Đứng thay libmace_wrapper.so trong plugin tách nền của HyperOS 4.
//
// Mô hình gốc chạy bằng OpenCL. Thư viện này chạy đúng mạng đó, đã lượng tử hoá 8 bit
// (make_model.py), trên Hexagon V66 của SM8250 qua NNAPI "qti-dsp". Mọi lời gọi khác chuyển
// nguyên cho thư viện gốc, đổi tên thành libmace_gpu.so. NPU không có, chạy lỗi, quá
// giờ hoặc cho kết quả sai với ảnh mẫu thì dùng lại đường GPU như bình thường.
#include <android/NeuralNetworks.h>
#include <android/log.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "SegmentNPU", __VA_ARGS__)
#define EXPORT __attribute__((visibility("default")))
#ifndef DEVICE
#define DEVICE "qti-dsp"
#endif
#ifndef REAL_DEVICE
#define REAL_DEVICE(d) (d)   // trình giả lập không có OpenCL thì đổi thành 0 (CPU)
#endif
#ifndef TIME_SCALE
#define TIME_SCALE 1
#endif
enum { SIDE = 512, HALF = 256, PIXELS = SIDE * SIDE, CELLS = HALF * HALF };

__asm__(".section .rodata\n.balign 16\n.global seg_model\n.hidden seg_model\nseg_model:\n"
        ".ascii \"MV66SLOT\"\n.long 3264004\n.zero 3264004-12\n.balign 16\n"   // make_model.py điền mô hình
        ".global seg_golden\n.hidden seg_golden\nseg_golden:\n.incbin \"golden.bin\"\n.previous\n");
extern const uint8_t seg_model[], seg_golden[];

typedef struct { char magic[4]; uint32_t version, tensors, ops, input, output; } Header;
typedef struct {
    uint32_t type, rank, dims[4];
    float scale;
    int32_t zero, offset;
    uint32_t size;
    int32_t scales_at;
    uint32_t scales;
} Tensor;
typedef struct { uint32_t code, count, out, in[8]; int32_t p[5]; } Op;
_Static_assert(sizeof(Tensor) == 48 && sizeof(Op) == 64, "bố cục mô hình");

#define NN(X) \
    X(getDeviceCount, ANeuralNetworks_) X(getDevice, ANeuralNetworks_) \
    X(getName, ANeuralNetworksDevice_) X(create, ANeuralNetworksModel_) \
    X(addOperand, ANeuralNetworksModel_) X(setOperandValue, ANeuralNetworksModel_) \
    X(setOperandSymmPerChannelQuantParams, ANeuralNetworksModel_) \
    X(addOperation, ANeuralNetworksModel_) X(identifyInputsAndOutputs, ANeuralNetworksModel_) \
    X(finish, ANeuralNetworksModel_) X(getSupportedOperationsForDevices, ANeuralNetworksModel_) \
    X(createForDevices, ANeuralNetworksCompilation_) X(setPreference, ANeuralNetworksCompilation_)
static struct {
#define X(n, p) __typeof__(p##n) *n;
    NN(X)
#undef X
    __typeof__(ANeuralNetworksCompilation_finish) *compile;
    __typeof__(ANeuralNetworksExecution_create) *execution;
    __typeof__(ANeuralNetworksExecution_setInput) *set_input;
    __typeof__(ANeuralNetworksExecution_setOutput) *set_output;
    __typeof__(ANeuralNetworksExecution_compute) *compute;
    __typeof__(ANeuralNetworksExecution_free) *free_execution;
} nn;

static ANeuralNetworksCompilation *compiled;
static float out_scale;
static int32_t out_zero;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static int load_api(void) {
    void *h = dlopen("libneuralnetworks.so", RTLD_NOW);
    if (!h) {
        LOG("không mở được NNAPI: %s", dlerror());
        return 0;
    }
#define GET(field, name) \
    if (!(nn.field = (__typeof__(nn.field))dlsym(h, name))) { LOG("NNAPI thiếu %s", name); return 0; }
#define X(n, p) GET(n, #p #n)
    NN(X)
#undef X
    GET(compile, "ANeuralNetworksCompilation_finish")
    GET(execution, "ANeuralNetworksExecution_create")
    GET(set_input, "ANeuralNetworksExecution_setInput")
    GET(set_output, "ANeuralNetworksExecution_setOutput")
    GET(compute, "ANeuralNetworksExecution_compute")
    GET(free_execution, "ANeuralNetworksExecution_free")
    return 1;
}

static uint32_t next_operand;

static uint32_t scalar(ANeuralNetworksModel *m, int32_t type, int32_t value) {
    ANeuralNetworksOperandType t = {.type = type};
    uint8_t flag = value != 0;
    nn.addOperand(m, &t);
    if (type == ANEURALNETWORKS_BOOL)
        nn.setOperandValue(m, next_operand, &flag, 1);
    else
        nn.setOperandValue(m, next_operand, &value, 4);
    return next_operand++;
}

static int build(void) {
    const Header *h = (const Header *)seg_model;
    const Tensor *t = (const Tensor *)(h + 1);
    const Op *op = (const Op *)(t + h->tensors);
    const uint8_t *data = seg_model + (((const uint8_t *)(op + h->ops) - seg_model + 15) & ~15);
    ANeuralNetworksDevice *dev = NULL;
    uint32_t count = 0;
    int rc;

    if (memcmp(h->magic, "MV66", 4) || h->version != 1 || !load_api())   // chưa điền thì version sai
        return 0;
    nn.getDeviceCount(&count);
    for (uint32_t i = 0; i < count; i++) {
        ANeuralNetworksDevice *d;
        const char *name = "";
        if (nn.getDevice(i, &d) || nn.getName(d, &name))
            continue;
        LOG("thiết bị NNAPI: %s", name);
        if (!strcmp(name, DEVICE))
            dev = d;
    }
    if (!dev) {
        LOG("không có thiết bị " DEVICE);
        return 0;
    }

    ANeuralNetworksModel *m;
    if (nn.create(&m))
        return 0;
    for (uint32_t i = 0; i < h->tensors; i++, t++) {
        ANeuralNetworksOperandType o = {
            .type = t->type == 0 ? ANEURALNETWORKS_TENSOR_QUANT8_ASYMM
                  : t->type == 1 ? ANEURALNETWORKS_TENSOR_QUANT8_SYMM_PER_CHANNEL
                                 : ANEURALNETWORKS_TENSOR_INT32,
            .dimensionCount = t->rank, .dimensions = t->dims,
            .scale = t->type ? 0 : t->scale, .zeroPoint = t->type ? 0 : t->zero};
        if ((rc = nn.addOperand(m, &o)))
            goto bad;
        if (t->type == 1) {
            ANeuralNetworksSymmPerChannelQuantParams q = {
                .channelDim = 0, .scaleCount = t->scales,
                .scales = t->scales_at < 0 ? &t->scale : (const float *)(data + t->scales_at)};
            if ((rc = nn.setOperandSymmPerChannelQuantParams(m, i, &q)))
                goto bad;
        }
        if (t->type && (rc = nn.setOperandValue(m, i, data + t->offset, t->size)))
            goto bad;
    }
    next_operand = h->tensors;
    for (uint32_t i = 0; i < h->ops; i++, op++) {
        uint32_t in[16], n = op->count;
        memcpy(in, op->in, sizeof(op->in));
#define INT(v) in[n++] = scalar(m, ANEURALNETWORKS_INT32, v)
#define BOOL(v) in[n++] = scalar(m, ANEURALNETWORKS_BOOL, v)
        switch (op->code) {
        case ANEURALNETWORKS_CONV_2D:   // p: đệm 1 mỗi phía, SAME, bước, giãn, hàm kích hoạt
            if (op->p[0])
                for (int k = 0; k < 4; k++) INT(1);
            else
                INT(ANEURALNETWORKS_PADDING_SAME);
            INT(op->p[2]); INT(op->p[2]); INT(op->p[4]);
            BOOL(0);
            INT(op->p[3]); INT(op->p[3]);
            break;
        case ANEURALNETWORKS_MAX_POOL_2D:
            INT(ANEURALNETWORKS_PADDING_VALID);
            INT(2); INT(2); INT(2); INT(2); INT(0);
            break;
        case ANEURALNETWORKS_CONCATENATION: INT(3); break;
        case ANEURALNETWORKS_RESIZE_BILINEAR:
            INT(op->p[1]); INT(op->p[0]);
            BOOL(0); BOOL(0); BOOL(1);   // NHWC, không align corners, tâm nửa điểm ảnh
            break;
        case ANEURALNETWORKS_ADD:
        case ANEURALNETWORKS_MUL: INT(op->p[0]); break;
        case ANEURALNETWORKS_LOGISTIC: break;
        default: rc = -1; goto bad;
        }
        if ((rc = nn.addOperation(m, op->code, n, in, 1, &op->out))) {
            LOG("phép %u loại %u bị từ chối", i, op->code);
            goto bad;
        }
    }
    if ((rc = nn.identifyInputsAndOutputs(m, 1, &h->input, 1, &h->output)) || (rc = nn.finish(m)))
        goto bad;

    bool *ok = calloc(h->ops, sizeof(bool));
    const ANeuralNetworksDevice *devs[] = {dev};
    uint32_t missing = 0;
    rc = nn.getSupportedOperationsForDevices(m, devs, 1, ok);
    op -= h->ops;
    for (uint32_t i = 0; i < h->ops; i++)
        if (!ok[i] && missing++ < 8)
            LOG("NPU không nhận phép %u loại %u", i, op[i].code);
    free(ok);
    if (rc || missing) {
        LOG("NPU nhận %u/%u phép, mã %d", h->ops - missing, h->ops, rc);
        return 0;
    }
    ANeuralNetworksCompilation *c;
    if ((rc = nn.createForDevices(m, devs, 1, &c)) ||
        (rc = nn.setPreference(c, ANEURALNETWORKS_PREFER_FAST_SINGLE_ANSWER)) ||
        (rc = nn.compile(c)))
        goto bad;
    t -= h->tensors;
    out_scale = t[h->output].scale;
    out_zero = t[h->output].zero;
    compiled = c;   // mô hình và bản biên dịch sống cùng tiến trình
    return 1;
bad:
    LOG("dựng mô hình lỗi %d", rc);
    return 0;
}

static int infer(const uint8_t *rgb, uint8_t *logits) {
    ANeuralNetworksExecution *e;
    int rc = nn.execution(compiled, &e);
    if (rc)
        return 0;
    if (!(rc = nn.set_input(e, 0, NULL, rgb, PIXELS * 3)) &&
        !(rc = nn.set_output(e, 0, NULL, logits, CELLS)))
        rc = nn.compute(e);
    nn.free_execution(e);
    if (rc)
        LOG("chạy lỗi %d", rc);
    return !rc;
}

// Ảnh mẫu: quả cầu cam trên nền xanh chuyển màu, chỉ dùng số nguyên. Phải khớp make_model.py.
static void sample(uint8_t *p) {
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++, p += 3) {
            int dx = x - 256, dy = y - 290, r = dx * dx + dy * dy;
            int in = r < 130 * 130, s = r / 170;
            p[0] = in ? 250 - s : 30 + y / 16;
            p[1] = in ? 150 - s : 70 + x / 16;
            p[2] = in ? 40 : 110 + y / 8;
        }
}

typedef struct {
    int (*fn)(void *);
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int done, result, orphan;
    uint8_t rgb[PIXELS * 3], logits[CELLS];
} Job;

static void job_free(Job *j) {
    pthread_mutex_destroy(&j->lock);
    pthread_cond_destroy(&j->cond);
    free(j);
}

static void *worker(void *arg) {
    Job *j = arg;
    int r = j->fn(j);
    pthread_mutex_lock(&j->lock);
    j->result = r;
    j->done = 1;
    int orphan = j->orphan;
    pthread_cond_signal(&j->cond);
    pthread_mutex_unlock(&j->lock);
    if (orphan)
        job_free(j);
    return NULL;
}

// Chạy trong luồng riêng: driver NPU treo thì bỏ luồng đó, không treo theo.
static int guarded(Job *j, int (*fn)(void *), int seconds) {
    pthread_t t;
    struct timespec end;
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_mutex_init(&j->lock, NULL);
    pthread_cond_init(&j->cond, &a);
    pthread_condattr_destroy(&a);
    j->fn = fn;
    if (pthread_create(&t, NULL, worker, j)) {
        job_free(j);
        return 0;
    }
    pthread_detach(t);
    clock_gettime(CLOCK_MONOTONIC, &end);
    end.tv_sec += seconds * TIME_SCALE;
    pthread_mutex_lock(&j->lock);
    while (!j->done && !pthread_cond_timedwait(&j->cond, &j->lock, &end))
        ;
    int done = j->done, r = j->result;
    j->orphan = !done;
    pthread_mutex_unlock(&j->lock);
    if (!done)
        LOG("NPU quá %d giây, bỏ", seconds);
    else if (!r)
        job_free(j);
    return done && r;   // thành công thì người gọi giải phóng
}

static int job_run(void *arg) {
    Job *j = arg;
    return infer(j->rgb, j->logits);
}

static int job_prepare(void *arg) {
    Job *j = arg;
    double t0 = now();
    if (!build())
        return 0;
    double t1 = now();
    sample(j->rgb);
    if (!infer(j->rgb, j->logits))
        return 0;
    double t2 = now();
    int same = 0;
    for (int i = 0; i < CELLS; i++)
        same += (j->logits[i] > out_zero) == (seg_golden[i / 8] >> (i % 8) & 1);
    LOG("nạp %.0f ms, chạy thử %.0f ms, khớp ảnh mẫu %.2f%%", t1 - t0, t2 - t1,
        same * 100.0 / CELLS);
    return same >= CELLS / 100 * 98;
}

enum { UNKNOWN, READY, BROKEN };
static atomic_int state;
static pthread_mutex_t prepare_lock = PTHREAD_MUTEX_INITIALIZER;

static int npu(void) {
    if (state == UNKNOWN) {
        pthread_mutex_lock(&prepare_lock);
        if (state == UNKNOWN) {
            Job *j = calloc(1, sizeof(Job));
            int ok = j && guarded(j, job_prepare, 20);
            if (ok)
                job_free(j);
            state = ok ? READY : BROKEN;
            LOG(ok ? "dùng NPU Hexagon" : "dùng GPU");
        }
        pthread_mutex_unlock(&prepare_lock);
    }
    return state == READY;
}

// ---------------------------------------------------------------- giao diện của thư viện gốc
typedef uint64_t U;
typedef U (*Fn)(U, U, U, U, U, U, U, U);
static void *real_lib;
static pthread_once_t real_once = PTHREAD_ONCE_INIT;

static void open_real(void) {
    Dl_info me;
    char path[1024];
    if (!dladdr((void *)open_real, &me) || !strrchr(me.dli_fname, '/'))
        return;
    snprintf(path, sizeof(path), "%.*s/libmace_gpu.so",
             (int)(strrchr(me.dli_fname, '/') - me.dli_fname), me.dli_fname);
    if (!(real_lib = dlopen(path, RTLD_NOW)))
        LOG("không mở được thư viện gốc: %s", dlerror());
}

static Fn real(const char *name) {
    pthread_once(&real_once, open_real);
    return real_lib ? (Fn)dlsym(real_lib, name) : NULL;
}

#define FORWARD(name) \
    EXPORT U name(U a, U b, U c, U d, U e, U f, U g, U h) { \
        Fn fn = real(#name); \
        return fn ? fn(a, b, c, d, e, f, g, h) : 0; \
    }
FORWARD(MaceGetVersion)
FORWARD(MaceGetInputs)
FORWARD(MaceGetOutputs)
FORWARD(MaceGetInputSize)
FORWARD(MaceGetOutputSize)
FORWARD(MaceDeleteTensorDesc)

// Plugin chỉ nạp một mô hình và gọi tuần tự; engine thứ hai thì đi thẳng đường gốc.
static pthread_mutex_t io_lock = PTHREAD_MUTEX_INITIALIZER;
static U engine;
static const float *input;
static float *output;

EXPORT U MaceInit(U device, U b, U c, U d, U e, U f, U g, U h) {
    Fn fn = real("MaceInit");
    if (!fn)
        return 0;
    pthread_mutex_lock(&io_lock);
    // Mô hình tách nền vào 512x512x3; kích thước file được kiểm lúc đóng gói plugin.
    int use = (uint32_t)device == 1 && !engine && npu();
    // Engine GPU luôn khởi tạo như bản gốc: nó mô tả vào/ra và làm dự phòng. Không dùng
    // đường CPU của thư viện này vì tích chập NEON của nó đọc lố cuối vùng đệm rồi sập.
    U r = fn(REAL_DEVICE(device), b, c, d, e, f, g, h);
    if (use && r) {
        engine = r;
        input = NULL;
        output = NULL;
    }
    pthread_mutex_unlock(&io_lock);
    return r;
}

EXPORT U MaceCopyInput(U h, U name, U data, U d, U e, U f, U g, U i) {
    if (h && h == engine)
        input = (const float *)data;
    Fn fn = real("MaceCopyInput");
    return fn ? fn(h, name, data, d, e, f, g, i) : (U)-1;
}

EXPORT U MaceCopyOutput(U h, U name, U data, U d, U e, U f, U g, U i) {
    if (h && h == engine)
        output = (float *)data;
    Fn fn = real("MaceCopyOutput");
    return fn ? fn(h, name, data, d, e, f, g, i) : (U)-1;
}

EXPORT U MaceUnit(U h, U b, U c, U d, U e, U f, U g, U i) {
    if (h && h == engine) {
        engine = 0;
        input = NULL;
        output = NULL;
    }
    Fn fn = real("MaceUnit");
    return fn ? fn(h, b, c, d, e, f, g, i) : 0;
}

// Phóng logit 256x256 lên 512x512 (song tuyến, tâm nửa điểm ảnh) rồi sigmoid, bằng số thực.
static void finish(const uint8_t *q, float *out) {
    float row[HALF];
    for (int y = 0; y < SIDE; y++) {
        int y0 = (y - 1) >> 1, y1 = y0 + 1;
        float fy = y & 1 ? 0.25f : 0.75f;
        if (y0 < 0) y0 = 0;
        if (y1 > HALF - 1) y1 = HALF - 1;
        for (int x = 0; x < HALF; x++)
            row[x] = ((q[y0 * HALF + x] - out_zero) * (1 - fy) +
                         (q[y1 * HALF + x] - out_zero) * fy) * out_scale;
        for (int x = 0; x < SIDE; x++) {
            int x0 = (x - 1) >> 1, x1 = x0 + 1;
            float fx = x & 1 ? 0.25f : 0.75f;
            if (x0 < 0) x0 = 0;
            if (x1 > HALF - 1) x1 = HALF - 1;
            *out++ = 1 / (1 + expf(-(row[x0] * (1 - fx) + row[x1] * fx)));
        }
    }
}

EXPORT U MaceRun(U h, U b, U c, U d, U e, U f, U g, U i) {
    if (h && h == engine && state == READY && input && output) {
        double t0 = now();
        Job *j = calloc(1, sizeof(Job));
        if (j) {
            for (int k = 0; k < PIXELS * 3; k++) {
                float v = input[k] + 0.5f;
                j->rgb[k] = v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
            }
            if (guarded(j, job_run, 5)) {
                finish(j->logits, output);
                job_free(j);
                LOG("tách nền bằng NPU: %.0f ms", now() - t0);
                return 0;
            }
        }
        state = BROKEN;
        LOG("NPU lỗi, chạy lại bằng GPU");
    }
    Fn fn = real("MaceRun");
    return fn ? fn(h, b, c, d, e, f, g, i) : (U)-1;
}

// ---------------------------------------------------------------- cho lõi video (seg_video.cpp)
// Vào: RGB 512x512. Ra: xác suất chủ thể 256x256, 0..255. Trả 0 nếu NPU không dùng được.
// Gọi với NULL để chỉ chuẩn bị NPU.
EXPORT int SegmentNpu(const uint8_t *rgb, uint8_t *prob) {
    if (!npu())
        return 0;
    if (!rgb)
        return 1;
    Job *j = calloc(1, sizeof(Job));
    if (j) {
        memcpy(j->rgb, rgb, sizeof(j->rgb));
        if (guarded(j, job_run, 5)) {
            uint8_t table[256];
            for (int q = 0; q < 256; q++)
                table[q] = (uint8_t)(255 / (1 + expf(-(q - out_zero) * out_scale)) + 0.5f);
            for (int k = 0; k < CELLS; k++)
                prob[k] = table[j->logits[k]];
            job_free(j);
            return 1;
        }
    }
    state = BROKEN;
    LOG("NPU lỗi giữa video, chuyển sang GPU");
    return 0;
}
