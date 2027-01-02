#pragma once

namespace perlin {
    // A narrow dead band keeps the camera medium stable while bobbing at the surface.
    constexpr bool BelowWaterline(float depth, bool submerged) {
        return depth > (submerged ? -0.035f : 0.035f);
    }
}
