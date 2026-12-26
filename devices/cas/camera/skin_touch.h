#pragma once
#include <cstdint>
// Làm đều da bằng mạng ABPN (Alibaba, Apache 2.0). Mạng chỉ trả về một lớp hoà màu mịn, chi tiết da vẫn là của ảnh gốc.
// ai, turn: kết quả của SkinMask. Trả về mức thay đổi trung bình trên da (0..255), 0 nếu không làm gì.
float TouchPass(uint8_t *y, int yStride, uint8_t *uv, int uvStride, int w, int h, bool crFirst, const float *ai, bool person, int turn);
void TouchPrepare();   // nạp mạng ở luồng nền
