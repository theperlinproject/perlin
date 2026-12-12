#pragma once
#include <cmath>
#include <cstdint>

namespace perlin::gpu {
    constexpr uint32_t FrameGenFlowTile(uint32_t w, uint32_t h, bool sharedMemory) {
        const uint64_t pixels = static_cast<uint64_t>(w) * h;
        // 1080p UMA: ~32k search pixels rather than 2M. Cap the field
        // resolution at high output resolutions to keep GPU work bounded.
        return sharedMemory ? (pixels > 3840ull * 2160 ? 12u : 8u)
                            : (pixels > 3840ull * 2160   ? 8u
                               : pixels > 1920ull * 1080 ? 6u
                                                         : 4u);
    }

    // Short real-frame intervals need a smaller motion-search footprint.
    // Keep the complete search for slower frames and rapid scene changes.
    inline float FrameGenSearchRadius(double seconds) {
        if (!std::isfinite(seconds) || seconds <= 0.0)
            return 24.0f;
        return seconds < 0.005 ? 8.0f : seconds < 0.010 ? 16.0f : 24.0f;
    }

    // Temporal reconstruction has limited motion and visibility information.
    // Prefer real frames on camera or history discontinuities.
    inline bool FrameGenMotionContinuous(double angleRadians, double blocks, double projectionChange) {
        return std::isfinite(angleRadians) && std::isfinite(blocks) && std::isfinite(projectionChange) &&
               angleRadians >= 0.0 && blocks >= 0.0 && projectionChange >= 0.0 && angleRadians <= 0.21 &&
               blocks <= 0.85 && projectionChange <= 0.012;
    }
    inline bool FrameGenMotionUsable(double angleRadians, double blocks, double projectionChange) {
        return FrameGenMotionContinuous(angleRadians, blocks, projectionChange) &&
               (angleRadians >= 0.00008 || blocks >= 0.0002);
    }
    inline bool FrameGenConsecutive(double captured, double previous, double current) {
        return captured > 0.0 && captured == previous && std::isfinite(current) && current > previous &&
               current - previous <= 0.08;
    }
}
