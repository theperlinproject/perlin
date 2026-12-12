#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

namespace perlin::resolution {
    constexpr int Clamp(int percent) {
        return std::clamp(percent, 25, 100);
    }
    inline int FromSlider(float fraction) {
        return std::isfinite(fraction)
                   ? 25 + static_cast<int>(std::lround(std::clamp(fraction, 0.0f, 1.0f) * 75.0f))
                   : 100;
    }
    constexpr float ToSlider(int percent) {
        return static_cast<float>(Clamp(percent) - 25) / 75.0f;
    }
    constexpr int FromStored(int manual, int legacy, bool upscaleEnabled) {
        return manual >= 0 ? Clamp(manual) : upscaleEnabled ? Clamp(legacy) : 100;
    }
    struct Mode {
        float scale;
        int upscaler;
        float sharpness;
    };
    inline Mode Select(int percent, bool enabled, std::string_view method, int sharpness,
                       float dynamic = 1.0f, bool exporting = false) {
        if (exporting)
            return {1.0f, 0, 0.0f};
        const float scale = static_cast<float>(Clamp(percent)) / 100.0f;
        const int filter = !enabled || method == "off"               ? 0
                           : method == "temporal" || method == "taa" ? 3
                           : method == "fsr1"                        ? 2
                           : method == "bicubic"                     ? 1
                           : method == "bilinear"                    ? 4
                                                                     : 0;
        if (!filter)
            return {scale, scale < 1.0f ? 4 : 0, 0.0f};
        return {std::min(scale, std::clamp(dynamic, 0.25f, 1.0f)), filter,
                static_cast<float>(std::clamp(sharpness, 0, 100)) / 100.0f};
    }
}
