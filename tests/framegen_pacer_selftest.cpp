#include "client/systems/renderer/FrameGenPacer.hpp"
#include "client/systems/renderer/gpu/FrameGenQuality.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

using namespace perlin;
using Clock = FrameGenPacer::Clock;
using namespace std::chrono_literals;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }
}

int main() {
    using P = FrameGenPacer;
    Check(P::BudgetTotal(2, 2.5, 0.9, 0) == 2, "400 FPS can afford a 0.9ms synthesis");
    Check(P::BudgetTotal(4, 2.5, 0.4, 0) == 4, "400 FPS can afford three inexpensive syntheses");
    Check(P::BudgetTotal(2, 2.5, 2.5, 0) == 1, "no synthesis when it costs a real frame");
    Check(P::BudgetTotal(2, 1.25, 0.4, 0) == 2, "800 FPS can afford lightweight synthesis");
    Check(P::BudgetTotal(4, 5.0, 0.2, 144) == 1, "skip when real frames fill VSync display");
    Check(P::BudgetTotal(4, 16.7, 0.7, 144) == 3, "fill 144 Hz from 60 real FPS");
    Check(P::BudgetTotal(4, 16.7, 0.7, 0) == 4, "unlimited mode permits 4x");
    Check(P::BudgetTotal(4, 16.7, 3.0, 0) == 2, "moderate cost permits 2x");
    Check(P::BudgetTotal(4, 16.7, 8.0, 0) == 1, "reject expensive synthesis");
    Check(P::BudgetTotal(4, 70.0, 0.2, 0) == 1, "reject very low real FPS");
    Check(P::BudgetTotal(4, 50.0, 2.0, 0) == 3, "allow generation on slower GPUs");
    Check(P::BudgetTotal(4, 16.7, 0.7, 60) == 1, "VSync display is already filled");
    Check(P::BudgetTotal(4, 5.0, 0.7, 144, 60) == 3, "real cap idle time is available for generation");
    Check(P::BudgetTotal(4, 5.0, 2.0, 0, 60) == 4, "capped idle time funds expensive generation");
    Check(P::BudgetTotal(4, std::numeric_limits<double>::quiet_NaN(), 0.7, 144) == 1,
          "nonfinite timing rejected");
    for (int multiplier = 2; multiplier <= 4; ++multiplier) {
        P p;
        Check(p.RecommendTotal(multiplier, 0) == 1, "warmup uses real frames only");
        for (int i = 0; i < 4; ++i)
            p.RealFrame(Clock::now(), 1, 20);
        const int chosen = p.RecommendTotal(multiplier, 0);
        Check(chosen == multiplier, "unlimited recommendation preserves multiplier");
        const auto now = Clock::now();
        p.RealFrame(now, chosen, 20);
        int calls = 0;
        const int shown = p.Pump(now, [&](int i, int total, double phase) {
            ++calls;
            Check(i == calls && total == multiplier && phase == double(i) / multiplier,
                  "uncapped generation preserves index and distinct phase");
            return true;
        });
        Check(shown == multiplier - 1 && calls == shown && p.GeneratedShown() == uint64_t(shown),
              "all affordable generated presents counted exactly once");
        Check(p.Pump(now,
                     [&](int, int, double) {
                         ++calls;
                         return true;
                     }) == 0,
              "no stale generation after cycle");
    }
    {
        P p;
        p.RealFrame(Clock::now(), 3, 20);
        const int shown = p.Pump(Clock::now(), [](int, int, double) {
            return false;
        });
        Check(shown == 0 && p.GeneratedShown() == 0 && p.RefusedPresents() == 1,
              "refused present is never counted");
        p.RealFrame(Clock::now(), 1, 20);
        Check(p.Pump(Clock::now() + 100ms,
                     [](int, int, double) {
                         return true;
                     }) == 0,
              "disabled generation never sleeps or presents");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i)
            p.RealFrame(Clock::now(), 1, 20);
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 4, 20);
        std::vector<double> phases;
        std::vector<int> indices;
        const int shown = p.Pump(anchor + 100ms, [&](int index, int total, double phase) {
            Check(total == 4, "idle-window multiplier preserved");
            phases.push_back(phase);
            indices.push_back(index);
            return true;
        });
        Check(shown == 3 && indices == std::vector<int>({1, 2, 3}), "spaced idle slots in order");
        Check(phases == std::vector<double>({0.25, 0.5, 0.75}), "distinct extrapolation phases");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i)
            p.RealFrame(Clock::now(), 1, 16.7);
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 4, 16.7);
        Check(p.Pump(anchor,
                     [](int, int, double) {
                         std::this_thread::sleep_for(8ms);
                         return true;
                     }) == 1,
              "blocking backend stops further synthesis");
        Check(p.RecommendTotal(4, 0) == 1, "blocking backend enters cooldown");
        for (int i = 0; i < 12; ++i)
            p.RealFrame(Clock::now(), 1, 16.7);
        Check(p.RecommendTotal(4, 0) >= 2, "retry after cooldown");
    }
    {
        P p;
        for (int i = 0; i < 4; ++i)
            p.RealFrame(Clock::now(), 1, 16.7);
        p.ObserveGeneratedGpuMs(4.0);
        Check(p.RecommendTotal(4, 0) == 2, "GPU cost reduces multiplier rather than disabling it");
        p.ObserveGeneratedGpuMs(12.0);
        Check(p.RecommendTotal(4, 0) == 1, "excessive GPU cost suppresses generation");
        for (int i = 0; i < 26; ++i)
            p.RealFrame(Clock::now(), 1, 16.7);
        Check(p.RecommendTotal(4, 0) == 2, "stale GPU cost allows periodic probe");
        Check(p.RecommendTotal(4, 60) == 1, "probe cannot override refresh ceiling");
    }
    {
        P p;
        const auto anchor = Clock::now();
        p.RealFrame(anchor, 2, 16.7);
        int calls = 0;
        Check(p.Pump(
                  anchor,
                  [](int, int, double) {
                      return true;
                  },
                  [&] {
                      ++calls;
                      return false;
                  }) == 0 &&
                  calls == 1 && p.BusySkips() == 1,
              "uncapped busy GPU never waits or presents");
        const auto capped = Clock::now();
        p.RealFrame(capped, 2, 16.7);
        calls = 0;
        Check(p.Pump(
                  capped + 30ms,
                  [](int, int, double) {
                      return true;
                  },
                  [&] {
                      return ++calls >= 2;
                  }) == 1,
              "temporarily busy capped GPU retries within existing idle time");
    }
    Check(gpu::FrameGenSearchRadius(.0025) == 8.0f, "short high-FPS motion search");
    Check(gpu::FrameGenSearchRadius(.008) == 16.0f, "medium motion search");
    Check(gpu::FrameGenSearchRadius(.016) == 24.0f, "full motion search");
    static_assert(gpu::FrameGenFlowTile(1920, 1080, true) == 8);
    static_assert(gpu::FrameGenFlowTile(1920, 1080, false) == 4);
    static_assert(gpu::FrameGenFlowTile(7680, 4320, true) == 12);
    using gpu::FrameGenMotionUsable;
    Check(FrameGenMotionUsable(.015, .12, 0), "ordinary motion usable");
    Check(!FrameGenMotionUsable(0, 0, 0), "don't count a static duplicate as synthesis");
    Check(!FrameGenMotionUsable(.5, .01, 0), "reject abrupt turn");
    Check(!FrameGenMotionUsable(.01, 2, 0), "reject teleport");
    Check(!FrameGenMotionUsable(.01, .01, .05), "reject discontinuous FOV");
    Check(!FrameGenMotionUsable(0, std::numeric_limits<double>::infinity(), 0), "reject invalid motion");
    using gpu::FrameGenConsecutive;
    Check(FrameGenConsecutive(5.0, 5.0, 5.016), "history captured from immediately preceding real frame");
    Check(!FrameGenConsecutive(0.0, 5.0, 5.016), "no uninitialized history");
    Check(!FrameGenConsecutive(4.9, 5.0, 5.016), "skip history after a missing frame");
    Check(!FrameGenConsecutive(5.0, 5.0, 5.1), "skip history after a long stall");
    Check(!FrameGenConsecutive(5.0, 5.0, 4.99), "reject time discontinuity");
    std::printf("%s\n", failures ? "framegen pacer selftest FAILED" : "framegen pacer selftest ok");
    return failures ? 1 : 0;
}
