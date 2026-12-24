#pragma once
#include <cstdint>
// level: thanh "Mịn da", 0..1.
// ai: hai lớp của SkinMask (NULL nếu không có). person: mạng thấy rõ mặt người.
// Trả về tỉ lệ diện tích da đã xử lý, 0 nếu không có da.
float SkinPass(uint8_t *y, int yStride, uint8_t *uv, int uvStride, int w, int h, bool crFirst, float level,
               const float *ai, bool person);
// Kéo vùng trắng bị ám màu về mốc trắng của ảnh mẫu, chỉnh cả ảnh. Trả về độ lệch đã chỉnh.
float WhitePass(uint8_t *y, int yStride, uint8_t *uv, int uvStride, int w, int h, bool crFirst, float strength, const float *ai = nullptr);   // ai: chỗ là da thì không tính là vật trắng
