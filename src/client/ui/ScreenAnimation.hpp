#pragma once
#include <algorithm>
#include <cmath>
namespace perlin::ui {
    struct ScreenAnimationPose {
        float x = 0, y = 0, w = 0, h = 0, alpha = 0;
    };
    inline ScreenAnimationPose SampleScreenAnimation(float t, float width, float height) {
        if (!std::isfinite(t) || !std::isfinite(width) || !std::isfinite(height) || width <= 0 ||
            height <= 0 || t < 0 || t >= 1)
            return {};
        const auto smooth = [](float v) {
            v = std::clamp(v, 0.0f, 1.0f);
            return v * v * (3 - 2 * v);
        };
        const float rise = smooth(t / 0.34f);
        const float size =
            std::min(width, height) * (0.15f + 0.36f * rise) * (1 - 0.25f * smooth((t - 0.72f) / 0.28f));
        const float spin = 1.0f - 0.65f * (1.0f - rise) * std::abs(std::sin(t * 18.8495559f));
        const float w = size * spin;
        const float alpha = 1.0f - smooth((t - 0.75f) / 0.25f);
        return {(width - w) * 0.5f, height * (0.5f + 0.65f * (1.0f - rise)) - size * 0.5f, w, size, alpha};
    }
}
