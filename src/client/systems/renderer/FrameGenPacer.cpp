#include "client/systems/renderer/FrameGenPacer.hpp"
#include "util/GamePerformance.hpp"

#include <cmath>
#include <thread>

namespace perlin {
    namespace {
        double Ms(FrameGenPacer::Clock::duration d) {
            return std::chrono::duration<double, std::milli>(d).count();
        }
        FrameGenPacer::Clock::duration FromMs(double ms) {
            return std::chrono::duration_cast<FrameGenPacer::Clock::duration>(
                std::chrono::duration<double, std::milli>(ms));
        }
    }

    void FrameGenPacer::SleepUntil(Clock::time_point due) {
        if (due <= Clock::now() || performance::TryWaitUntil(due))
            return;
        if (due - Clock::now() > std::chrono::microseconds(1500))
            std::this_thread::sleep_until(due - std::chrono::milliseconds(1));
        while (Clock::now() < due)
            std::this_thread::yield();
    }

    namespace {
        constexpr unsigned kRetryFrames = 10;
        double ExtraWorkBudget(double realMs) {
            // More headroom for sub-5ms frames: a 0.9ms resolve should not
            // disable 2x at 400 FPS. Bound absolute latency, and remain more
            // conservative when real rendering itself is slow.
            const double fraction = 0.35 + 0.25 * std::clamp((10.0 - realMs) / 5.0, 0.0, 1.0);
            return std::min(5.0, realMs * fraction);
        }
        constexpr double kMaxRealMs = 65.0;
    }

    int FrameGenPacer::BudgetTotal(int requested, double realMs, double generatedMs, double targetHz,
                                   double realCapHz) {
        if (!std::isfinite(realMs) || !std::isfinite(generatedMs) || !std::isfinite(targetHz) ||
            !std::isfinite(realCapHz) || realMs <= 0.0 || realMs > kMaxRealMs || generatedMs < 0.0 ||
            targetHz < 0.0 || realCapHz < 0.0)
            return 1;
        const double period = std::max(realMs, realCapHz > 0.0 ? 1000.0 / realCapHz : 0.0);
        const double baseHz = 1000.0 / period;
        if (targetHz > 0.0 && baseHz >= targetHz * 0.90)
            return 1;
        const double cost = std::max(0.05, generatedMs);
        // Use otherwise idle real-cap time first. Allow bounded extra work
        // when uncapped; synthesis cannot be free on a saturated GPU.
        const double budget = period - realMs + ExtraWorkBudget(realMs);
        const int affordable = 1 + static_cast<int>(std::min(3.0, std::floor(budget / cost)));
        const int useful =
            targetHz > 0.0 ? std::max(1, static_cast<int>(std::min(4.0, std::ceil(targetHz / baseHz)))) : 4;
        return std::clamp(std::min({requested, affordable, useful}), 1, 4);
    }

    int FrameGenPacer::RecommendTotal(int requested, double targetHz, double realCapHz) const {
        if (samples < 4 || cooldown)
            return 1;
        const int total = BudgetTotal(requested, workMs, PredictedGeneratedMs(), targetHz, realCapHz);
        // A stale expensive sample must not permanently disable the feature.
        // Probe one synthetic frame periodically, but never bypass the refresh cap.
        if (total == 1 && framesSinceGenerated >= kRetryFrames && framesSinceGenerated % kRetryFrames == 0)
            return std::min(2, BudgetTotal(requested, workMs, std::min(0.8, ExtraWorkBudget(workMs)),
                                           targetHz, realCapHz));
        return total;
    }

    void FrameGenPacer::ObserveGeneratedGpuMs(double ms) {
        if (!std::isfinite(ms) || ms <= 0.0)
            return;
        generatedGpuMs = std::max(ms, generatedGpuMs * 0.90);
    }

    void FrameGenPacer::NoteShown(Clock::time_point t) {
        if (tracking && lastShown != Clock::time_point{} && shownIntervals.size() < 8192)
            shownIntervals.push_back(Ms(t - lastShown));
        lastShown = t;
    }

    void FrameGenPacer::RealFrame(Clock::time_point now, int frames, double work) {
        NoteShown(now);
        if (std::isfinite(work) && work > 0.0) {
            const double sample = std::clamp(work, 0.5, 250.0);
            if (samples == 0)
                workMs = sample;
            else
                workMs += (sample - workMs) * 0.15;
            if (samples < 4)
                ++samples;
        }
        if (cooldown)
            --cooldown;
        if (framesSinceGenerated < 1000000u)
            ++framesSinceGenerated;
        anchor = now;
        total = !std::isfinite(work) || work <= 0.0 || work > kMaxRealMs || cooldown
                    ? 1
                    : std::clamp(frames, 1, 4);
        next = total > 1 ? 1 : 0;
    }

    int FrameGenPacer::Pump(Clock::time_point idleUntil, const Present& present,
                            const std::function<bool()>& ready) {
        int shown = 0;
        const double idleMs = std::max(0.0, Ms(idleUntil - anchor));
        const double budget = idleMs + ExtraWorkBudget(workMs);
        double spent = 0.0;
        while (next > 0 && next < total) {
            const auto now = Clock::now();
            const double cost = std::max(0.05, PredictedGeneratedMs());
            // The first frame is an allowed probe. Stop additional submissions
            // when their predicted cost would consume the remaining budget.
            if (shown && spent + cost > budget)
                break;
            const int remaining = total - next;
            const auto due = anchor + FromMs(idleMs * next / total);
            // Only sleep when every remaining present still fits inside the
            // existing real-frame idle window. Uncapped mode never sleeps here.
            if (due > now && due + FromMs(cost * remaining) <= idleUntil)
                SleepUntil(due);
            // A temporarily busy slot should not discard a capped frame if
            // there is still idle time. Never wait for a slot on an uncapped
            // frame or beyond the original real-frame deadline.
            if (ready && !ready()) {
                const auto latest = idleUntil - FromMs(cost);
                bool available = false;
                while (Clock::now() < latest) {
                    std::this_thread::sleep_until(
                        std::min(latest, Clock::now() + std::chrono::microseconds(200)));
                    if (ready()) {
                        available = true;
                        break;
                    }
                }
                if (!available) {
                    ++busySkips;
                    break;
                }
            }
            const auto start = Clock::now();
            const double phase = std::min(0.75, static_cast<double>(next) / total);
            if (!present(next, total, phase)) {
                ++refusedPresents;
                break;
            }
            const auto end = Clock::now();
            const double actual = std::max(0.05, Ms(end - start));
            generatedMs += (actual - generatedMs) * 0.25;
            spent += std::max(actual, cost);
            NoteShown(end);
            ++shown;
            ++generatedShown;
            ++next;
            framesSinceGenerated = 0;
            if (spent > budget) {
                if (spent > budget + 1.0)
                    cooldown = 12;
                break;
            }
        }
        next = 0;
        return shown;
    }
}
