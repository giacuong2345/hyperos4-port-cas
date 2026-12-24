// phần chung cho hai bên: số học không phụ thuộc máy
static double c_exp(double x) { if (x > 709.7) return 1e308 * 10; if (x < -745) return 0; double k = x * 1.4426950408889634; long long n = (long long)(k + (k < 0 ? -.5 : .5)); double r = (x - (double)n * 6.93147180369123816490e-01) - (double)n * 1.90821492927058770002e-10, s = 1; for (int i = 13; i > 0; i--) s = 1 + r * s * (1. / i);
    union { double d; unsigned long long u; } v; if (n < -1000) { v.u = (unsigned long long)(n + 200 + 1023) << 52; s *= v.d; n = -200; } v.u = (unsigned long long)(n + 1023) << 52; return s * v.d; }
static double c_modf(double x, double *ip) { union { double d; unsigned long long u; } v = {x}; int e = (int)(v.u >> 52 & 2047) - 1023; if (e >= 52) { *ip = x; return 0; } if (e < 0) { v.u &= 1ull << 63; *ip = v.d; return x; } v.u &= ~0ull << (52 - e); *ip = v.d; return x - v.d; }
static const int c_el[10] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
