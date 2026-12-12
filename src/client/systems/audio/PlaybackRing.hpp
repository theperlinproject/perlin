#pragma once
#include <cstddef>

namespace perlin::audio {
    // Only the producer writes Next(); the consumer releases buffers in FIFO
    // order. A snapshot of fewer than N queued buffers guarantees that the
    // next slot has finished playing (even if more are released meanwhile).
    template <std::size_t N> class PlaybackRing {
        static_assert(N > 0);

    public:
        constexpr bool CanWrite(std::size_t queued) const {
            return queued < N;
        }
        constexpr std::size_t Next() const {
            return next;
        }
        constexpr void Submitted() {
            next = (next + 1) % N;
        }

    private:
        std::size_t next = 0;
    };
}
