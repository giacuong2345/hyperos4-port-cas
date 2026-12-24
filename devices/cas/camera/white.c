/* Ống 2x và 5x nhớ màu trắng của ống trước đó.
 *
 * Khung hình hẹp gặp cảnh toàn một màu thì cân bằng trắng tự đoán sai. Lúc chuyển ống, ống mới có vài
 * khung đi theo ống đang dùng và nhận màu trắng đã quy đổi sang cảm biến của nó; đoạn này giữ lại giá
 * trị đó. Khi màu tự đo đổi rõ (lia sang cảnh khác, đổi đèn) thì trả dần về giá trị tự đo.
 *
 * Mã rời, đặt vào chỗ trống cuối .text của com.qti.stats.awb.so (patch_white.py), chạy thay hàm
 * GetDualcamOutput. Không gọi thư viện ngoài, không có dữ liệu riêng ngoài vùng trống của .bss. */
typedef unsigned long u64;
typedef unsigned char u8;

struct lens {
    const void *owner;
    u64 last, since;
    int phase;                  /* 0 chưa có gì để nhớ, 1 đang đi theo, 2 đang giữ */
    float held[3], start[3], now[3];
};

#pragma GCC visibility push(hidden)
extern int original(u8 *self, float *out) __asm__("original");
extern struct lens memory[4] __asm__("memory");
#pragma GCC visibility pop

#define INT(p, o) (*(const int *)((p) + (o)))
#define FLOAT(p, o) (*(const float *)((p) + (o)))

static inline u64 ticks(void) { u64 v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v; }
static inline u64 rate(void) { u64 v; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v)); return v; }
/* hằng số thực đi qua thanh ghi: phân đoạn mã chỉ chạy được, không đọc được */
static inline float num(float v) { union { float f; int i; } u = {v}; int i = u.i; __asm__("" : "+r"(i)); u.i = i; return u.f; }
static inline float size(float v) { return __builtin_fabsf(v); }

static inline int sane(const float *v) {
    return v[0] > num(.02f) && v[0] < num(50) && v[1] > num(.02f) && v[1] < num(50) &&
           v[2] > num(1000) && v[2] < num(20000);
}

__attribute__((section(".text.hook"))) int hook(u8 *self, float *out) {
    int result = original(self, out);
    const u8 *tuning = *(const u8 *const *)(self + 0x100);
    /* tune_video.py đánh dấu ống 2x và 5x ở ô chỉ dùng khi bật kiểu trộn cho ống phụ (đang tắt) */
    if (result || !tuning || INT(tuning, 0x98) || INT(tuning, 0x9c) != 5 || !sane(out)) return result;

    u64 t = ticks(), hz = rate();
    struct lens *m = 0;
    for (int i = 0; i < 4; i++) if (memory[i].owner == self) m = memory + i;
    if (!m) {                   /* lấy ô lâu không dùng nhất */
        m = memory;
        for (int i = 1; i < 4; i++) if (memory[i].last < m->last) m = memory + i;
        m->owner = self;
        m->phase = 0;
        m->last = t;
    }
    u64 gap = t - m->last;
    m->last = t;
    if (gap > 3 * hz) m->phase = 0;

    if (!INT(self, 0x320)) {    /* đang đi theo ống khác */
        if (INT(self, 0x324) && INT(self, 0x31c) && FLOAT(self, 0xdc) > 0 && out[0] == FLOAT(self, 0xdc)) {
            for (int i = 0; i < 3; i++) m->held[i] = out[i];
            m->phase = 1;
        } else {
            m->phase = 0;
        }
        return result;
    }
    if (!m->phase) return result;
    if (m->phase == 1) {
        m->phase = 2;
        m->since = t;
        for (int i = 0; i < 3; i++) m->now[i] = m->held[i];
    }
    float age = (float)(t - m->since) / (float)hz, step = (float)gap / (float)hz * 3, away = 0;
    if (step > 1) step = 1;
    for (int i = 0; i < 2; i++) {
        /* 3 giây đầu giá trị tự đo còn đang trôi từ màu cũ sang màu của nó, chưa coi là đổi cảnh */
        if (age < 3) m->start[i] = out[i];
        float d = size(out[i] / m->start[i] - 1);
        if (d > away) away = d;
    }
    float keep = (num(.16f) - away) * num(10);      /* đổi dưới 6% giữ hẳn, trên 16% trả hẳn */
    if (age > num(180)) keep -= (age - num(180)) * num(.05f);
    if (keep > 1) keep = 1;
    if (keep < 0) keep = 0;
    for (int i = 0; i < 3; i++) {
        float want = out[i] + keep * (m->held[i] - out[i]);
        m->now[i] += step * (want - m->now[i]);
        out[i] = m->now[i];
    }
    return result;
}
