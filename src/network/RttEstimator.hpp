#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace perlin {
    // Jacobson/Karels estimator. The caller excludes retransmitted samples.
    class RttEstimator {
    public:
        void Sample(double ms) {
            if (ms < 0)
                return;
            if (srtt < 0) {
                srtt = ms;
                variation = ms / 2;
            } else {
                variation = 0.75 * variation + 0.25 * std::abs(srtt - ms);
                srtt = 0.875 * srtt + 0.125 * ms;
            }
        }
        double Rtt() const {
            return srtt;
        }
        double Jitter() const {
            return variation;
        }
        int64_t Timeout() const {
            return srtt < 0 ? 1000
                            : static_cast<int64_t>(
                                  std::clamp(srtt + std::max(20.0, 4 * variation), 250.0, 8000.0));
        }

    private:
        double srtt = -1, variation = -1;
    };
}
