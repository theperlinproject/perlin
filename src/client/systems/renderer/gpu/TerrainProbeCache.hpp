#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace perlin::gpu {
    struct TerrainProbeKey {
        std::array<float, 24> planes{};
        std::array<float, 3> camera{};
        uint64_t meshEpoch = 0, caveEpoch = 0;
        int radius = 0;
        bool faces = false, cave = false;
        bool operator==(const TerrainProbeKey&) const = default;
    };
    class TerrainProbeCache {
    public:
        void Reset() noexcept {
            valid = false;
            remaining = 0;
        }
        bool NeedsProbe(const TerrainProbeKey& next) noexcept {
            if (valid && key == next) {
                if (remaining)
                    --remaining;
                return false;
            }
            // A new radius changes the footprint immediately. Other changes
            // retain the original 32-frame amortization, including streaming.
            if (valid && key.radius == next.radius && key.faces == next.faces && key.cave == next.cave &&
                remaining) {
                --remaining;
                return false;
            }
            key = next;
            valid = true;
            remaining = 31;
            return true;
        }

    private:
        TerrainProbeKey key{};
        uint32_t remaining = 0;
        bool valid = false;
    };
    class TerrainSectionCount {
    public:
        template <class Count> size_t Get(uint64_t nextEpoch, Count&& count) {
            if (!valid || epoch != nextEpoch) {
                value = count();
                epoch = nextEpoch;
                valid = true;
            }
            return value;
        }

    private:
        uint64_t epoch = 0;
        size_t value = 0;
        bool valid = false;
    };
}
