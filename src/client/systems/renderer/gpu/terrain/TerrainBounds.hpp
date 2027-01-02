#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace perlin::gpu {
    template <class Box> inline bool OutsideTerrainBounds(const Box& b, const float (*planes)[4]) {
        for (size_t i = 0; i < 6; ++i) {
            const auto& p = planes[i];
            double support = p[3], magnitude = std::abs(double(p[3]));
            for (size_t axis = 0; axis < 3; ++axis) {
                const double term = double(p[axis]) * (p[axis] >= 0 ? b.hi[axis] : b.lo[axis]);
                support += term;
                // Bound the rounding error of *any* contained section,
                // not just the union's positive support vertex.
                magnitude += std::abs(double(p[axis])) *
                             std::max(std::abs(double(b.lo[axis])), std::abs(double(b.hi[axis])));
            }
            const double margin = magnitude * (32 * std::numeric_limits<float>::epsilon()) + 0.001;
            // Keep near-plane and large-coordinate cancellation cases.
            if (std::isfinite(margin) && magnitude < std::numeric_limits<float>::max() &&
                support < -margin)
                return true;
        }
        return false;
    }
}
