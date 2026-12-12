#pragma once
#include "world/level/chunk/ViewDistance.hpp"
#include <cmath>
#include <cstdint>
#include <limits>

namespace perlin {
    // Meshing has a two-column tracking margin, distinct from draw visibility.
    // Enumerate only newly admitted columns on movement or radius expansion.
    struct MeshDemandView {
        int x = 0, z = 0, radius = 0;
        bool operator==(const MeshDemandView&) const = default;
        bool Contains(int cx, int cz) const {
            return InJavaViewDistance(x, z, cx, cz, radius, 2);
        }
        bool NearBoundary(int cx, int cz) const {
            return InJavaViewDistance(x, z, cx, cz, radius, 3);
        }
        struct Row {
            int64_t first = 1, last = 0;
        };
        Row Span(int64_t row) const {
            if (radius <= 0)
                return {};
            const int64_t delta = row - z;
            const int64_t dz = std::max<int64_t>(0, (delta < 0 ? -delta : delta) - 2);
            if (dz >= radius)
                return {};
            const int64_t r2 = int64_t(radius) * radius - 1 - dz * dz;
            int64_t root = static_cast<int64_t>(std::sqrt(static_cast<double>(r2)));
            while ((root + 1) * (root + 1) <= r2)
                ++root;
            while (root * root > r2)
                --root;
            const int64_t reach = root + 2;
            return {std::max<int64_t>(std::numeric_limits<int>::min(), int64_t(x) - reach),
                    std::min<int64_t>(std::numeric_limits<int>::max(), int64_t(x) + reach)};
        }
        template <class Visit> void VisitEntering(const MeshDemandView& old, Visit&& visit) const {
            if (radius <= 0 || *this == old)
                return;
            const int64_t reach = int64_t(radius) + 1;
            const int64_t begin = std::max<int64_t>(std::numeric_limits<int>::min(), int64_t(z) - reach);
            const int64_t end = std::min<int64_t>(std::numeric_limits<int>::max(), int64_t(z) + reach);
            for (int64_t row = begin; row <= end; ++row) {
                const Row a = Span(row), b = old.Span(row);
                const auto emit = [&](int64_t first, int64_t last) {
                    for (int64_t col = first; col <= last; ++col)
                        visit(static_cast<int>(col), static_cast<int>(row));
                };
                if (b.first > b.last)
                    emit(a.first, a.last);
                else {
                    emit(a.first, std::min(a.last, b.first - 1));
                    emit(std::max(a.first, b.last + 1), a.last);
                }
            }
        }
        bool Retain(int cx, int cz) const {
            const int64_t dx = int64_t(cx) - x, dz = int64_t(cz) - z;
            const int64_t keep = std::max(2, radius) + 4;
            return dx >= -keep && dx <= keep && dz >= -keep && dz <= keep;
        }
    };
}
