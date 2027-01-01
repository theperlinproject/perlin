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
        uint64_t work = 0;
        uint32_t width = 0, height = 0;
        int radius = 0;
        bool faces = false, cave = false, adaptive = false;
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
            CancelTrial();
            learned = {};
            clock = retryAt = 0;
        }
        void CancelTrial() {
            if (valid && !decided && step)
                retryAt = clock + 120;
            ++generation;
            if (!generation)
                ++generation;
            valid = false;
            age = 0;
            step = 0;
            received = issued = 0;
            decided = false;
            times.fill(0);
            sample = {};
        }
        bool Select(const OcclusionScene& next, bool eligible, bool baseline) {
            ++clock;
            sample = {};
            undecided = false;
            if (!eligible) {
                if (valid)
                    CancelTrial();
                return baseline;
            }
            // Completed timings survive camera movement and mesh updates. Exact
            // scene equality is required only while taking new measurements.
            for (const auto& entry : learned) {
                if (entry.valid && clock - entry.when < entry.ttl && entry.baseline == baseline &&
                    SimilarWork(entry.scene, next)) {
                    if (valid)
                        CancelTrial();
                    return entry.choice;
                }
            }
            if (!valid || next != scene || heuristic != baseline || age >= 600) {
                CancelTrial();
                scene = next;
                valid = true;
                heuristic = baseline;
                choice = baseline;
            }
            ++age;
            if (decided)
                return choice;
            undecided = true;
            if (clock < retryAt) {
                age = std::min(age, 12u);
                return baseline;
            }
            if (age <= 12)
                return baseline;
            if (step < 16) {
                const uint32_t n = step++;
                // ABBA (two warmup, two measured frames per block).
                if (n % 4 >= 2) {
                    sample = {generation, (n / 4) * 2 + n % 4 - 2};
                    issued |= 1u << sample.index;
                }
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
        // True as long as the last scene waits for a comparison or has one running.
        bool Undecided() const {
            return undecided;
        }
        // True while a comparison is switching occlusion on and off.
        bool Busy() const {
            return valid && !decided && age > 12 && clock >= retryAt;
        }
        void Observe(OcclusionTiming timing) {
            const auto id = timing.sample;
            if (!valid || decided || id.generation != generation || id.index >= times.size() ||
                !std::isfinite(timing.ms) || timing.ms <= 0 || !(issued & (1u << id.index)) ||
                (received & (1u << id.index)))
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
            const bool alternateWins = b0 < a0 && b1 < a1 && a - b >= std::max(0.15, a * 0.1);
            const bool baselineWins = a0 < b0 && a1 < b1 && b - a >= std::max(0.15, b * 0.1);
            if (alternateWins)
                choice = !heuristic;
            decided = true;
            auto* slot = &learned.front();
            for (auto& entry : learned) {
                if (entry.valid && entry.baseline == heuristic && SimilarWork(entry.scene, scene)) {
                    slot = &entry;
                    break;
                }
                if (!entry.valid || (slot->valid && entry.when < slot->when))
                    slot = &entry;
            }
            // Even near ties merit a short cooldown: trying again immediately
            // is more expensive than retaining the heuristic.
            *slot = {scene, clock, (alternateWins || baselineWins) ? 7200u : 1800u, heuristic, choice, true};
        }

    private:
        static bool SimilarWork(const OcclusionScene& a, const OcclusionScene& b) {
            const auto lo = std::min(a.work, b.work), hi = std::max(a.work, b.work);
            return a.width == b.width && a.height == b.height && a.radius == b.radius && a.faces == b.faces &&
                   a.cave == b.cave && a.adaptive == b.adaptive && hi - lo <= lo / 3;
        }
        struct Learned {
            OcclusionScene scene{};
            uint64_t when = 0;
            uint32_t ttl = 0;
            bool baseline = false, choice = false, valid = false;
        };
        std::array<Learned, 8> learned{};
        uint64_t clock = 0, retryAt = 0;
        OcclusionScene scene{};
        std::array<double, 8> times{};
        uint64_t generation = 0;
        uint32_t age = 0, step = 0, received = 0, issued = 0;
        bool valid = false, decided = false, heuristic = false, choice = false, undecided = false;
        OcclusionSample sample{};
    };
}
