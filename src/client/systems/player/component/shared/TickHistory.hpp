#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace perlin::movement {
    inline constexpr int32_t kPredictionLimit = 200;

    constexpr bool expiredPrediction(uint64_t stamp, uint64_t current, int32_t window) {
        const auto kept = static_cast<uint64_t>(std::clamp<int32_t>(window, 1, kPredictionLimit));
        return stamp <= current && current - stamp >= kept;
    }

    // The last ticks that were simulated ahead of the server, oldest first.
    template <class Tick> struct TickHistory {
        static constexpr size_t kLimit = kPredictionLimit;

        std::deque<Tick> ticks;

        void record(Tick tick) {
            ticks.push_back(std::move(tick));
            if (ticks.size() > kLimit) {
                ticks.pop_front();
            }
        }

        // Forgets everything before the stamp and returns its tick, if it is still known.
        Tick* rewind(uint64_t stamp) {
            if (ticks.empty() || stamp < ticks.front().tick)
                return nullptr;
            // A failed send can leave a hole. A miss must not consume other predictions.
            const auto found = std::ranges::find(ticks, stamp, &Tick::tick);
            if (found == ticks.end())
                return nullptr;
            ticks.erase(ticks.begin(), found);
            return &ticks.front();
        }
    };
}
