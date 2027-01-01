#pragma once
#include "client/systems/gfx/FrustumPlanes.hpp"
#include "render/UiPrimitives.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

namespace perlin::weather_visuals {
    // A 31 by 31 window has no collisions, including across negative coordinates.
    inline constexpr int MaxRadius = 15;
    inline constexpr unsigned CacheSide = 32;
    static_assert(CacheSide > MaxRadius * 2 && !(CacheSide & (CacheSide - 1)));
    constexpr unsigned ColumnIndex(int x, int z) {
        return (static_cast<unsigned>(z) & (CacheSide - 1)) * CacheSide +
               (static_cast<unsigned>(x) & (CacheSide - 1));
    }

    // Three rows amortize plane tests without making the bounds too wide at radius five.
    inline constexpr int RowsPerGroup = 3;
    template <class Planes>
    inline unsigned RowGroupMask(const Planes& planes, int cx, int cy, int cz, int radius, int dz) {
        const int lastZ = cz + std::min(radius, dz + RowsPerGroup - 1);
        return FrustumPlaneMask(planes, cx - radius - .25f, static_cast<float>(cy - radius), cz + dz - .25f,
                                cx + radius + 1.25f, static_cast<float>(cy + radius), lastZ + 1.25f);
    }

    inline constexpr int TileWidth = 64, TileHeight = 256;
    inline constexpr uint32_t ScrollTickMask = 131071u;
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

