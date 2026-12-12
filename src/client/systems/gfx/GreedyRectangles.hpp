#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <algorithm>

namespace perlin::mesh {
    struct Rectangle {
        uint16_t cell;
        uint8_t width, height;
    };
    struct RectanglePlan {
        std::array<Rectangle, 256> rectangles{};
        unsigned count = 0;
    };
    // Both plans cover exactly the same cells. Rectangles that overlap in
    // either plan must be selected together, but independent islands can use
    // different orientations. This never introduces a new shading predicate.
    inline RectanglePlan CombineRectanglePlans(const RectanglePlan& a, const RectanglePlan& b) {
        const RectanglePlan& fallback = a.count <= b.count ? a : b;
        if (a.count < 3 || b.count < 3)
            return fallback;
        // Identical rectangles cannot overlap any other rectangle in either
        // partition. Exclude them before building the overlap graph.
        std::array<uint16_t, 256> shapes{};
        const auto shape = [](Rectangle r) {
            return static_cast<uint16_t>(r.width | (unsigned(r.height) << 8));
        };
        for (unsigned i = 0; i < a.count; ++i)
            shapes[a.rectangles[i].cell] = shape(a.rectangles[i]);
        std::array<uint8_t, 256> shared{};
        unsigned same = 0;
        for (unsigned i = 0; i < b.count; ++i) {
            const auto r = b.rectangles[i];
            if (shapes[r.cell] == shape(r)) {
                shared[r.cell] = 1;
                ++same;
            }
        }
        if (std::min(a.count, b.count) - same < 2)
            return fallback;
        std::array<uint16_t, 256> owner;
        std::array<uint16_t, 512> parent;
        for (unsigned i = 0; i < a.count + b.count; ++i)
            parent[i] = static_cast<uint16_t>(i);
        const auto root = [&](uint16_t i) {
            while (parent[i] != i) {
                parent[i] = parent[parent[i]];
                i = parent[i];
            }
            return i;
        };
        for (unsigned i = 0; i < a.count; ++i) {
            const auto r = a.rectangles[i];
            if (shared[r.cell])
                continue;
            for (int y = 0; y < r.height; ++y)
                std::fill_n(owner.begin() + r.cell + y * 16, r.width, static_cast<uint16_t>(i));
        }
        for (unsigned i = 0; i < b.count; ++i) {
            const auto r = b.rectangles[i];
            if (shared[r.cell])
                continue;
            const auto index = static_cast<uint16_t>(a.count + i);
            const uint16_t first = index;
            for (int y = 0; y < r.height; ++y) {
                const auto* row = owner.data() + r.cell + y * 16;
                uint16_t last = 0xffffu;
                for (int x = 0; x < r.width; ++x) {
                    if (row[x] == last)
                        continue;
                    last = row[x];
                    const auto second = root(last);
                    // first stays a root throughout this rectangle's scan.
                    parent[second] = first;
                }
            }
        }
        std::array<uint16_t, 512> countA{}, countB{};
        for (unsigned i = 0; i < a.count; ++i)
            if (!shared[a.rectangles[i].cell])
                ++countA[root(static_cast<uint16_t>(i))];
        for (unsigned i = 0; i < b.count; ++i)
            if (!shared[b.rectangles[i].cell])
                ++countB[root(static_cast<uint16_t>(a.count + i))];
        unsigned count = same;
        for (unsigned i = 0; i < a.count + b.count; ++i)
            count += std::min(countA[i], countB[i]);
        if (count >= fallback.count)
            return fallback;
        RectanglePlan combined;
        for (unsigned i = 0; i < a.count; ++i) {
            const auto r = root(static_cast<uint16_t>(i));
            if (shared[a.rectangles[i].cell] || countA[r] <= countB[r])
                combined.rectangles[combined.count++] = a.rectangles[i];
        }
        for (unsigned i = 0; i < b.count; ++i) {
            const auto r = root(static_cast<uint16_t>(a.count + i));
            if (!shared[b.rectangles[i].cell] && countB[r] < countA[r])
                combined.rectangles[combined.count++] = b.rectangles[i];
        }
        return combined;
    }

    // Each cell has a unique face. The predicate checks material and exact
    // affine shading continuity from the anchor. Never merge across a gap.
    template <class Matches>
    RectanglePlan GreedyRectangles(std::array<uint16_t, 16> rows, Matches matches, bool improve = true,
                                   bool combine = true) {
        const auto build = [&](std::array<uint16_t, 16> remaining, bool transpose) {
            const auto original = [](int i) {
                return (i % 16) * 16 + i / 16;
            };
            const auto match = [&](int a, int b, int dx, int dy) {
                return transpose ? matches(original(a), original(b), dy, dx) : matches(a, b, dx, dy);
            };
            RectanglePlan plan;
            for (int y = 0; y < 16; ++y)
                while (remaining[y]) {
                    const int x = std::countr_zero(static_cast<unsigned>(remaining[y]));
                    const int cell = y * 16 + x;
                    int w = 1, h = 1;
                    while (x + w < 16 && (remaining[y] & (1u << (x + w))) && match(cell, cell + w, w, 0))
                        ++w;
                    const auto mask = static_cast<uint16_t>(((1u << w) - 1u) << x);
                    for (int dy = 1; y + dy < 16; ++dy) {
                        if ((remaining[y + dy] & mask) != mask)
                            break;
                        int dx = 0;
                        while (dx < w && match(cell, cell + dy * 16 + dx, dx, dy))
                            ++dx;
                        if (dx < w)
                            break;
                        h = dy + 1;
                    }
                    for (int dy = 0; dy < h; ++dy)
                        remaining[y + dy] &= static_cast<uint16_t>(~mask);
                    plan.rectangles[plan.count++] = {static_cast<uint16_t>(transpose ? original(cell) : cell),
                                                     static_cast<uint8_t>(transpose ? h : w),
                                                     static_cast<uint8_t>(transpose ? w : h)};
                }
            return plan;
        };
        auto base = build(rows, false);
        if (!improve || base.count < 2)
            return base;
        unsigned occupied = 0;
        for (uint16_t row : rows)
            occupied += static_cast<unsigned>(std::popcount(row));
        if (base.count == occupied)
            return base;
        // Height-first scan can avoid splitting T-junctions that the
        // width-first scan encounters in a different order.
        std::array<uint16_t, 16> columns{};
        for (unsigned y = 0; y < 16; ++y) {
            unsigned row = rows[y];
            while (row) {
                const unsigned x = std::countr_zero(row);
                columns[x] |= static_cast<uint16_t>(1u << y);
                row &= row - 1;
            }
        }
        auto better = build(columns, true);
        // Combining is worthwhile only for irregular, reasonably mergeable
        // planes, not uniform rectangles or highly fragmented materials.
        if (combine && occupied >= 32 && std::min(base.count, better.count) <= 96 &&
            occupied >= std::min(base.count, better.count) * 2)
            return CombineRectanglePlans(base, better);
        return better.count < base.count ? better : base;
    }
}
