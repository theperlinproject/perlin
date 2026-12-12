#pragma once

#include <cstddef>
#include <span>

namespace perlin::gpu {
    // Only skip a chain of no-op passes if it exposes a real compatible pass.
    // The caller excludes copies, clears, HUD hooks and depth-reuse markers.
    template <class Pass, class Skippable, class Compatible>
    size_t FindFusionAfterEmpty(std::span<const Pass> passes, size_t first, Skippable skippable,
                                Compatible compatible) {
        size_t next = first;
        while (next < passes.size() && skippable(passes[next]))
            ++next;
        if (next != first && next < passes.size() && compatible(passes[next]))
            return next;
        return first;
    }
}
