#pragma once

#include <chrono>
#include <cstdlib>
#include <string_view>

namespace perlin::performance {
    enum class Mode { Off, Auto, High };

    // Unknown values use the safe foreground policy, not the aggressive one.
    constexpr Mode ParseMode(std::string_view value) noexcept {
        if (value == "off" || value == "0")
            return Mode::Off;
        if (value == "high")
            return Mode::High;
        return Mode::Auto;
    }

    inline Mode RequestedMode() noexcept {
        static const Mode mode = [] {
            const char* value = std::getenv("PERLIN_GAME_PERFORMANCE");
            return ParseMode(value ? std::string_view(value) : std::string_view{});
        }();
        return mode;
    }

    struct FocusPolicy {
        Mode mode = Mode::Auto;
        bool active = false;
        constexpr bool Update(bool foreground) noexcept {
            const bool next = foreground && mode != Mode::Off;
            const bool changed = next != active;
            active = next;
            return changed;
        }
    };

    // One session per application, owned by the SDL event thread. Background
    // workers inherit the process class but retain their own relative priority.
    class Session {
    public:
        explicit Session(bool foreground);
        ~Session();
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;
    };

    // Called only on the event thread. The render thread observes the published
    // focus state and updates its own thread priority at the next frame.
    void SetForeground(bool foreground);
    bool ForegroundActive() noexcept;
    void SyncCriticalThread();
    void RestoreCriticalThread();

    class CriticalThreadScope {
    public:
        CriticalThreadScope() {
            SyncCriticalThread();
        }
        ~CriticalThreadScope() {
            RestoreCriticalThread();
        }
        CriticalThreadScope(const CriticalThreadScope&) = delete;
        CriticalThreadScope& operator=(const CriticalThreadScope&) = delete;
    };

    // Returns true when an OS high-resolution wait was used (Windows only).
    bool TryWaitUntil(std::chrono::steady_clock::time_point deadline);
    double CurrentThreadCpuMilliseconds() noexcept;
}
