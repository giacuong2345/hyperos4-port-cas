// Lõi chạy mã đã dịch từ Hexagon (HVX 128 byte) sang C. Mọi địa chỉ là số 32 bit tính từ M.
#pragma once
#include <stdint.h>
#ifdef TU_DO   // dịch mà không cần NDK
#include <stddef.h>
#define memcpy __builtin_memcpy
#define memset __builtin_memset
#define sqrtf __builtin_sqrtf
#define fabsf __builtin_fabsf
#define fmaf __builtin_fmaf
#define fma __builtin_fma
#define fmaxf __builtin_fmaxf
#define fminf __builtin_fminf
#define rintf __builtin_rintf
#define rint __builtin_rint
#define nearbyintf __builtin_nearbyintf
#define floorf __builtin_floorf
#define ceilf __builtin_ceilf
#define truncf __builtin_truncf
#define fmax __builtin_fmax
#define fmin __builtin_fmin
#define fabs __builtin_fabs
#else
#include <string.h>
#include <math.h>
#endif
typedef uint8_t u8; typedef int8_t s8; typedef uint16_t u16; typedef int16_t s16; typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64; typedef int64_t s64;
#define VS(n) __attribute__((vector_size(n)))
typedef u8 V VS(128); typedef s8 Vb VS(128); typedef u16 Vuh VS(128); typedef s16 Vh VS(128); typedef u32 Vuw VS(128); typedef s32 Vw VS(128); typedef u64 Vud VS(128); typedef s64 Vd VS(128);
typedef u16 Wuh VS(256); typedef s16 Wh VS(256); typedef u32 Wuw VS(256); typedef s32 Ww VS(256); typedef u64 Wud VS(256); typedef s64 Wd VS(256); typedef u8 Hb VS(64); typedef s8 Hsb VS(64); typedef u16 Hh VS(64); typedef s16 Hsh VS(64);
typedef struct { V a, b; } P;                       // a = thanh ghi chẵn (thấp), b = lẻ (cao)
typedef struct { u32 r[32]; u32 m[2]; u8 p[4]; V v[32]; V q[4]; } C;
extern u8 *M;
#define I static inline __attribute__((always_inline))
#define LD(t, a) ({ t _x; memcpy(&_x, M + (u32)(a), sizeof(t)); _x; })
#define ST(t, a, v) do { t _x = (t)(v); memcpy(M + (u32)(a), &_x, sizeof(t)); } while (0)
#define VL(a) LD(V, (a) & ~127u)
#define VU(a) LD(V, a)
#define VSA(a, x) ST(V, (a) & ~127u, x)
#define VSU(a, x) ST(V, a, x)
I void VSQ(u32 a, V q, V x) { a &= ~127u; V o = LD(V, a); ST(V, a, (x & q) | (o & ~q)); }
I float F(u32 x) { float f; memcpy(&f, &x, 4); return f; }
I u32 UF(float f) { u32 x; memcpy(&x, &f, 4); return x; }
I double D(u64 x) { double f; memcpy(&f, &x, 8); return f; }
I u64 UD(double f) { u64 x; memcpy(&x, &f, 8); return x; }
I s32 d2w(double d) { return d != d ? -1 : d >= 2147483647. ? 2147483647 : d <= -2147483648. ? (s32)0x80000000 : (s32)d; }
I u32 d2uw(double d) { return d != d ? 0xffffffffu : d >= 4294967295. ? 0xffffffffu : d <= 0 ? 0 : (u32)d; }
I u64 fixm(u64 a, u64 b) { int ea = a >> 52 & 2047, eb = b >> 52 & 2047; int da = !ea && a << 12, db = !eb && b << 12;
    if (da && eb >= 512 && eb < 2047) return UD(D(a) * 0x1p52); if (db && ea >= 512 && ea < 2047) return UD(D(a) * 0x1p-52); return a; }
