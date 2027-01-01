#pragma once
#include "client/systems/gfx/FrustumPlanes.hpp"
#include "world/level/chunk/ViewDistance.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace perlin::gpu {
    // Tests squares of 8 x 8 chunk columns before the columns themselves. At 96 chunks there are 29000 columns and
    // 600 squares, and most squares lie fully outside or fully inside of the view.
    class RegionMasks {
    public:
        enum class Kind : uint8_t { Test, Outside, Inside };

        void Build(const FrustumMaskBatch& planes, int viewX, int viewZ, int radius, float lowest,
                   float highest) {
            firstX = (viewX - radius - 1) >> kShift;
            firstZ = (viewZ - radius - 1) >> kShift;
            width = ((viewX + radius + 1) >> kShift) - firstX + 1;
            depth = ((viewZ + radius + 1) >> kShift) - firstZ + 1;
            kinds.assign(static_cast<size_t>(width) * static_cast<size_t>(depth), Kind::Test);
            for (int z = 0; z < depth; ++z)
                for (int x = 0; x < width; ++x)
                    kinds[Index(x, z)] =
                        Classify(planes, viewX, viewZ, radius, lowest, highest, firstX + x, firstZ + z);
        }

        // A column outside of the squares is farther away than the view distance.
        Kind Of(int cx, int cz) const {
            const int x = (cx >> kShift) - firstX, z = (cz >> kShift) - firstZ;
            return x < 0 || z < 0 || x >= width || z >= depth ? Kind::Outside : kinds[Index(x, z)];
        }

    private:
        static constexpr int kShift = 3, kSide = 1 << kShift;

        size_t Index(int x, int z) const {
            return static_cast<size_t>(z) * static_cast<size_t>(width) + static_cast<size_t>(x);
        }

        static Kind Classify(const FrustumMaskBatch& planes, int viewX, int viewZ, int radius, float lowest,
                             float highest, int rx, int rz) {
            const int x0 = rx * kSide, z0 = rz * kSide, x1 = x0 + kSide - 1, z1 = z0 + kSide - 1;
            if (!InJavaViewDistance(viewX, viewZ, std::clamp(viewX, x0, x1), std::clamp(viewZ, z0, z1),
                                    radius))
                return Kind::Outside;
            // A block of margin, so that rounding never decides differently for the square than for a column.
            constexpr float margin = 1.0f;
            const uint8_t mask = planes.Mask(static_cast<float>(x0) * 16.0f - margin, lowest - margin,
                                             static_cast<float>(z0) * 16.0f - margin,
                                             static_cast<float>(x1 + 1) * 16.0f + margin, highest + margin,
                                             static_cast<float>(z1 + 1) * 16.0f + margin);
            if (mask == kFrustumOutside)
                return Kind::Outside;
            const int farX = viewX - x0 > x1 - viewX ? x0 : x1, farZ = viewZ - z0 > z1 - viewZ ? z0 : z1;
            return !mask && InJavaViewDistance(viewX, viewZ, farX, farZ, radius) ? Kind::Inside : Kind::Test;
        }

        int firstX = 0, firstZ = 0, width = 0, depth = 0;
        std::vector<Kind> kinds;
    };
}
