#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>

namespace perlin {
    // Packet-owned timeline. Sampling is independent of HUD builds, frame rate and
    // whether an overlay temporarily hides the HUD. Durations are 20 Hz game ticks.
    struct TitleTextState {
        using Clock = std::chrono::steady_clock;
        using Time = Clock::time_point;
        std::string title, subtitle, actionBar;
        Time titleAt{}, actionAt{};
        int fadeIn = 10, stay = 70, fadeOut = 20;
        uint32_t serial = 0, titleSerial = 0, actionSerial = 0;
        bool titleActive = false, actionActive = false;
        static constexpr int ActionTicks = 60;
        static double Elapsed(Time start, Time now) {
            return std::max(0.0, std::chrono::duration<double>(now - start).count() * 20.0);
        }
        int Total() const {
            return fadeIn + stay + fadeOut;
        }
        double TitleRemaining(Time now) const {
            return titleActive ? std::max(0.0, Total() - Elapsed(titleAt, now)) : 0.0;
        }
        double ActionRemaining(Time now) const {
            return actionActive ? std::max(0.0, ActionTicks - Elapsed(actionAt, now)) : 0.0;
        }
        void Expire(Time now) {
            if (titleActive && TitleRemaining(now) <= 0) {
                titleActive = false;
                title.clear();
                subtitle.clear();
            }
            if (actionActive && ActionRemaining(now) <= 0) {
                actionActive = false;
                actionBar.clear();
            }
        }
        void SetTitle(std::string value, Time now) {
            Expire(now);
            title = std::move(value);
            titleAt = now;
            titleActive = !title.empty() && Total() > 0;
            ++serial;
            ++titleSerial;
        }
        void SetSubtitle(std::string value, Time now) {
            Expire(now);
            subtitle = std::move(value);
            ++serial;
        }
        void SetAction(std::string value, Time now) {
            Expire(now);
            actionBar = std::move(value);
            actionAt = now;
            actionActive = !actionBar.empty();
            ++serial;
            ++actionSerial;
        }
        void Clear(Time now) {
            Expire(now);
            title.clear();
            subtitle.clear();
            titleActive = false;
            ++serial;
        }
        void Durations(int in, int hold, int out, Time now) {
            Expire(now);
            // Negative values retain the existing phase. Bound the sum against overflow.
            constexpr int max = 100000000;
            if (in >= 0)
                fadeIn = std::min(in, max);
            if (hold >= 0)
                stay = std::min(hold, max);
            if (out >= 0)
                fadeOut = std::min(out, max);
            if (titleActive) {
                titleAt = now;
                Expire(now);
            }
        }
        void Reset(Time now) {
            Clear(now);
            fadeIn = 10;
            stay = 70;
            fadeOut = 20;
        }
        TitleTextState Snapshot(Time now) const {
            auto copy = *this;
            copy.Expire(now);
            return copy;
        }
    };
}