I u64 mll(u64 a, u64 b) { u64 p = (u64)(u32)a * (u32)b; return ((p >> 32) << 1) | ((u32)p != 0); }
I u32 sxb4(u32 x) { return (x & 255) * 0x01010101u; }
I s32 rb(u32 r, int k) { return (s8)(r >> (k & 3) * 8); }
I u32 rub(u32 r, int k) { return (u8)(r >> (k & 3) * 8); }
#define LP(k) for (int k = 0; k < 128; k++)
#define SEL(c, a, b) (((V)(c) & (V)(a)) | (~(V)(c) & (V)(b)))
I V spw(u32 x) { return (V)(Vuw){} + (V)((Vuw){} + x); }
I V sph(u32 x) { return (V)((Vuh){} + (u16)x); }
I V spb(u32 x) { return (V){} + (u8)x; }
// phần chẵn / lẻ của từng nhóm
#define E8(x) ((Vuh)(x) & (u16)0xff)
#define O8(x) ((Vuh)(x) >> 8)
#define E16(x) ((Vuw)(x) & 0xffffu)
#define O16(x) ((Vuw)(x) >> 16)
#define SE16(x) ((Vw)((Vuw)(x) << 16) >> 16)
#define SO16(x) ((Vw)(x) >> 16)
#define J8(lo, hi) ((V)(((Vuh)(lo) & (u16)0xff) | ((Vuh)(hi) << 8)))
#define J16(lo, hi) ((V)(((Vuw)(lo) & 0xffffu) | ((Vuw)(hi) << 16)))
#define R2(t, a, b) (t)((Vuw){} + ((u32)(u16)(a) | (u32)(b) << 16))      // hai số 16 bit xen kẽ
#define MINV(a, b) ({ __typeof__(a) _a = (a), _b = (b); (__typeof__(a))SEL(_a < _b, _a, _b); })
#define MAXV(a, b) ({ __typeof__(a) _a = (a), _b = (b); (__typeof__(a))SEL(_a > _b, _a, _b); })
#define CL(t, x, l, h) MAXV(MINV((t)(x), (t){} + (h)), (t){} + (l))
I V valign(V u, V v, u32 s) { u8 b[256]; memcpy(b, &v, 128); memcpy(b + 128, &u, 128); V o; memcpy(&o, b + s, 128); return o; }
I V vror(V u, u32 s) { return valign(u, u, s & 127); }
#define SW1(k) { k = o; }
I P vshf(V u, V v, u32 r, int nguoc) {
    P d = {v, u};
    static const u8 mk[7][16] = {{0,255,0,255,0,255,0,255,0,255,0,255,0,255,0,255},{0,0,255,255,0,0,255,255,0,0,255,255,0,0,255,255},{0,0,0,0,255,255,255,255,0,0,0,0,255,255,255,255},{0,0,0,0,0,0,0,0,255,255,255,255,255,255,255,255}};
    for (int s = 0; s < 7; s++) { int i = nguoc ? 6 - s : s, o = 1 << i; if (!(r & o)) continue;
        u8 *x = (u8 *)&d.b, *y = (u8 *)&d.a;                              // đổi x[k] <-> y[k+o] khi !(k&o)
        if (o >= 16) { for (int k = 0; k < 128; k += 2 * o) for (int j = 0; j < o; j += 16) { typedef u8 q VS(16); q t, z; memcpy(&t, x + k + j, 16); memcpy(&z, y + k + o + j, 16); memcpy(x + k + j, &z, 16); memcpy(y + k + o + j, &t, 16); } }
        else for (int k = 0; k < 128; k += 16) { typedef u8 q VS(16); typedef __uint128_t w; q m; w t, z; memcpy(&m, mk[i], 16); memcpy(&t, x + k, 16); memcpy(&z, y + k, 16);
            w tm = (w)m, a = (t & ~tm) << (8 * o), b = (z & tm) >> (8 * o); t = (t & tm) | b; z = (z & ~tm) | a; memcpy(x + k, &t, 16); memcpy(y + k, &z, 16); } }
    return d;
}
I V dl1(V t, V c) { V m = (V)((c & 1) != 0); return SEL(m, __builtin_shufflevector(t, t, 1,0,3,2,5,4,7,6,9,8,11,10,13,12,15,14,17,16,19,18,21,20,23,22,25,24,27,26,29,28,31,30,33,32,35,34,37,36,39,38,41,40,43,42,45,44,47,46,49,48,51,50,53,52,55,54,57,56,59,58,61,60,63,62,65,64,67,66,69,68,71,70,73,72,75,74,77,76,79,78,81,80,83,82,85,84,87,86,89,88,91,90,93,92,95,94,97,96,99,98,101,100,103,102,105,104,107,106,109,108,111,110,113,112,115,114,117,116,119,118,121,120,123,122,125,124,127,126), t); }
I V dl2(V t, V c) { V m = (V)((c & 2) != 0); return SEL(m, __builtin_shufflevector(t, t, 2,3,0,1,6,7,4,5,10,11,8,9,14,15,12,13,18,19,16,17,22,23,20,21,26,27,24,25,30,31,28,29,34,35,32,33,38,39,36,37,42,43,40,41,46,47,44,45,50,51,48,49,54,55,52,53,58,59,56,57,62,63,60,61,66,67,64,65,70,71,68,69,74,75,72,73,78,79,76,77,82,83,80,81,86,87,84,85,90,91,88,89,94,95,92,93,98,99,96,97,102,103,100,101,106,107,104,105,110,111,108,109,114,115,112,113,118,119,116,117,122,123,120,121,126,127,124,125), t); }
I V dl4(V t, V c) { V m = (V)((c & 4) != 0); return SEL(m, __builtin_shufflevector(t, t, 4,5,6,7,0,1,2,3,12,13,14,15,8,9,10,11,20,21,22,23,16,17,18,19,28,29,30,31,24,25,26,27,36,37,38,39,32,33,34,35,44,45,46,47,40,41,42,43,52,53,54,55,48,49,50,51,60,61,62,63,56,57,58,59,68,69,70,71,64,65,66,67,76,77,78,79,72,73,74,75,84,85,86,87,80,81,82,83,92,93,94,95,88,89,90,91,100,101,102,103,96,97,98,99,108,109,110,111,104,105,106,107,116,117,118,119,112,113,114,115,124,125,126,127,120,121,122,123), t); }
I V dl8(V t, V c) { V m = (V)((c & 8) != 0); return SEL(m, __builtin_shufflevector(t, t, 8,9,10,11,12,13,14,15,0,1,2,3,4,5,6,7,24,25,26,27,28,29,30,31,16,17,18,19,20,21,22,23,40,41,42,43,44,45,46,47,32,33,34,35,36,37,38,39,56,57,58,59,60,61,62,63,48,49,50,51,52,53,54,55,72,73,74,75,76,77,78,79,64,65,66,67,68,69,70,71,88,89,90,91,92,93,94,95,80,81,82,83,84,85,86,87,104,105,106,107,108,109,110,111,96,97,98,99,100,101,102,103,120,121,122,123,124,125,126,127,112,113,114,115,116,117,118,119), t); }
I V dl16(V t, V c) { V m = (V)((c & 16) != 0); return SEL(m, __builtin_shufflevector(t, t, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111), t); }
I V dl32(V t, V c) { V m = (V)((c & 32) != 0); return SEL(m, __builtin_shufflevector(t, t, 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95), t); }
I V dl64(V t, V c) { V m = (V)((c & 64) != 0); return SEL(m, __builtin_shufflevector(t, t, 64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63), t); }
I V vdel(V t, V c, int nguoc) { if (nguoc) { t = dl64(t, c); t = dl32(t, c); t = dl16(t, c); t = dl8(t, c); t = dl4(t, c); t = dl2(t, c); return dl1(t, c); }
    t = dl1(t, c); t = dl2(t, c); t = dl4(t, c); t = dl8(t, c); t = dl16(t, c); t = dl32(t, c); return dl64(t, c); }
