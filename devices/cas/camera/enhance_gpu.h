#pragma once
#include <cstdint>

// Phần nặng của EnhancePass (mỗi điểm ảnh một lượt). Hai bản CPU và GPU cho cùng kết quả.
struct EnhanceJob {
    uint8_t *y; int ys;
    uint8_t *uv; int uvs;
    int w, h, cb;               // cb: vị trí byte Cb trong cặp màu
    int q, W, H;                // bản thu nhỏ
    const float *lc, *keep, *strand;   // W*H
    const float *turn;          // W*H cặp, hướng sợi (strand.h)
    float grain;                // mức lọc dọc theo sợi, 0 đến 1
    float lo, hi, power;
    float fine;                 // bù riêng nét mảnh nhất (1 đến 2 điểm ảnh)
    const float *curve, *night, *calm, *calmC; // 256
    const int8_t *table;        // 2*65536 cặp
};

// false: máy không có GPU dùng được hoặc GPU báo lỗi, ảnh còn nguyên, bên gọi chạy CPU.
bool EnhanceGpu(const EnhanceJob &j);
void EnhanceCpu(const EnhanceJob &j);
// Dựng chương trình GPU sẵn ở luồng phụ, gọi nhiều lần không sao.
void EnhanceWarm();
