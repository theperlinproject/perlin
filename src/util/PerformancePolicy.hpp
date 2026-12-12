#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
namespace perlin::performance {
    template <class Clock, class Duration>
    constexpr typename Clock::time_point NextFrameDeadline(typename Clock::time_point previous,
                                                           typename Clock::time_point frameStart,
                                                           typename Clock::time_point now, Duration period) {
        const auto step = std::chrono::duration_cast<typename Clock::duration>(period);
        const auto next = previous + step;
        // Do not catch up with a burst after a missed deadline; reset the phase.
        if (next <= now || next < frameStart || next > now + step * 2)
            return std::max(now, frameStart + step);
        return next;
    }
}
