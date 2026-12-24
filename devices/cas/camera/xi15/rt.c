// Thay cho hệ điều hành của DSP: bộ nhớ, luồng, VTCM. Gọi bằng hx_invoke như FastRPC.
#include "hx.h"
#include "chung.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <pthread.h>
#ifndef NT
#define NT 4
#endif
u8 *M; static u32 heap0 = 0x100000, top; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
void f_59e70(C *);
#define R(i) c->r[i]
#define SK(i) LD(u32, R(29) + 4 * (i))
#define X(n) void ext_##n(C *c)
// cấp phát: khối trước con trỏ ghi cỡ; mọi thứ được giải phóng khi lời gọi kết thúc
static u32 cap(u32 n, u32 al) { if (al < 128) al = 128; pthread_mutex_lock(&mu); u32 a = (top + 128 + al - 1) & ~(al - 1); top = a + ((n + 255) & ~127u); pthread_mutex_unlock(&mu); if (top > 0xf0000000u || top < a) return 0; return a; }
X(__wrap_malloc) { R(0) = cap(R(0), 128); } X(__wrap_memalign) { R(0) = cap(R(1), R(0)); } X(__wrap_free) {}
X(CdspAllocInternal) { if (SK(3)) { R(0) = 0; return; } R(0) = cap(R(0), SK(5) ? SK(5) : 128); } X(CdspDeallocInternal) {}
X(MialgoInitCdspMat) { u32 m = R(0), t = R(1), d = R(2), p = R(3), w = SK(0), h = SK(1), k = SK(2); float st = F(SK(3)); if (!m || !p) { R(0) = 0x8000040eu; return; }
    u32 b = w * (t < 10 ? c_el[t] : 0); s32 s; ST(u32, m, k); ST(u32, m + 4, h); ST(u32, m + 8, w); ST(u32, m + 24, t); ST(u32, m + 28, d);
    if (d != 1) b *= k; s = d2w(fmaxf(st, (float)(s32)b)); ST(u32, m + 12, s); ST(u64, m + 16, d == 1 ? (u64)(s64)(s32)(h * s) : 0); ST(u32, m + 36, d == 1 ? h * s * k : h * s); ST(u32, m + 32, p); R(0) = 0; }
X(MialgoDspCVHvxPrepareMtJob) { u32 a = R(0); ST(u32, a, NT); ST(u32, a + 4, 0); ST(u8, a + 8, 2); ST(u32, a + 12, 128); ST(u32, a + 16, NT); }
X(MialgoDspCVHvxCleanupMtJob) {} X(MialgoDspCVHvxLock) { R(0) = 128; } X(MialgoDspCVHvxUnlock) { R(0) = 0; }
// việc song song: dựng luồng khi chờ
static __thread struct { u32 f, a; } hang[64]; static __thread int nh;
X(MialgoDspCVWorkerPoolSubmit) { if (nh < 64) { hang[nh].f = R(0); hang[nh++].a = R(1); R(0) = 0; } else R(0) = 1; }
X(MialgoDspCVWorkerPoolSynctokenInit) {} X(MialgoDspCVWorkerPoolSynctokenJobdone) {}
struct Lv { u32 f, a, sp; };
static void *chay(void *v) { struct Lv *l = v; C *c = 0; if (posix_memalign((void **)&c, 128, sizeof(C))) return 0; memset(c, 0, sizeof *c); c->r[29] = l->sp; c->r[0] = l->a; hx_call(c, l->f); free(c); return 0; }
X(MialgoDspCVWorkerPoolSynctokenWait) { int n = nh; struct Lv l[64]; pthread_t t[64]; char ok[64]; nh = 0;
    for (int i = 0; i < n; i++) l[i] = (struct Lv){hang[i].f, hang[i].a, cap(65536, 128) + 65536 - 256};
    for (int i = 1; i < n; i++) ok[i] = !pthread_create(&t[i], 0, chay, &l[i]);
    if (n) chay(&l[0]); for (int i = 1; i < n; i++) if (ok[i]) pthread_join(t[i], 0); else chay(&l[i]); R(0) = 0; }
