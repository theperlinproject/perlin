#pragma once
#include <array>
#include <cmath>
#include <cstdint>

namespace perlin::gpu {
    struct MenuBlurKernel {
        // Center weight plus up to three positive/negative symmetric pairs.
        // Offsets are in source pixels. pairs == 0 selects original nine taps.
        std::array<float, 4> offsets{};
        std::array<float, 4> weights{};
        uint32_t pairs = 0;
    };

    inline MenuBlurKernel BuildMenuBlurKernel(float radius) noexcept {
        // Keep large or unusual radii on the original path, no heap work.
        if (!std::isfinite(radius) || radius <= 0.01f || radius > 32.0f)
            return {};
        constexpr std::array<double, 5> w{0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541,
                                          0.0162162162};
        std::array<double, 34> pixels{};
        pixels[0] = w[0];
        const double step = static_cast<double>(radius) * 0.25;
        for (unsigned tap = 1; tap <= 4; ++tap) {
            const double offset = tap * step;
            const auto at = static_cast<unsigned>(offset);
            const double frac = offset - at;
            // Positive and negative taps both contribute to the center
            // when their distance is less than one texel.
            pixels[at] += w[tap] * (1.0 - frac) * (at == 0 ? 2.0 : 1.0);
            pixels[at + 1] += w[tap] * frac;
        }
        MenuBlurKernel out;
        out.weights[0] = static_cast<float>(pixels[0]);
        for (unsigned at = 1; at <= 32;) {
            if (pixels[at] == 0.0) {
                ++at;
                continue;
            }
            if (out.pairs == 3)
                return {}; // no improvement over original
            const double next = pixels[at + 1], sum = pixels[at] + next;
            const unsigned i = ++out.pairs;
            out.weights[i] = static_cast<float>(sum);
            out.offsets[i] = static_cast<float>(at + next / sum);
            at += 2;
        }
        return out;
    }
}
