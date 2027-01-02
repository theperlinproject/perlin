#pragma once

#include "client/systems/sprites/IconCursor.hpp"

#include <array>
#include <cmath>

namespace perlin {
    struct Texture;
}

namespace perlin::ui {
    inline constexpr int kBedrockCrosshairSize = 16;
    inline constexpr int kCrosshairSize = 15;
    inline constexpr int kAttackSize = 16;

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
                        const Texture& ready, const Texture& bedrock);
    CursorLayers BedrockCursorLayers(float centerX, float centerY, float unit);
    int AttackIndicator(float strength, bool slowAttack, bool livingTarget);
    CursorLayers BuildCursorLayers(float x, float y, float w, float h, int attack, float attackX,
                                   float attackY);

    struct CrosshairBounds {
        float x, y, size;
    };

    inline CrosshairBounds AttackIndicatorRect(float centerX, float centerY, float unit) {
        return {(std::trunc(centerX) - 8) * unit, (std::trunc(centerY) + 9) * unit, kAttackSize * unit};
    }

    inline CrosshairBounds CrosshairRect(float centerX, float centerY, float unit) {
        constexpr float halfSize = kCrosshairSize * 0.5f;
        return {std::trunc(centerX - halfSize) * unit, std::trunc(centerY - halfSize) * unit,
                kCrosshairSize * unit};
    }
}
