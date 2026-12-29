#pragma once
#include <cstdint>

// Độ nét, tương phản vùng và màu cho mọi ảnh. NV12/NV21, sửa tại chỗ.
// skin: bản đồ da 256x256 (NULL nếu ảnh không có người), chỗ đó làm rất nhẹ.
// softness: mức kéo nét thêm cho ảnh mềm (0 đến 1).
// tele: ảnh từ ống 5x, có thêm bước khử lớp mờ theo từng vùng.
// Trả về độ nhiễu đo được, 0 nếu không xử lý.
float EnhancePass(uint8_t *y, int ys, uint8_t *uv, int uvs, int w, int h, bool crFirst, const float *skin,
                  bool gpuOn = true, bool *usedGpu = nullptr, float *softness = nullptr, bool tele = false);