    // Rectangles that hold every texel a sheet can show, without any overlap. Nothing when the texture is
    // so full that whole sheets cost less.
    inline std::vector<SheetPiece> VisiblePieces(const std::vector<uint8_t>& rgba, int width, int height,
                                                 size_t most) {
        struct Box {
            int x0, y0, x1, y1;
            int Area() const {
                return (x1 - x0) * (y1 - y0);
            }
            bool Touches(const Box& o) const {
                return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1;
            }
            Box With(const Box& o) const {
                return {std::min(x0, o.x0), std::min(y0, o.y0), std::max(x1, o.x1), std::max(y1, o.y1)};
            }
        };
        constexpr size_t kMostBoxes = 256;
        // A sheet only makes the texture fainter, so the texels below the cutoff are never seen.
        const auto seen = [&](int x, int y) {
            return static_cast<float>(rgba[(static_cast<size_t>(y) * width + x) * 4 + 3]) / 255.0f >=
                   AlphaCutoff;
        };
        std::vector<Box> boxes;
        std::vector<size_t> open, next; // those that reach the row above
        for (int y = 0; y < height; ++y) {
            next.clear();
            for (int x = 0; x < width; ++x) {
                if (!seen(x, y))
                    continue;
                const int start = x;
                while (x < width && seen(x, y))
                    ++x;
                const auto above = std::find_if(open.begin(), open.end(), [&](size_t i) {
                    return boxes[i].x0 == start && boxes[i].x1 == x;
                });
                if (above != open.end()) {
                    boxes[*above].y1 = y + 1;
                    next.push_back(*above);
                } else {
                    if (boxes.size() == kMostBoxes)
                        return {};
                    next.push_back(boxes.size());
                    boxes.push_back({start, y, x, y + 1});
                }
            }
            open.swap(next);
        }
        // Join those that add the fewest empty texels.
        while (boxes.size() > std::max<size_t>(most, 1)) {
            size_t first = 0, second = 1;
            int least = std::numeric_limits<int>::max();
            for (size_t i = 0; i < boxes.size(); ++i)
                for (size_t j = i + 1; j < boxes.size(); ++j) {
                    const int added = boxes[i].With(boxes[j]).Area() - boxes[i].Area() - boxes[j].Area();
                    if (added < least) {
                        least = added;
                        first = i;
                        second = j;
                    }
                }
            Box joined = boxes[first].With(boxes[second]);
            for (bool grew = true; grew;) {
                grew = false;
                for (size_t i = 0; i < boxes.size();) {
                    if (!joined.Touches(boxes[i])) {
                        ++i;
                        continue;
                    }
                    joined = joined.With(boxes[i]);
                    boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(i));
                    grew = true;
                }
            }
            boxes.push_back(joined);
        }
        int covered = 0;
        std::vector<SheetPiece> pieces;
        for (const Box& box : boxes) {
            covered += box.Area();
            pieces.push_back({static_cast<float>(box.x0) / width, static_cast<float>(box.y0) / height,
                              static_cast<float>(box.x1) / width, static_cast<float>(box.y1) / height});
        }
        if (covered > width * height / 3)
            return {};
        // From top to bottom, so that a part of a sheet needs one run of them.
        std::ranges::sort(pieces, {}, &SheetPiece::v0);
        return pieces;
    }

    // Shortens the sheets to the heights that can be on the screen and drops those without any. Each has
    // four corners: two at its upper edge, then two at its lower one.
    template <class Planes> void ClipSheets(std::vector<UiVertex>& quads, const Planes& planes) {
        constexpr float kMargin = 0.25f, kLevel = 1e-4f, kTexturesPerBlock = 0.25f;
        size_t kept = 0;
        for (size_t i = 0; i + 4 <= quads.size(); i += 4) {
            const UiVertex* quad = quads.data() + i;
            const auto [x0, x1] = std::minmax(quad[0].x, quad[1].x);
            const auto [z0, z1] = std::minmax(quad[0].z, quad[1].z);
            const float top = quad[0].y;
            float low = quad[2].y, high = top;
            for (const auto& p : planes) {
                // The furthest the sheet gets inside the plane at the height of zero.
                const float inside = p[0] * (p[0] >= 0 ? x1 + kMargin : x0 - kMargin) +
                                     p[2] * (p[2] >= 0 ? z1 + kMargin : z0 - kMargin) + p[3];
                if (p[1] > kLevel)
                    low = std::max(low, -inside / p[1] - kMargin);
                else if (p[1] < -kLevel)
                    high = std::min(high, -inside / p[1] + kMargin);
            }
            if (!(low < high))
                continue;
            UiVertex corners[4] = {quad[0], quad[1], quad[2], quad[3]};
            const float v = corners[0].v;
            corners[0].y = corners[1].y = high;
            corners[2].y = corners[3].y = low;
            corners[0].v = corners[1].v = v + (top - high) * kTexturesPerBlock;
            corners[2].v = corners[3].v = v + (top - low) * kTexturesPerBlock;
            std::copy_n(corners, 4, quads.data() + kept);
            kept += 4;
        }
        quads.resize(kept);
    }

    // The pieces that a sheet needs, counted through copies of the texture below each other.
    struct PieceRun {
        uint32_t first = 0, end = 0;
        auto operator<=>(const PieceRun&) const = default;
    };
    // `top` is where the sheet starts inside the texture, `height` counts in textures. Both are rounded, so
    // that many sheets share a run and with it a draw.
    inline PieceRun PiecesOf(std::span<const SheetPiece> pieces, float top, float height) {
        constexpr float kSteps = 4.0f, kLengthSteps = 2.0f;
        const float start = std::floor(top * kSteps) / kSteps;
        const float stop = std::ceil((top + height) * kLengthSteps) / kLengthSteps;
        const auto count = static_cast<uint32_t>(pieces.size());
        const float row = std::floor(stop), rest = stop - row;
        PieceRun run;
        while (run.first < count && pieces[run.first].v1 <= start)
            ++run.first;
        run.end = static_cast<uint32_t>(row) * count;
        for (uint32_t i = 0; i < count && pieces[i].v0 < rest; ++i)
            ++run.end;
        return run;
    }

    // Java int arithmetic wraps modulo 2^32, including negative world coordinates.
    inline uint32_t ColumnSeed(int x, int z) {
        const uint32_t columnX = static_cast<uint32_t>(x), columnZ = static_cast<uint32_t>(z);
        return (columnX * columnX * 3121u + columnX * 45238971u) ^
               (columnZ * columnZ * 418711u + columnZ * 13761u);
    }
    class JavaRandom {
        static constexpr uint64_t multiplier = 0x5DEECE66Dull;
        static constexpr uint64_t increment = 0xBull;
        static constexpr int stateBits = 48;
        static constexpr uint64_t stateMask = (1ull << stateBits) - 1;

    public:
        void SetSeed(int64_t seed) {
            state = (static_cast<uint64_t>(seed) ^ multiplier) & stateMask;
            haveGaussian = false;
        }
        float NextFloat() {
            return static_cast<float>(Next(24)) / static_cast<float>(1 << 24);
        }
        double NextDouble() {
            return static_cast<double>((static_cast<int64_t>(Next(26)) << 27) + Next(27)) *
                   (1.0 / static_cast<double>(1ll << 53));
        }
        double NextGaussian() {
            if (haveGaussian) {
                haveGaussian = false;
                return nextGaussian;
            }
            double v1, v2, sq;
            do {
                v1 = 2.0 * NextDouble() - 1.0;
                v2 = 2.0 * NextDouble() - 1.0;
                sq = v1 * v1 + v2 * v2;
            } while (sq >= 1.0 || sq == 0.0);
            const double mul = std::sqrt(-2.0 * std::log(sq) / sq);
            nextGaussian = v2 * mul;
            haveGaussian = true;
            return v1 * mul;
        }

    private:
        int32_t Next(int bits) {
            state = (state * multiplier + increment) & stateMask;
            return static_cast<int32_t>(static_cast<int64_t>(state) >> (stateBits - bits));
        }
        uint64_t state = 0;
        bool haveGaussian = false;
        double nextGaussian = 0.0;
    };

    inline uint32_t RainPhase(int x, int z) {
        const uint32_t columnX = static_cast<uint32_t>(x), columnZ = static_cast<uint32_t>(z);
        const uint32_t phase =
            columnX * columnX * 3121u + columnX * 45238971u + columnZ * columnZ * 418711u + columnZ * 13761u;
        return phase & 255u;
    }

    struct ColumnMotion {
        float rainSpeed = 0.0f;
        uint32_t rainPhase = 0;
        double u = 0.0, uDrift = 0.0, v = 0.0, vDrift = 0.0;
    };
    inline ColumnMotion SampleMotion(int x, int z, bool snow) {
        JavaRandom random;
        random.SetSeed(static_cast<int64_t>(static_cast<int32_t>(ColumnSeed(x, z))));
        ColumnMotion motion;
        if (snow) {
            motion.u = random.NextDouble();
            motion.uDrift = random.NextGaussian();
            motion.v = random.NextDouble();
            motion.vDrift = random.NextGaussian();
        } else {
            motion.rainSpeed = random.NextFloat();
            motion.rainPhase = RainPhase(x, z);
        }
        return motion;
    }
    inline float RainScroll(int64_t tick, float partial, uint32_t phase, float random) {
        // Preserve continuous scrolling between ticks. Reducing time modulo
        // 32 *before* multiplying by the random speed causes visible jumps.
        const float time =
            static_cast<float>((static_cast<uint32_t>(tick) & ScrollTickMask) + phase) + partial;
        return std::fmod(-time / 32.0f * (3.0f + random), 32.0f);
    }
    inline float RainScroll(int64_t tick, float partial, int x, int z, float random) {
        return RainScroll(tick, partial, RainPhase(x, z), random);
    }
    // Rain density follows unmodified sky exposure, not time-of-day light or
    // block light. Covered caves should not inherit the surface rain fog.
    inline float RainFog(float rain, int skyLight, bool overworld) {
        return overworld ? std::clamp(rain, 0.0f, 1.0f) * std::clamp(skyLight, 0, 15) / 15.0f : 0.0f;
    }
}
