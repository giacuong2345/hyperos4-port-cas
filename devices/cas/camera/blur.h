#pragma once
#include <cstdint>
// Bộ xoá phông của Xiaomi 15 (libmiphone_capture_bokeh.so). Trả false thì ảnh ra chưa dùng được, gọi bộ gốc.
struct BlurImage { int w, h, stride; uint8_t *data; bool crFirst; };   // NV12/NV21, UV ngay sau Y
struct BlurDepth { const uint8_t *depth, *person; int w, h; };         // person: mặt nạ chủ thể hoặc nullptr
bool BlurXi15(const BlurImage &in, const BlurImage &out, const BlurDepth &d, int rot, int aperture, float x, float y);
void BlurClose();   // trả bộ nhớ khi đóng camera
