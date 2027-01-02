#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>

namespace perlin::mods {
    // The host interprets API ticks as elapsed time.
    inline constexpr std::chrono::milliseconds kHostTick{50};
    inline constexpr int32_t kMaxOverrideTicks = 200;
    inline constexpr int32_t kMaxOverlayTicks = 72000;
    inline constexpr int32_t kMaxPostEffectTicks = 72000;

    // Callers handle disabled and indefinite overrides before scheduling a temporary one.
    constexpr std::chrono::steady_clock::time_point OverrideExpiry(std::chrono::steady_clock::time_point now,
                                                                   int32_t ticks) {
        return now + kHostTick * std::clamp(ticks, 1, kMaxOverrideTicks);
    }

    // Mods renew their overrides on game ticks. A paused local world sends none, so the
    // time that overrides are measured against has to stop with it.
    class OverrideClock {
    public:
        using TimePoint = std::chrono::steady_clock::time_point;

        void SetPaused(bool paused, TimePoint now) {
            std::lock_guard lock(mutex);
            if (paused == held)
                return;
            if (paused)
                heldAt = now;
            else
                lost += now - heldAt;
            held = paused;
        }

        // An exported video takes its time from its frames, however long each one takes to draw.
        void Step(TimePoint::duration frame) {
            std::lock_guard lock(mutex);
            if (held)
                heldAt += frame;
        }

        TimePoint Now(TimePoint now) const {
            std::lock_guard lock(mutex);
            return (held ? heldAt : now) - lost;
        }

    private:
        mutable std::mutex mutex;
        bool held = false;
        TimePoint heldAt;
        TimePoint::duration lost{};
    };

    inline OverrideClock& SharedOverrideClock() {
        static OverrideClock clock;
        return clock;
    }

    inline std::chrono::steady_clock::time_point OverrideNow() {
        return SharedOverrideClock().Now(std::chrono::steady_clock::now());
    }

    inline std::chrono::steady_clock::time_point OverrideExpiry(int32_t ticks) {
        return OverrideExpiry(OverrideNow(), ticks);
    }
}
