#pragma once
#include <cstdint>
#include <vector>

// Bản đồ sợi (tóc, lông mày, lông tay, lông thú), W*H ô, mỗi ô q*q điểm ảnh: 0 là không phải, 1 là chắc.
// Sợi mảnh yếu ngang nhiễu nên nhìn từng điểm thì không phân biệt được. Khác ở chỗ sợi chạy cùng một hướng
// trên cả mảng, nhiễu thì không theo hướng nào; mép đồ vật cũng có hướng nhưng chỉ là một đường.
// turn: hướng sợi trong từng ô, cặp (cos 2θ, sin 2θ) nhân với mức cùng hướng.
// noise: độ nhiễu đo dọc theo sợi, nên tóc lông kín khung cũng không bị tính là nhiễu.
std::vector<float> Strands(const uint8_t *y, int ys, int w, int h, int q, int W, int H, float *noise = nullptr, std::vector<float> *turn = nullptr);
