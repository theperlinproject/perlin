#pragma once

#include <cstdint>

namespace perlin::gpu {
    struct SurfaceExtent {
        uint32_t width = 0, height = 0;
        constexpr bool Valid() const {
            return width != 0 && height != 0;
        }
        constexpr bool operator==(const SurfaceExtent&) const = default;
    };

    // Window requests and actual surface extents are deliberately separate: a surface can clamp
    // a resize, and a failed resize must never be cached as though it succeeded.
    class SurfaceResizeState {
    public:
        enum class Action { Suspend, Keep, Resize, Recreate };

        Action Plan(SurfaceExtent desired, bool drawable, bool hasChain, bool nativeChanged,
                    bool recreateAfterSuspend) {
            if (!drawable || !desired.Valid()) {
                suspended = true;
                return Action::Suspend;
            }
            if (suspended && recreateAfterSuspend)
                recreate = true;
            suspended = false;
            if (nativeChanged || !hasChain || recreate)
                return Action::Recreate;
            return !accepted.Valid() || accepted != desired ? Action::Resize : Action::Keep;
        }

        void Complete(SurfaceExtent desired, bool success) {
            if (success && desired.Valid()) {
                accepted = desired;
                recreate = false;
            } else {
                recreate = true;
            }
        }

        void RequireRecreate() {
            recreate = true;
        }

        void Acquired(bool success, bool promptRecovery) {
            if (success) {
                failures = 0;
                return;
            }
            if (failures != UINT32_MAX)
                ++failures;
            // Recover promptly from out-of-date Vulkan/WebGPU surfaces; if failure persists, back off.
            if (promptRecovery ? (failures == 1 || failures % 8 == 0)
                               : (failures == 45 || failures == 360 || failures % 3000 == 0))
                recreate = true;
        }

        bool ReadyFor(SurfaceExtent desired) const {
            return !suspended && !recreate && desired.Valid() && accepted == desired;
        }
        uint32_t Failures() const {
            return failures;
        }

    private:
        SurfaceExtent accepted{};
        bool suspended = false, recreate = false;
        uint32_t failures = 0;
    };

    constexpr bool SurfaceFrameMatches(SurfaceExtent planned, SurfaceExtent acquired, bool depthValid,
                                       bool sameFormat) {
        return depthValid && sameFormat && planned.Valid() && planned == acquired;
    }
}
