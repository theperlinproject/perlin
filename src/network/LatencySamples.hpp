#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace perlin {
    // Fixed-memory rolling distribution; updated and read on the session owner.
    class LatencySamples {
    public:
        void Add(double ms) {
            values[next] = std::max(0.0, ms);
            next = (next + 1) % values.size();
            count = std::min(count + 1, values.size());
        }
        struct Summary {
            double p50 = -1, p95 = -1, p99 = -1;
            size_t count = 0;
        };
        Summary Read() const {
            if (!count)
                return {};
            auto sorted = values;
            std::sort(sorted.begin(), sorted.begin() + count);
            const auto percentile = [&](size_t p) {
                return sorted[(count * p + 99) / 100 - 1];
            };
            return {percentile(50), percentile(95), percentile(99), count};
        }

    private:
        std::array<double, 512> values{};
        size_t next = 0, count = 0;
    };
}
