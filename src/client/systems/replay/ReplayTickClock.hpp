#pragma once
#include <algorithm>
#include <cmath>

namespace perlin::replay {
    class ReplayTickClock {
    public:
        static constexpr double tickMs = 50.0;
        void Reset(double ms) {
            now = std::max(0.0, ms);
            next = (std::floor(now / tickMs) + 1.0) * tickMs;
        }
        template <class Advance, class Tick> void AdvanceTo(double ms, Advance&& advance, Tick&& tick) {
            if (ms <= now)
                return;
            while (next <= ms) {
                advance(next - now);
                now = next;
                tick();
                next += tickMs;
            }
            if (ms > now) {
                advance(ms - now);
                now = ms;
            }
        }
        double Partial() const {
            return std::clamp(1.0 - (next - now) / tickMs, 0.0, 1.0);
        }

    private:
        double now = 0.0, next = tickMs;
    };
}
