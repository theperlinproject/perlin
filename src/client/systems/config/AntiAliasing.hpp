#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <string_view>

namespace perlin::antialiasing {
    inline constexpr std::array<int, 6> kLevels{0, 1, 2, 4, 8, 16};
    constexpr int Index(int quality) {
        for (int i = static_cast<int>(kLevels.size()) - 1; i > 0; --i)
            if (quality >= kLevels[i])
                return i;
        return 0;
    }
    constexpr int Clamp(int quality) {
        return kLevels[Index(quality)];
    }
    constexpr int FromStored(int quality, bool legacyRgss) {
        return quality < 0 ? (legacyRgss ? 4 : 0) : Clamp(quality);
    }
    constexpr float ToSlider(int quality) {
        return static_cast<float>(Index(quality)) / static_cast<float>(kLevels.size() - 1);
    }
    inline int FromSlider(float fraction) {
        if (!std::isfinite(fraction))
            return 0;
        return kLevels[static_cast<size_t>(
            std::lround(std::clamp(fraction, 0.0f, 1.0f) * (kLevels.size() - 1)))];
    }
    constexpr int Parse(std::string_view value) {
        if (value == "off" || value == "0")
            return 0;
        if (value == "1")
            return 1;
        if (value == "2")
            return 2;
        if (value == "4")
            return 4;
        if (value == "8")
            return 8;
        if (value == "16")
            return 16;
        return -1;
    }
}
