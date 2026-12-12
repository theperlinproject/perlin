#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace perlin::display {
    struct Extent {
        int width = 0;
        int height = 0;

        constexpr bool Valid() const {
            return width > 0 && height > 0;
        }
        constexpr bool operator==(const Extent&) const = default;
    };

    // Publish both framebuffer dimensions together to the render thread.
    constexpr uint64_t Pack(Extent e) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(e.width)) << 32) |
               static_cast<uint32_t>(e.height);
    }
    constexpr Extent Unpack(uint64_t value) {
        return {static_cast<int>(value >> 32), static_cast<int>(value & 0xffffffffu)};
    }

    inline Extent PixelsFromDips(double width, double height, double dpi) {
        const double scale = dpi / 96.0;
        const double w = std::round(width * scale), h = std::round(height * scale);
        constexpr double limit = (std::numeric_limits<int>::max)();
        if (!std::isfinite(scale) || scale <= 0 || !std::isfinite(w) || !std::isfinite(h) || w < 1 || h < 1 ||
            w > limit || h > limit)
            return {};
        return {static_cast<int>(w), static_cast<int>(h)};
    }

    constexpr float PixelCoordinate(float value, int logical, int pixels) {
        return logical > 0 && pixels > 0 ? value * static_cast<float>(pixels) / static_cast<float>(logical)
                                         : value;
    }

    constexpr float PointerSpeed(float seconds, int framebufferHeight) {
        return 980.0f * seconds * static_cast<float>(framebufferHeight > 0 ? framebufferHeight : 720) /
               720.0f;
    }

    struct Metrics {
        Extent logical;
        Extent pixels;
        float contentScale = 1.0f;
        constexpr float X(float x) const {
            return PixelCoordinate(x, logical.width, pixels.width);
        }
        constexpr float Y(float y) const {
            return PixelCoordinate(y, logical.height, pixels.height);
        }
        constexpr bool Valid() const {
            return logical.Valid() && pixels.Valid();
        }
        constexpr bool operator==(const Metrics&) const = default;
    };
}
