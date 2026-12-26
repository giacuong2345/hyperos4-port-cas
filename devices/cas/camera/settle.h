#pragma once
#include <cstdint>
struct SettleInfo {
    float twice = 0;    // phần sáng tối hai nhánh cùng muốn đổi, và phần kéo quá tay, đã bỏ bớt (mức trung bình trên da)
    float before = 0, after = 0;   // vân da so với ảnh gốc, trước và sau khi soát
    float back = 0;     // tỉ lệ diện tích da phải kéo lại
    float life = 0;     // sắc hồng ấm bù thêm cho da (đơn vị Cb/Cr)
};
// Gộp hai bản sửa độc lập của cùng một ảnh gốc: y/uv là bản của nhánh da (kết quả ghi đè vào đây),
// ey/euv là bản của nhánh nét và màu cảnh. Ảnh gốc và bản thứ hai không có phần đệm cuối dòng.
void Settle(const uint8_t *oy, const uint8_t *ouv, const uint8_t *ey, const uint8_t *euv, uint8_t *y, int ys, uint8_t *uv, int uvs,
            int w, int h, bool crFirst, const float *ai, SettleInfo *info = nullptr);
