#include "client/systems/renderer/WeatherVisuals.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
using namespace perlin::weather_visuals;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                      \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (false)
static bool Near(float a, float b) {
    return std::abs(a - b) < 0.00001f;
}
int main() {
    CHECK(Near(Opacity(false, 0, 10, 1), 1));
    CHECK(Near(Opacity(true, 0, 10, 1), 0.8f));
    CHECK(Near(Opacity(false, 100, 10, 1), 0.5f));
    CHECK(Near(Opacity(false, 200, 10, 1), 0.5f));
    CHECK(Near(Opacity(true, 200, 10, 1), 0.5f));
    CHECK(Near(Opacity(false, 100, 10, 0.5f), 0.25f));
    CHECK(Near(RainFog(1, 15, true), 1));
    CHECK(Near(RainFog(1, 0, true), 0));
    CHECK(Near(RainFog(0.5f, 6, true), 0.2f));
    CHECK(Near(RainFog(1, 15, false), 0));
    CHECK(Near(RainScroll(32, 0.5f, 0, 0, 0), -3.046875f));
    CHECK(Near(RainScroll(64, 0.5f, 0, 0, 0), -6.046875f));
    CHECK(Near(RainScroll(32, 0, 0, 0, 0.4f) - RainScroll(31, 0, 0, 0, 0.4f), -3.4f / 32));
    CHECK(Near(RainScroll(131072, 0.5f, 0, 0, 0), RainScroll(0, 0.5f, 0, 0, 0)));
    CHECK(Near(RainScroll(32, 0.5f, 3, -7, 0.25f),
               std::fmod(-(32.5f + static_cast<float>((3u * 3u * 3121u + 3u * 45238971u +
                                                       uint32_t(-7) * uint32_t(-7) * 418711u +
                                                       uint32_t(-7) * 13761u) &
                                                      255u)) /
                             32 * 3.25f,
                         32.0f)));
    // An offline fallback must be sparse and have finite drops, not opaque
    // columns or stretched strips. Check across the repeating seam as well.
    for (bool snow : {false, true}) {
        const auto pixels = FallbackTile(snow);
        CHECK(pixels.size() == TileWidth * TileHeight * 4);
        CHECK(pixels == FallbackTile(snow));
        int active = 0, largestRun = 0;
        for (size_t i = 3; i < pixels.size(); i += 4)
            active += pixels[i] >= 26;
        for (int x = 0; x < TileWidth; ++x) {
            int run = 0;
            for (int y = 0; y < 2 * TileHeight; ++y) {
                if (pixels[((y % TileHeight) * TileWidth + x) * 4 + 3] >= 26)
                    largestRun = std::max(largestRun, ++run);
                else
                    run = 0;
            }
        }
        CHECK(active > 0 && active < TileWidth * TileHeight * (snow ? 0.015f : 0.035f));
        CHECK(largestRun <= (snow ? 3 : 40));
    }
    CHECK(ColumnSeed(0, 0) == 0);
    CHECK(ColumnSeed(-30000000, 30000000) == 0xf1fcd200u);
    std::puts("weather visuals selftest passed");
}
