#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    // Same first-arrival, direction-constrained flood as the mesh store's
    // original FIFO. Reject invalid/duplicate entries on enqueue, not on
    // dequeue, and retain only the two active breadth-first frontiers.
    class CaveTraversal {
        struct Move {
            int x, z, s;
            uint8_t entry, dirs;
        };
        static constexpr uint16_t ConnectionBit(int a, int b) {
            if (a == b)
                return 0;
            if (a > b)
                std::swap(a, b);
            return static_cast<uint16_t>(1u << (a * (11 - a) / 2 + b - a - 1));
        }
        static uint32_t Exits(uint16_t conn, int entry) {
            if ((conn & 0x7fffu) == 0x7fffu)
                return 63u & ~(1u << entry);
            uint32_t mask = 0;
            for (int d = 0; d < 6; ++d)
                if (conn & ConnectionBit(entry, d))
                    mask |= 1u << d;
            return mask;
        }
        std::vector<uint8_t> entered;
        std::vector<uint32_t> reached;
        std::vector<Move> frontier, next;

    public:
        // Coordinates are local to the grid. A missing section is open, as
        // before; callers supply its 15-bit connectivity in that case.
        template <class Connectivity>
        std::span<const uint32_t> Walk(int w, int d, int h, int sx, int sz, int ss,
                                       Connectivity&& connectivity) {
            const size_t columns = size_t(w) * d;
            entered.assign(columns * h, 0);
            reached.assign(columns, 0);
            frontier.clear();
            next.clear();
            const auto column = [w](int x, int z) {
                return size_t(z) * w + x;
            };
            constexpr int dx[6] = {0, 0, 0, 0, -1, 1};
            constexpr int dz[6] = {0, 0, -1, 1, 0, 0};
            constexpr int ds[6] = {-1, 1, 0, 0, 0, 0};
            const auto enqueue = [&](std::vector<Move>& queue, int x, int z, int s, int dir, uint8_t dirs) {
                x += dx[dir];
                z += dz[dir];
                s += ds[dir];
                if (static_cast<unsigned>(x) >= static_cast<unsigned>(w) ||
                    static_cast<unsigned>(z) >= static_cast<unsigned>(d) ||
                    static_cast<unsigned>(s) >= static_cast<unsigned>(h))
                    return;
                const size_t col = column(x, z);
                uint8_t& done = entered[col * h + s];
                const int entry = dir ^ 1;
                if (done & (1u << entry))
                    return;
                done |= static_cast<uint8_t>(1u << entry);
                reached[col] |= 1u << s;
                queue.push_back({x, z, s, static_cast<uint8_t>(entry), dirs});
            };
            reached[column(sx, sz)] |= 1u << ss;
            for (int dir = 0; dir < 6; ++dir)
                enqueue(frontier, sx, sz, ss, dir, static_cast<uint8_t>(1u << dir));
            while (!frontier.empty()) {
                for (const Move& m : frontier) {
                    // Swap even/odd direction bits to obtain forbidden reversals.
                    const uint32_t reverse = ((m.dirs & 0x15u) << 1) | ((m.dirs & 0x2au) >> 1);
                    uint32_t exits = Exits(connectivity(column(m.x, m.z), m.s), m.entry) & ~reverse;
                    while (exits) {
                        const int dir = std::countr_zero(exits);
                        exits &= exits - 1;
                        enqueue(next, m.x, m.z, m.s, dir, static_cast<uint8_t>(m.dirs | (1u << dir)));
                    }
                }
                frontier.clear();
                frontier.swap(next);
            }
            for (int z = std::max(0, sz - 1); z <= std::min(d - 1, sz + 1); ++z)
                for (int x = std::max(0, sx - 1); x <= std::min(w - 1, sx + 1); ++x)
                    for (int s = std::max(0, ss - 1); s <= std::min(h - 1, ss + 1); ++s)
                        reached[column(x, z)] |= 1u << s;
            return reached;
        }
        size_t ScratchBytes() const noexcept {
            return entered.capacity() + reached.capacity() * sizeof(uint32_t) +
                   (frontier.capacity() + next.capacity()) * sizeof(Move);
        }
    };
}
