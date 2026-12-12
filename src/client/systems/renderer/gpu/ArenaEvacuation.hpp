#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    struct ArenaAllocation {
        uint32_t offset, count;
    };
    struct ArenaMove {
        size_t page;
        uint32_t from, to, count;
    };

    // Reserve every destination before recording any GPU copy. A failed fit
    // restores all free ranges, leaving the original live page untouched.
    // Candidates must exclude the source, empty pages and incompatible layouts.
    template <class Fit, class Reserve, class Release>
    bool PlanArenaEvacuation(std::span<const ArenaAllocation> allocations, std::span<const size_t> candidates,
                             uint32_t vertexLimit, std::vector<ArenaMove>& moves, Fit fit, Reserve reserve,
                             Release release) {
        moves.clear();
        for (const auto& allocation : allocations) {
            if (!allocation.count || ((allocation.count | allocation.offset) & 3u))
                break;
            size_t best = size_t(-1);
            uint32_t bestSize = UINT32_MAX;
            for (size_t page : candidates) {
                const uint32_t size = fit(page, allocation.count);
                if (size >= allocation.count && (best == size_t(-1) || size < bestSize)) {
                    best = page;
                    bestSize = size;
                }
            }
            uint32_t to = 0;
            if (best == size_t(-1) || !reserve(best, allocation.count, to))
                break;
            moves.push_back({best, allocation.offset, to, allocation.count});
            if ((to & 3u) || to > vertexLimit || allocation.count > vertexLimit - to)
                break;
        }
        const bool complete = moves.size() == allocations.size() &&
                              (moves.empty() || (moves.back().to <= vertexLimit && !(moves.back().to & 3u) &&
                                                 moves.back().count <= vertexLimit - moves.back().to));
        if (complete)
            return true;
        for (const auto& move : moves)
            release(move.page, move.to, move.count);
        moves.clear();
        return false;
    }

    constexpr uint32_t RelocatedIndex(uint32_t index, uint32_t from, uint32_t to) {
        return index - from / 4 * 6 + to / 4 * 6;
    }
}
