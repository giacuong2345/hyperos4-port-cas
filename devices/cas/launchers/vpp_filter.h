#pragma once
#include <memory>

class C2ComponentStore;

// Trả về kho codec có thêm bước tăng cường hình ảnh / bù khung hình khi được bật.
std::shared_ptr<C2ComponentStore> wrapWithVpp(std::shared_ptr<C2ComponentStore> store);
