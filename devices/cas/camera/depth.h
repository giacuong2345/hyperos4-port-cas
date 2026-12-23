#pragma once
#include <cstdint>
// Sửa bản đồ độ sâu 8 bit tại chỗ. rgb: ảnh 512x512 của cùng khung hình, rot: góc xoay để ảnh
// đứng thẳng, (tx, ty): điểm lấy nét 0..1. Trả false nếu giữ nguyên bản gốc.
bool DepthRefine(uint8_t *depth, int w, int h, const uint8_t *rgb, int rot, float tx, float ty);
void DepthPrepare();   // nạp mạng ở luồng nền
