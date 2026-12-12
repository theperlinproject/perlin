#include "client/systems/renderer/gpu/AtlasMipCache.hpp"
#include <cstdio>
#include <cstdlib>
#include <random>
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (0)
int main() {
    using namespace perlin::gpu;
    std::mt19937 rng(372462);
    uint64_t oldBytes = 0, newBytes = 0;
    for (uint32_t step = 0; step < 10000; ++step) {
        const uint32_t w = 1 + rng() % 128, h = 1 + rng() % 128;
        std::vector<uint8_t> before(size_t{w} * h * 4);
        for (auto& b : before)
            b = static_cast<uint8_t>(rng());
        auto after = before;
        const uint32_t x = rng() % w, y = rng() % h;
        const uint32_t rw = 1 + rng() % (w - x), rh = 1 + rng() % (h - y);
        if (step % 5 == 0) {
            for (auto& b : after)
                b = static_cast<uint8_t>(rng());
        } else if (step % 5 != 1) {
            for (uint32_t iy = y; iy < y + rh; ++iy)
                for (uint32_t ix = x; ix < x + rw; ++ix)
                    after[(size_t{iy} * w + ix) * 4 + rng() % 4] ^= 0x80;
        }
        auto rect = ChangedRgbaRect(before, after, w, h);
        CHECK(bool(rect) == (before != after));
        if (rect) {
            CHECK(rect.x + rect.width <= w && rect.y + rect.height <= h);
            uint32_t minX = w, minY = h, maxX = 0, maxY = 0;
            for (uint32_t iy = 0; iy < h; ++iy)
                for (uint32_t ix = 0; ix < w; ++ix) {
                    size_t off = (size_t{iy} * w + ix) * 4;
                    if (std::memcmp(before.data() + off, after.data() + off, 4) != 0) {
                        minX = std::min(minX, ix);
                        minY = std::min(minY, iy);
                        maxX = std::max(maxX, ix + 1);
                        maxY = std::max(maxY, iy + 1);
                    }
                }
            CHECK(rect.x == minX && rect.y == minY && rect.width == maxX - minX &&
                  rect.height == maxY - minY);
            for (uint32_t iy = rect.y; iy < rect.y + rect.height; ++iy) {
                size_t off = (size_t{iy} * w + rect.x) * 4;
                std::memcpy(before.data() + off, after.data() + off, rect.width * 4);
            }
            oldBytes += uint64_t{w} * h * 4;
            newBytes += uint64_t{rect.width} * rect.height * 4;
        }
        CHECK(before == after);
    }
    CHECK(newBytes < oldBytes);
    std::printf("10000 exact texture update comparisons; %llu -> %llu pixel bytes\n",
                static_cast<unsigned long long>(oldBytes), static_cast<unsigned long long>(newBytes));
}
