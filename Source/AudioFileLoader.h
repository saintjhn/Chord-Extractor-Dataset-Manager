#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
struct Audio {
    int rate = 0;
    std::vector<float> stereo, peaks;
    double length() const { return stereo.size() / (2. * rate); }
    float sample(double seconds, int channel) const {
        double p = seconds * rate;
        size_t i = size_t(p) * 2 + channel;
        if (i >= stereo.size())
            return 0;
        float a = stereo[i];
        return i + 2 < stereo.size() ? a + (stereo[i + 2] - a) * float(p - floor(p)) : a;
    }
};
std::shared_ptr<Audio> loadAudio(const std::filesystem::path &, const std::atomic<bool> &);
