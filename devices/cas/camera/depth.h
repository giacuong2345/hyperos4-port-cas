#pragma once
#include <cstdint>
// Sửa bản đồ độ sâu 8 bit tại chỗ. rgb: ảnh 512x512 của cùng khung hình, rot: góc xoay để ảnh
// đứng thẳng, (tx, ty): điểm lấy nét 0..1. Trả false nếu giữ nguyên bản gốc. person: chỗ cho mặt nạ
// chủ thể w x h, *human cho biết có người hay không (không có thì mặt nạ để trống).
bool DepthRefine(uint8_t *depth, int w, int h, const uint8_t *rgb, int rot, float tx, float ty, uint8_t *person, bool *human);
void DepthPrepare();   // nạp mạng ở luồng nền
