#pragma once
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <vector>

namespace perlin::weather_visuals {
    inline constexpr int TileWidth = 64, TileHeight = 256;
    inline constexpr float AlphaCutoff = 0.1f;

    // Java 26.3 clamps squared distance before interpolating to 0.5.
    inline float Opacity(bool snow, float distanceSquared, int radius, float rain) {
        const float fade =
            1.0f - std::clamp(distanceSquared / static_cast<float>(radius * radius), 0.0f, 1.0f);
        return std::clamp((0.5f + (snow ? 0.3f : 0.5f) * fade) * rain, 0.0f, 1.0f);
    }

    // Original, sparse procedural tiles for offline use when the Java assets
    // are unavailable. Never stretch a short Bedrock atlas strip into a tile.
    inline std::vector<uint8_t> FallbackTile(bool snow) {
        std::vector<uint8_t> rgba(TileWidth * TileHeight * 4, 0);
        uint32_t state = snow ? 0x29b1d4efu : 0x81a7c93bu;
        const auto random = [&]() {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        };
        for (int i = 0; i < (snow ? 116 : 34); ++i) {
            const int x = static_cast<int>(random() % TileWidth);
            const int y = static_cast<int>(random() % TileHeight);
            const int length = snow ? 1 : 7 + static_cast<int>(random() % 10);
            const int opacity = snow ? 255 : 95 + static_cast<int>(random() % 75);
            for (int n = 0; n < length; ++n) {
                const int a = snow ? opacity : opacity * std::min({n + 1, length - n, 3}) / 3;
                auto* p = &rgba[((y + n) % TileHeight * TileWidth + x) * 4];
                p[0] = snow ? 255 : 104;
                p[1] = snow ? 255 : 131;
                p[2] = snow ? 255 : 188;
                p[3] = std::max(p[3], static_cast<uint8_t>(a));
            }
        }
        return rgba;
    }
    // Java int arithmetic wraps modulo 2^32, including negative world coordinates.
    inline uint32_t ColumnSeed(int x, int z) {
        const uint32_t a = static_cast<uint32_t>(x), b = static_cast<uint32_t>(z);
        return (a * a * 3121u + a * 45238971u) ^ (b * b * 418711u + b * 13761u);
    }
    inline float RainScroll(int64_t tick, float partial, int x, int z, float random) {
        const uint32_t a = static_cast<uint32_t>(x), b = static_cast<uint32_t>(z);
        const uint32_t phase = a * a * 3121u + a * 45238971u + b * b * 418711u + b * 13761u;
        // Preserve continuous scrolling between ticks. Reducing time modulo
        // 32 *before* multiplying by the random speed causes visible jumps.
        const float time =
            static_cast<float>((static_cast<uint32_t>(tick) & 131071u) + (phase & 255u)) + partial;
        return std::fmod(-time / 32.0f * (3.0f + random), 32.0f);
    }
    // Rain density follows unmodified sky exposure, not time-of-day light or
    // block light. Covered caves should not inherit the surface rain fog.
    inline float RainFog(float rain, int skyLight, bool overworld) {
        return overworld ? std::clamp(rain, 0.0f, 1.0f) * std::clamp(skyLight, 0, 15) / 15.0f : 0.0f;
    }
}