X(compute_resource_attr_init) { memset(M + R(0), 0, 16); R(0) = 0; } X(compute_resource_attr_set_serialize) { R(0) = 0; }
X(compute_resource_attr_set_vtcm_param) { ST(u32, R(0), R(1)); R(0) = 0; } X(compute_resource_acquire) { ST(u32, R(0) + 4, cap(LD(u32, R(0)), 65536)); R(0) = 1; }
X(compute_resource_attr_get_vtcm_ptr) { R(0) = LD(u32, R(0) + 4); } X(compute_resource_release) { R(0) = 0; }
X(__hexagon_divsi3) { s32 b = R(1); R(0) = b ? (u32)((s64)(s32)R(0) / b) : 0; } X(__hexagon_udivsi3) { R(0) = R(1) ? R(0) / R(1) : 0; }
#define DD(i) ((u64)R(i + 1) << 32 | R(i))
#define SD(v) do { u64 _v = v; R(0) = (u32)_v; R(1) = _v >> 32; } while (0)
X(__hexagon_udivdi3) { u64 b = DD(2); SD(b ? DD(0) / b : 0); } X(__hexagon_divsf3) { R(0) = UF(F(R(0)) / F(R(1))); } X(__hexagon_divdf3) { SD(UD(D(DD(0)) / D(DD(2)))); }
X(exp) { SD(UD(c_exp(D(DD(0))))); } X(modf) { double i, f = c_modf(D(DD(0)), &i); ST(u64, R(2), UD(i)); SD(UD(f)); }
X(memcpy) { memcpy(M + R(0), M + R(1), R(2)); } X(memset) { memset(M + R(0), R(1), R(2)); } X(strcmp) { R(0) = strcmp((char *)M + R(0), (char *)M + R(1)); }
X(printf) { R(0) = 0; } X(vsnprintf) { if (R(1)) M[R(0)] = 0; R(0) = 0; }
X(HAP_debug) {} X(HAP_debug_v2) {} X(__cxa_finalize) {} X(__register_frame_info_bases) {}
extern const unsigned char hx_anh[], hx_anh_het[];
static pthread_mutex_t khoa = PTHREAD_MUTEX_INITIALIZER;
typedef struct { void *p; size_t n; } Arg;
// Gọi vào chỗ không có mã: báo lỗi cho cả lời gọi, app không sập.
static int hong;
void lac(u32 a) { (void)a; __atomic_store_n(&hong, 1, __ATOMIC_RELAXED); }
int hx_invoke(u32 sc, Arg *a) {
    pthread_mutex_lock(&khoa); int n = (sc >> 16 & 255) + (sc >> 8 & 255), in = sc >> 16 & 255, r = -1;
    if (!M) { u8 *m = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); if (m == MAP_FAILED) goto ra; M = m; }
    memcpy(M + 0x10000, hx_anh, hx_anh_het - hx_anh); top = heap0;
    u32 pra = cap(8 * n, 128), ad[256]; if (n > 255) goto ra;
    for (int i = 0; i < n; i++) { ad[i] = cap(a[i].n, 128); if (!ad[i]) goto ra; if (i < in) memcpy(M + ad[i], a[i].p, a[i].n); ST(u32, pra + 8 * i, ad[i]); ST(u32, pra + 8 * i + 4, a[i].n); }
    C *c; if (posix_memalign((void **)&c, 128, sizeof(C))) goto ra; memset(c, 0, sizeof *c);
    R(29) = cap(262144, 128) + 262144 - 256; R(2) = sc; R(3) = pra; nh = 0; hong = 0; f_59e70(c); r = hong ? -1 : (int)R(0); free(c);
    for (int i = 0; i < n; i++) if (i >= in || a[i].n >= 1024) memcpy(a[i].p, M + ad[i], a[i].n);
    madvise(M + heap0, (size_t)top - heap0, MADV_DONTNEED);
ra: pthread_mutex_unlock(&khoa); return r;
}
