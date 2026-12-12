#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace perlin {
    template <class Visit> void VisitDirtyNeighbors(int x, int z, Visit&& visit) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int64_t cx = int64_t(x) + dx;
            if (cx < std::numeric_limits<int>::min() || cx > std::numeric_limits<int>::max())
                continue;
            for (int dz = -1; dz <= 1; ++dz) {
                const int64_t cz = int64_t(z) + dz;
                if (cz >= std::numeric_limits<int>::min() && cz <= std::numeric_limits<int>::max())
                    visit(static_cast<int>(cx), static_cast<int>(cz));
            }
        }
    }

    // Dirty columns near the mesh demand boundary fit in a bounded grid.
    // X-major bit rows reproduce the old sorted-unique visitation order.
    class DirtyMeshColumns {
    public:
        bool Reset(int x, int z, int radius) {
            if (radius < 1 || radius > 128)
                return false;
            const int reach = radius + 3;
            firstX = int64_t(x) - reach;
            firstZ = int64_t(z) - reach;
            width = size_t(2 * reach + 1);
            words = (width + 63) / 64;
            bits.assign(width * words, 0);
            return true;
        }

        void AddNeighborhood(int x, int z) {
            VisitDirtyNeighbors(x, z, [&](int cx, int cz) {
                const int64_t a = int64_t(cx) - firstX, b = int64_t(cz) - firstZ;
                if (a < 0 || b < 0 || uint64_t(a) >= width || uint64_t(b) >= width)
                    return;
                bits[size_t(a) * words + size_t(b) / 64] |= uint64_t{1} << (size_t(b) % 64);
            });
        }

        template <class Visit> void VisitColumns(Visit&& visit) const {
            for (size_t a = 0; a < width; ++a) {
                for (size_t w = 0; w < words; ++w) {
                    uint64_t row = bits[a * words + w];
                    while (row) {
                        const size_t b = w * 64 + std::countr_zero(row);
                        visit(static_cast<int>(firstX + int64_t(a)), static_cast<int>(firstZ + int64_t(b)));
                        row &= row - 1;
                    }
                }
            }
        }

    private:
        std::vector<uint64_t> bits;
        int64_t firstX = 0, firstZ = 0;
        size_t width = 0, words = 0;
    };
}
