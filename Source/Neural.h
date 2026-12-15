#pragma once
#include "Model.h"

namespace neural {
struct Paths {
    std::filesystem::path library, model;
};
Paths installed();
using Observer = void (*)(const float *);
Project analyse(const Audio &, const Paths &, const std::atomic<bool> &, std::atomic<int> &,
                Observer = nullptr, int limit = 99);
} // namespace neural
