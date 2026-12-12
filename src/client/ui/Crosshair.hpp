#pragma once

#include <array>
#include <cmath>

namespace perlin {
    struct Texture;
}

namespace perlin::ui {
    inline constexpr int kCrosshairSize = 16;

    constexpr int kAttackReady = 17;

    struct CursorQuad {
        float x, y, w, h;
        float u, top, bottom;
    };

    struct CursorLayers {
        std::array<CursorQuad, 3> quads{};
        int count = 0;
    };

    Texture CursorAtlas(const Texture& cursor, const Texture& track, const Texture& fill,
                        const Texture& ready);
    int AttackIndicator(float strength, bool slowAttack, bool livingTarget);
    CursorLayers BuildCursorLayers(float x, float y, float w, float h, int attack);

    struct CrosshairBounds {
        float x, y, size;
    };

    inline CrosshairBounds CrosshairRect(float centerX, float centerY, int scale) {
        constexpr float halfSize = kCrosshairSize * 0.5f;
        return {std::trunc(centerX - halfSize) * scale, std::trunc(centerY - halfSize) * scale,
                static_cast<float>(kCrosshairSize * scale)};
    }
}
