#pragma once
#include <cstdint>
// Hai lớp 256x256 nối nhau, cùng chiều với ảnh NV12/NV21: xác suất là da, rồi riêng da mặt. Trả 0 nếu mạng không chạy hoặc
// không thấy da người, 1 nếu chỉ thấy da thân, 2 nếu thấy rõ mặt.
// turn: số lần xoay 90 độ để người đứng thẳng.
int SkinMask(const uint8_t *y, int yStride, const uint8_t *uv, int uvStride, int w, int h, bool crFirst, float *out, int *turn);
// Mặt nạ người 256x256 (0..255) từ ảnh RGB 512x512 đã đứng thẳng.
bool PersonMask(const uint8_t *rgb, uint8_t *out);
void SkinPrepare();   // nạp mạng ở luồng nền
