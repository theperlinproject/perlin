#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace perlin::gpu {
    struct OcclusionScene {
        std::array<float, 16> clip{};
        std::array<float, 3> camera{};
        uint64_t meshEpoch = 0, caveEpoch = 0;
        uint32_t width = 0, height = 0;
        int radius = 0;
        bool faces = false, cave = false;
        bool operator==(const OcclusionScene&) const = default;
    };
    struct OcclusionSample {
        uint64_t generation = 0;
        uint32_t index = 0;
        explicit operator bool() const {
            return generation != 0;
        }
    };
    struct OcclusionTiming {
        OcclusionSample sample{};
        double ms = -1;
    };

    // Compare paired on/off blocks only while the camera, mesh and extent
    // are stable. Warmup frames are not measured, and late readbacks are
    // accepted only for their original trial. No GPU waits are introduced.
    class OcclusionTuner {
    public:
        void Reset() {
            ++generation;
            if (!generation)
                ++generation;
            valid = false;
            age = 0;
            step = 0;
            received = 0;
            decided = false;
            times.fill(0);
            sample = {};
        }
        bool Select(const OcclusionScene& next, bool eligible, bool baseline) {
            sample = {};
            if (!eligible) {
                if (valid)
                    Reset();
                return baseline;
            }
            if (!valid || next != scene || heuristic != baseline || age >= 600) {
                Reset();
                scene = next;
                valid = true;
                heuristic = baseline;
                choice = baseline;
            }
            ++age;
            if (decided)
                return choice;
            if (age <= 12)
                return baseline;
            if (step < 16) {
                const uint32_t n = step++;
                // ABBA (two warmup, two measured frames per block).
                if (n % 4 >= 2)
                    sample = {generation, (n / 4) * 2 + n % 4 - 2};
                return (n / 4 == 0 || n / 4 == 3) ? baseline : !baseline;
            }
            // Keep baseline while readbacks are pending; abandon missing samples.
            if (age > 80)
                decided = true;
            return choice;
        }
        OcclusionSample Sample() const {
            return sample;
        }
        // True while a comparison is switching occlusion on and off.
        bool Busy() const {
            return valid && !decided && age > 12;
        }
        void Observe(OcclusionTiming timing) {
            const auto id = timing.sample;
            if (!valid || decided || id.generation != generation || id.index >= times.size() ||
                !std::isfinite(timing.ms) || timing.ms <= 0 || (received & (1u << id.index)))
                return;
            times[id.index] = timing.ms;
            received |= 1u << id.index;
            if (received != 0xffu)
                return;
            const double a0 = (times[0] + times[1]) / 2;
            const double b0 = (times[2] + times[3]) / 2;
            const double b1 = (times[4] + times[5]) / 2;
            const double a1 = (times[6] + times[7]) / 2;
            const double a = (a0 + a1) / 2, b = (b0 + b1) / 2;
            // Do not switch for noise or a single anomalous measurement.
            if (b0 < a0 && b1 < a1 && a - b >= std::max(0.15, a * 0.1))
                choice = !heuristic;
            decided = true;
        }

    private:
        OcclusionScene scene{};
        std::array<double, 8> times{};
        uint64_t generation = 0;
        uint32_t age = 0, step = 0, received = 0;
        bool valid = false, decided = false, heuristic = false, choice = false;
        OcclusionSample sample{};
    };
}
