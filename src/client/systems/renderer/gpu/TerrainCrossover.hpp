#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace perlin::gpu {
    struct TerrainTimingKey {
        std::array<float, 16> projection{};
        std::array<float, 3> camera{};
        uint64_t meshEpoch = 0, caveEpoch = 0;
        uint32_t sections = 0, width = 0, height = 0;
        int radius = 0, shadowQuality = 0, shadowDistance = 0;
        bool faces = false, cave = false, occlusion = false, rgss = false;
        bool operator==(const TerrainTimingKey&) const = default;
    };
    // A measured choice is reusable only for a similar section count and
    // render configuration. Camera/mesh changes cancel an in-flight trial,
    // but need not discard every completed measurement.
    struct TerrainTimingProfile {
        uint32_t sectionBand = 0, width = 0, height = 0;
        int radius = 0, shadowQuality = 0, shadowDistance = 0;
        bool faces = false, cave = false, occlusion = false, rgss = false;
        bool operator==(const TerrainTimingProfile&) const = default;
        static TerrainTimingProfile From(const TerrainTimingKey& k) {
            return {k.sections / 64,  k.width, k.height, k.radius,    k.shadowQuality,
                    k.shadowDistance, k.faces, k.cave,   k.occlusion, k.rgss};
        }
    };
    struct TerrainTimingSample {
        uint64_t generation = 0;
        uint32_t index = 0;
        explicit operator bool() const {
            return generation != 0;
        }
    };
    struct TerrainTiming {
        TerrainTimingSample sample{};
        double cpuMs = -1, gpuMs = -1;
    };

    // Compare CPU and GPU culling on the same stationary workload. Use the
    // slower of recording and GPU timeline time as a throughput proxy, rather
    // than adding times that can overlap. Delayed measurements carry a trial ID.
    // Moving/streaming scenes reuse recent concordant measurements only
    // within the same workload band, otherwise use the default heuristic.
    class TerrainCrossover {
    public:
        static constexpr uint32_t minSections = 64, maxSections = 1024;
        void Reset() noexcept {
            InvalidateTrial();
            learned = {};
            clock = 0;
        }
        bool Select(const TerrainTimingKey& next, bool eligible, bool baselineCpu) {
            ++clock;
            sample = {};
            if (!eligible) {
                if (valid)
                    InvalidateTrial();
                return baselineCpu;
            }
            const auto profile = TerrainTimingProfile::From(next);
            // Expiry is measured in selection calls, including moving scenes.
            // No allocation or on-disk driver-specific tuning data is needed.
            for (const auto& entry : learned) {
                if (entry.valid && clock - entry.when < 900 && entry.profile == profile) {
                    if (valid)
                        InvalidateTrial();
                    choice = entry.cpu;
                    return choice;
                }
            }
            if (!valid || key != next || age >= 900) {
                InvalidateTrial();
                key = next;
                valid = true;
                baseline = choice = baselineCpu;
            }
            ++age;
            if (decided)
                return choice;
            if (age <= 12)
                return baseline;
            // ABBA: each six-frame block has four warmup frames and two samples.
            // GPU mode may need to rebuild records after CPU mode.
            if (step < 24) {
                const uint32_t n = step++;
                if (n % 6 >= 4) {
                    sample = {generation, (n / 6) * 2 + n % 6 - 4};
                    issued |= 1u << sample.index;
                }
                return (n / 6 == 0 || n / 6 == 3) ? baseline : !baseline;
            }
            if (age > 100)
                decided = true;
            return choice;
        }
        TerrainTimingSample Sample() const noexcept {
            return sample;
        }
        bool TrialActive() const noexcept {
            return valid && !decided && age > 12;
        }
        bool ChoiceCpu() const noexcept {
            return choice;
        }
        uint32_t Sections() const noexcept {
            return key.sections;
        }
        double BaselineMs() const noexcept {
            return baselineMs;
        }
        double AlternateMs() const noexcept {
            return alternateMs;
        }
        // Returns true exactly when all measurements have been accepted.
        bool Observe(const TerrainTiming& t) {
            if (!valid || decided || t.sample.generation != generation || t.sample.index >= timings.size() ||
                !std::isfinite(t.cpuMs) || !std::isfinite(t.gpuMs) || t.cpuMs < 0 || t.gpuMs <= 0 ||
                !(issued & (1u << t.sample.index)) || (received & (1u << t.sample.index)))
                return false;
            timings[t.sample.index] = std::max(t.cpuMs, t.gpuMs);
            received |= 1u << t.sample.index;
            if (received != 0xffu)
                return false;
            const double a0 = (timings[0] + timings[1]) * 0.5, a1 = (timings[6] + timings[7]) * 0.5;
            const double b0 = (timings[2] + timings[3]) * 0.5, b1 = (timings[4] + timings[5]) * 0.5;
            baselineMs = (a0 + a1) * 0.5;
            alternateMs = (b0 + b1) * 0.5;
            const bool alternateWins =
                b0 < a0 && b1 < a1 && baselineMs - alternateMs >= std::max(0.1, baselineMs * 0.1);
            const bool baselineWins =
                a0 < b0 && a1 < b1 && alternateMs - baselineMs >= std::max(0.1, alternateMs * 0.1);
            if (alternateWins)
                choice = !baseline;
            decided = true;
            // Near ties and noisy trials remain local; do not propagate them.
            if (alternateWins || baselineWins) {
                auto* slot = &learned.front();
                const auto profile = TerrainTimingProfile::From(key);
                for (auto& entry : learned) {
                    if (entry.valid && entry.profile == profile) {
                        slot = &entry;
                        break;
                    }
                    if (!entry.valid || (slot->valid && entry.when < slot->when))
                        slot = &entry;
                }
                *slot = {profile, clock, choice, true};
            }
            return true;
        }

    private:
        void InvalidateTrial() noexcept {
            if (++generation == 0)
                ++generation;
            age = step = received = issued = 0;
            valid = decided = false;
            sample = {};
            baselineMs = alternateMs = 0;
            timings.fill(0);
        }
        struct Learned {
            TerrainTimingProfile profile{};
            uint64_t when = 0;
            bool cpu = false, valid = false;
        };
        std::array<Learned, 16> learned{};
        uint64_t clock = 0;
        TerrainTimingKey key{};
        std::array<double, 8> timings{};
        uint64_t generation = 0;
        uint32_t age = 0, step = 0, received = 0, issued = 0;
        bool valid = false, decided = false, baseline = false, choice = false;
        double baselineMs = 0, alternateMs = 0;
        TerrainTimingSample sample{};
    };
}
