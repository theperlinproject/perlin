#include "client/systems/renderer/gpu/SurfaceResizeState.hpp"

#include <cstdio>
#include <cstdint>

using namespace perlin::gpu;
using Action = SurfaceResizeState::Action;

namespace {
    int failed = 0;
    void Check(bool ok, const char* why) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", why);
            ++failed;
        }
    }
}

int main() {
    SurfaceResizeState state;
    const SurfaceExtent original{1280, 720}, wide{1920, 1080};
    Check(state.Plan(original, true, false, false, true) == Action::Recreate, "initial missing chain");
    state.Complete(original, true);
    Check(state.ReadyFor(original), "initial chain ready");
    Check(state.Plan(original, true, true, false, true) == Action::Keep, "unchanged window does not resize");
    Check(state.Plan(wide, true, true, false, true) == Action::Resize, "live resize");
    state.Complete(wide, false);
    Check(!state.ReadyFor(wide), "failed resize must not commit size");
    Check(state.Plan(wide, true, true, false, true) == Action::Recreate, "retry failed resize at boundary");
    state.Complete(wide, false);
    Check(state.Plan(wide, true, false, false, true) == Action::Recreate,
          "failed recreation remains pending");
    state.Complete(wide, true);
    Check(state.ReadyFor(wide), "successful retry ready");
    Check(state.Plan({0, 0}, false, true, false, true) == Action::Suspend, "minimize zero extent");
    Check(!state.ReadyFor(wide), "no generated frame while minimized");
    Check(state.Plan(wide, false, true, false, true) == Action::Suspend, "minimize with stale positive size");
    Check(state.Plan(wide, true, true, false, true) == Action::Recreate,
          "restore same size recreates Vulkan chain");
    state.Complete(wide, true);
    Check(state.Plan(wide, true, true, true, true) == Action::Recreate, "native window replacement");
    state.Complete(wide, true);
    state.Acquired(false, true);
    Check(!state.ReadyFor(wide), "out of date Vulkan image invalidates present");
    Check(state.Plan(wide, true, true, false, true) == Action::Recreate,
          "recover at next frame, not inside failed frame");
    state.Complete(wide, true);
    for (int n = 2; n <= 8; ++n) {
        state.Acquired(false, true);
        Check(state.Plan(wide, true, true, false, true) == (n == 8 ? Action::Recreate : Action::Keep),
              "bounded acquire retry frequency");
    }
    state.Complete(wide, true);
    state.Acquired(true, true);
    Check(state.Failures() == 0 && state.ReadyFor(wide), "good acquisition resets failure count");
    state.RequireRecreate();
    Check(state.Plan(wide, true, true, false, true) == Action::Recreate, "deferred present mode change");
    state.Complete(wide, true);
    for (uint32_t i = 1; i <= 10000; ++i) {
        const SurfaceExtent e{640 + i % 1600, 360 + i % 900};
        Check(state.Plan(e, true, true, false, true) == Action::Resize, "rapid resize request");
        const bool success = (i % 19 != 0);
        state.Complete(e, success);
        if (!success) {
            Check(state.Plan(e, true, true, false, true) == Action::Recreate, "rapid resize recovery");
            state.Complete(e, true);
        }
        Check(state.ReadyFor(e), "rapid resize commits new request");
        Check(state.Plan(e, true, true, false, true) == Action::Keep,
              "no repeated resize for unchanged request");
    }
    Check(SurfaceFrameMatches(original, original, true, true), "matching image and depth");
    Check(!SurfaceFrameMatches(original, wide, true, true), "late acquired extent mismatch rejected");
    Check(!SurfaceFrameMatches(wide, wide, false, true), "missing depth attachment rejected");
    Check(!SurfaceFrameMatches(wide, wide, true, false), "format mismatch rejected");
    Check(!SurfaceFrameMatches({0, 0}, {0, 0}, true, true), "zero-sized frame rejected");
    SurfaceResizeState other;
    other.Complete(wide, true);
    Check(other.Plan(wide, false, true, false, false) == Action::Suspend, "other backend minimized");
    Check(other.Plan(wide, true, true, false, false) == Action::Keep,
          "other backend resumes without unnecessary recreation");
    if (failed)
        return 1;
    std::puts("surface_resize_selftest ok (10000 rapid resize cycles)");
    return 0;
}
