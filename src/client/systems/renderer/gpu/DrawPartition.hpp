#pragma once
#include <algorithm>
#include <cstddef>
#include <span>

namespace perlin::gpu {
    struct DrawRange {
        size_t first = 0, end = 0;
    };
    // Partition actual queued commands, not the number of GPU indirect draws.
    // Every range is nonempty, contiguous and submitted in its original order.
    inline size_t PartitionDraws(size_t draws, std::span<DrawRange> ranges, size_t minimum = 128) {
        if (!minimum || ranges.size() < 2 || draws / minimum < 2)
            return 0;
        const size_t n = std::min(ranges.size(), draws / minimum);
        size_t first = 0;
        for (size_t i = 0; i < n; ++i) {
            const size_t count = draws / n + (i < draws % n ? 1 : 0);
            ranges[i] = {first, first + count};
            first += count;
        }
        return n;
    }
}
