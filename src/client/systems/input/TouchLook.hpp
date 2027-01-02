#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace perlin {
    // Turns the camera evenly although fingers and frames come at rates and moments of their own.
    //
    // A screen reports a finger at even times, but the reports arrive late, unevenly or several at once.
    // Each one covers the time since the one before, and the camera shows the finger as it was a moment
    // ago: as long ago as reports usually need to arrive. Frames begin unevenly as well while the screen
    // shows them at even times, so the camera goes by a steady clock.
    class TouchLook {
    public:
        using Clock = std::chrono::steady_clock;

        struct Delta {
            float x = 0, y = 0;
        };

        void add(Delta motion, Clock::time_point at, Clock::time_point arrived) {
            const double end = Ms(at), gap = end - lastSample;
            // A finger that rests sends nothing, so a longer gap is not the rate of the screen.
            const bool continues = gap >= 0 && gap <= kLongestGap;
            if (continues) {
                const double late = std::clamp(Ms(arrived) - lastSample, 0.0, kLongestDelay) - usualLateness;
                usualLateness += late * kLearning;
                spread += (std::abs(late) - spread) * kLearning;
            }
            pending.push_back({continues ? lastSample : end - kFirstSample, end, motion});
            lastSample = end;
        }

        Delta take(Clock::time_point now) {
            const double shown = Tick(Ms(now)) - delay;
            Delta out;
            std::erase_if(pending, [&](Sample& sample) {
                double part = 1;
                if (sample.end > shown) {
                    if (sample.begin >= shown)
                        return false;
                    part = (shown - sample.begin) / (sample.end - sample.begin);
                }
                const Delta motion{sample.motion.x * static_cast<float>(part),
                                   sample.motion.y * static_cast<float>(part)};
                out.x += motion.x;
                out.y += motion.y;
                sample.motion.x -= motion.x;
                sample.motion.y -= motion.y;
                sample.begin = shown;
                return part >= 1;
            });
            return out;
        }

        void clear() {
            pending.clear();
        }

    private:
        // All in milliseconds.
        static constexpr double kLongestGap = 60, kLongestDelay = 28, kFirstSample = 8;
        static constexpr double kLearning = 1.0 / 16, kClockCorrection = 1.0 / 8;

        struct Sample {
            double begin, end;
            Delta motion;
        };

        static double Ms(Clock::time_point time) {
            return std::chrono::duration<double, std::milli>(time.time_since_epoch()).count();
        }

        // The time of this frame without the unevenness of its start. The delay follows slowly on the way,
        // so that its changes do not show in the speed of the camera.
        double Tick(double now) {
            const double length = now - lastFrame, before = clock;
            lastFrame = now;
            frameLength +=
                (std::clamp(length, 0.0, 2 * std::max(frameLength, 0.1)) - frameLength) * kLearning;
            const double expected = clock + frameLength;
            const double error = now - expected;
            clock = std::abs(error) < frameLength / 2 ? std::max(clock, expected + error * kClockCorrection)
                                                      : now;
            const double wanted = std::min(kLongestDelay, usualLateness + 2 * spread);
            const double passed = std::max(0.0, clock - before);
            delay += std::clamp(wanted - delay, -0.03 * passed, 0.1 * passed);
            return clock;
        }

        std::vector<Sample> pending;
        double lastSample = -1e12;
        double usualLateness = 8, spread = 1, delay = 10;
        double lastFrame = -1e12, clock = -1e12, frameLength = 16;
    };
}
