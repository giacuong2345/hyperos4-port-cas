#pragma once
#include <cstdint>

// Gộp một loạt ảnh chụp liền nhau thành một ảnh nét hơn và ít nhiễu hơn, rồi phóng vùng cắt ra cỡ đích.
// Mọi ảnh là NV12 hoặc NV21 cùng cỡ.
struct MergeJob {
    struct Frame { const uint8_t *y, *uv; } frame[16];
    int n, w, h, ys, uvs;       // số ảnh, cỡ và bề rộng dòng của ảnh vào
    int left, top, cw, ch;      // vùng cắt
    uint8_t *oy, *ouv;
    int W, H, oys, ouvs;        // ảnh ra
};
struct MergeInfo { int ref, used; float noise, sharp, shift; };

// Chỉ chạy bằng GPU. false: ảnh ra chưa bị đụng tới, dùng cách khác.
bool MergeBurst(const MergeJob &, MergeInfo *);
void MergeWarm();
