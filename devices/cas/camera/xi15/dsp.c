// Thay cho libcdsprpc.so và libmiaio_head_seg.so khi nạp bộ xoá phông của Xiaomi 15 (tên mới: libcas_dsp.so).
//
// - Lời gọi sang DSP đi vào mã đã dịch (rt.c), chạy trên CPU ngay trong tiến trình.
// - Mạng tách tóc của Xiaomi 15 không có ở đây: báo lỗi để thư viện đi đường dùng mặt nạ đưa vào.
// - Thư viện lưu chương trình GPU đã dịch vào /data/vendor/camera, nơi app không ghi được: đổi sang bộ đệm của app.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <android/log.h>
#ifndef STATE_DIR
#define STATE_DIR "/data/data/com.android.camera/cache"
#endif
#define EXPORT __attribute__((visibility("default")))
int hx_invoke(unsigned, void *);

EXPORT int remote_handle_control(unsigned a, void *b, unsigned c) { (void)a, (void)b, (void)c; return 0; }
EXPORT int remote_session_control(unsigned a, void *b, unsigned c) { (void)a, (void)b, (void)c; return 0; }
EXPORT void remote_register_buf_attr(void *a, int b, int c, int d) { (void)a, (void)b, (void)c, (void)d; }
EXPORT int HAP_debug_runtime(int a, const char *b, int c, const char *d, ...) { (void)a, (void)b, (void)c, (void)d; return 0; }
EXPORT int HAP_debug_v2(int a, const char *b, int c, const char *d, ...) { (void)a, (void)b, (void)c, (void)d; return 0; }
enum { EFFECT = 0x1001, BASIC };   // BASIC chỉ xin mức xung cho DSP
EXPORT int remote_handle64_open(const char *name, uint64_t *h) { *h = strstr(name, "bokeh_effect") ? EFFECT : BASIC; return 0; }
EXPORT int remote_handle64_close(uint64_t h) { (void)h; return 0; }
EXPORT int remote_handle64_invoke(uint64_t h, unsigned sc, void *args) {
    if (h != EFFECT) return 0;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    const int rc = hx_invoke(sc, args);
    clock_gettime(CLOCK_MONOTONIC, &b);
    __android_log_print(ANDROID_LOG_DEBUG, "CasBokeh", "phần DSP: %d, %.0f ms", rc, (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6);
    return rc;
}

EXPORT int _Z15HeadSegModelRunPPvP22HeadSegModelProcParams(void **h, void *p) { (void)h, (void)p; return -1; }
EXPORT int _Z21HeadSegPreModelLaunchPPvP22HeadSegModelInitParams(void **h, void *p) { (void)h, (void)p; return -1; }
EXPORT int _Z22HeadSegPreBufferLaunchPPvP22HeadSegModelInitParams(void **h, void *p) { (void)h, (void)p; return -1; }
EXPORT int _Z22HeadSegPreModelReleasePPv(void **h) { (void)h; return 0; }
EXPORT int _Z23HeadSegPreBufferReleasePPv(void **h) { (void)h; return 0; }

EXPORT FILE *fopen(const char *path, const char *mode) {
    static FILE *(*real)(const char *, const char *);
    if (!real) real = (FILE * (*)(const char *, const char *))dlsym(dlopen("libc.so", RTLD_NOW), "fopen");
    static const char from[] = "/data/vendor/camera/";
    char to[256];
    if (path && !strncmp(path, from, sizeof from - 1) && snprintf(to, sizeof to, STATE_DIR "/%s", path + sizeof from - 1) < (int)sizeof to) path = to;
    return real ? real(path, mode) : NULL;
}