#ifdef __aarch64__
#include <arm_neon.h>
I V vlut(V u, V v, u32 r) { int m = r & 7; u8 t[128], d[128]; memcpy(t, &v, 128);
    uint8x16x4_t b; for (int i = 0; i < 4; i++) { uint8x16_t x = vld1q_u8(t + i * 32), y = vld1q_u8(t + i * 32 + 16); b.val[i] = r & 2 ? vuzp2q_u8(x, y) : vuzp1q_u8(x, y); }
    V i = (u & 63) | (V)((u >> 5) != (u8)m); u8 k[128]; memcpy(k, &i, 128);           // chỉ số ngoài bảng ra 0
    for (int j = 0; j < 128; j += 16) vst1q_u8(d + j, vqtbl4q_u8(b, vld1q_u8(k + j))); V x; memcpy(&x, d, 128); return x; }
#else
I V vlut(V u, V v, u32 r) { u8 a[128], t[128], d[128]; memcpy(a, &u, 128); memcpy(t, &v, 128); int m = r & 7, o = r >> 1 & 1;
    LP(k) d[k] = a[k] >> 5 == m ? t[(a[k] & 63) * 2 + o] : 0; V x; memcpy(&x, d, 128); return x; }
#endif
I V vunpl(V v, int h) { return __builtin_shufflevector(v, v, 0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13,14,14,15,15,16,16,17,17,18,18,19,19,20,20,21,21,22,22,23,23,24,24,25,25,26,26,27,27,28,28,29,29,30,30,31,31,32,32,33,33,34,34,35,35,36,36,37,37,38,38,39,39,40,40,41,41,42,42,43,43,44,44,45,45,46,46,47,47,48,48,49,49,50,50,51,51,52,52,53,53,54,54,55,55,56,56,57,57,58,58,59,59,60,60,61,61,62,62,63,63); }
#define HALF(t, v, h) ({ t _o; memcpy(&_o, (u8 *)&(v) + (h) * 64, 64); _o; })
I P uub(V v) { V x = v; return (P){(V)__builtin_convertvector(HALF(Hb, x, 0), Vuh), (V)__builtin_convertvector(HALF(Hb, x, 1), Vuh)}; }
I P usb(V v) { V x = v; return (P){(V)__builtin_convertvector(HALF(Hsb, x, 0), Vh), (V)__builtin_convertvector(HALF(Hsb, x, 1), Vh)}; }
I P uuh(V v) { V x = v; return (P){(V)__builtin_convertvector(HALF(Hh, x, 0), Vuw), (V)__builtin_convertvector(HALF(Hh, x, 1), Vuw)}; }
I V pk8(Vuh lo, Vuh hi) { Hb a = __builtin_convertvector(lo, Hb), b = __builtin_convertvector(hi, Hb); V o; memcpy(&o, &a, 64); memcpy((u8 *)&o + 64, &b, 64); return o; }
I V pk16(Vuw lo, Vuw hi) { Hh a = __builtin_convertvector(lo, Hh), b = __builtin_convertvector(hi, Hh); V o; memcpy(&o, &a, 64); memcpy((u8 *)&o + 64, &b, 64); return o; }
I V shb(V v) { Hb a = HALF(Hb, v, 0), b = HALF(Hb, v, 1); return (V)(__builtin_convertvector(a, Vuh) | __builtin_convertvector(b, Vuh) << 8); }
I V shh(V v) { Hh a = HALF(Hh, v, 0), b = HALF(Hh, v, 1); return (V)(__builtin_convertvector(a, Vuw) | __builtin_convertvector(b, Vuw) << 16); }
static const V chi_so = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127};
I V qset(u32 n) { return n > 127 ? ~(V){} : (V)(chi_so < (u8)n); }
I V prefix(V q) { u8 d[128], s = 0; memcpy(d, &q, 128); LP(k) { s += d[k] & 1; d[k] = s; } V o; memcpy(&o, d, 128); return o; }
I void hist(V *v, V in, V q) { u8 a[128], m[128]; memcpy(a, &in, 128); memcpy(m, &q, 128); LP(k) if (m[k]) ((u16 *)&v[a[k] >> 3])[(k >> 4) * 8 + (a[k] & 7)]++; }
I void gather(u32 rt, u32 mu, V o, u32 a) { u16 f[64]; memcpy(f, &o, 128); a &= ~127u; rt &= ~1u; for (int i = 0; i < 64; i++) if ((u32)f[i] <= (mu | 1)) { u16 x; memcpy(&x, M + (u32)(rt + (f[i] & ~1)), 2); memcpy(M + a + 2 * i, &x, 2); } }
// nhân 32x16 → 48 bit
I P mpye(V u, V v) { Vw a = (Vw)u; Vuw b = E16(v); Vw hi = a >> 16; Vuw lo = (Vuw)a & 0xffffu; Vuw pl = lo * b; Vw ph = hi * (Vw)b;          // p = ph<<16 + pl
    Vuw s = (Vuw)ph + (pl >> 16); return (P){(V)(pl << 16), (V)s}; }                                                                         // p>>16 = ph + (pl>>16)
I P mpyo_acc(P x, V u, V v) { s32 a[32], b[32], h[32], l[32]; memcpy(a, &u, 128); memcpy(b, &v, 128); memcpy(h, &x.b, 128); memcpy(l, &x.a, 128);
    for (int i = 0; i < 32; i++) { s64 p = (s64)a[i] * (b[i] >> 16) + h[i]; h[i] = (s32)(p >> 16); l[i] = (s32)(((u32)l[i] >> 16) | (u32)(p & 0xffff) << 16); } memcpy(&x.b, h, 128); memcpy(&x.a, l, 128); return x; }
I V addsw(V u, V v) { Vuw a = (Vuw)u, b = (Vuw)v, s = a + b; return (V)(s | (Vuw)(s < a)); }
I V vdmpyh(V u, u32 r) { Vw a = SE16(u) * (s32)(s16)r, b = SO16(u) * ((s32)r >> 16), s = (Vw)((Vuw)a + (Vuw)b); Vw ov = (~(a ^ b) & (a ^ s)) >> 31; Vw m = (a >> 31) ^ 0x7fffffff; return SEL(ov, m, s); }
void ext(C *, int); void hx_call(C *, u32);
