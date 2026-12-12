#pragma once

#include <cstdint>

namespace perlin::gpu {
    struct StagingCopyRange {
        uint64_t source = 0, target = 0, bytes = 0;
    };

    // Inputs have already been validated against the source and staging-buffer
    // extents. Only combine exactly adjacent ranges in both address spaces.
    template <class Emit>
    void AppendStagingCopy(StagingCopyRange& pending, StagingCopyRange next, const Emit& emit) {
        if (!next.bytes)
            return;
        if (pending.bytes && next.source >= pending.source && next.target >= pending.target &&
            next.source - pending.source == pending.bytes && next.target - pending.target == pending.bytes &&
            next.bytes <= UINT64_MAX - pending.bytes) {
            pending.bytes += next.bytes;
            return;
        }
        if (pending.bytes)
            emit(pending);
        pending = next;
    }
}
