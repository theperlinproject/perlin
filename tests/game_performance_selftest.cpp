#include "util/GamePerformance.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace perlin::performance;

namespace {
    int failures = 0;
    void Check(bool value, const char* name) {
        if (!value) {
            std::printf("FAIL: %s\n", name);
            ++failures;
        }
    }
}

int main() {
    Check(ParseMode("") == Mode::Auto && ParseMode("auto") == Mode::Auto && ParseMode("typo") == Mode::Auto,
          "safe default for unset and unknown modes");
    Check(ParseMode("off") == Mode::Off && ParseMode("0") == Mode::Off && ParseMode("high") == Mode::High,
          "explicit mode selection");
    for (auto mode : {Mode::Auto, Mode::High, Mode::Off}) {
        FocusPolicy policy{mode, false};
        const bool enabled = mode != Mode::Off;
        Check(!policy.Update(false), "initial background is a no-op");
        Check(policy.Update(true) == enabled && policy.active == enabled, "focus activates enabled policy");
        Check(!policy.Update(true), "repeated focus is a no-op");
        Check(policy.Update(false) == enabled && !policy.active, "focus loss releases policy");
        Check(!policy.Update(false), "repeated focus loss is a no-op");
        Check(policy.Update(true) == enabled, "focus can be reacquired");
    }
#ifdef _WIN32
    const DWORD originalProcess = GetPriorityClass(GetCurrentProcess());
    const int originalInput = GetThreadPriority(GetCurrentThread());
#endif
    const bool enabled = RequestedMode() != Mode::Off;
    Check(!ForegroundActive(), "inactive before session");
    {
        Session session(false);
        Check(!ForegroundActive(), "hidden session leaves OS policy alone");
        SetForeground(true);
        Check(ForegroundActive() == enabled, "session activates on focus");
        std::atomic<int> stage{0};
        std::atomic<bool> renderOk{true};
        std::thread render([&] {
#ifdef _WIN32
            const int original = GetThreadPriority(GetCurrentThread());
#endif
            {
                CriticalThreadScope scope;
                if (ForegroundActive() != enabled)
                    renderOk = false;
                stage.store(1, std::memory_order_release);
                while (stage.load(std::memory_order_acquire) != 2)
                    std::this_thread::yield();
                SyncCriticalThread();
                if (ForegroundActive())
                    renderOk = false;
#ifdef _WIN32
                if (GetThreadPriority(GetCurrentThread()) != original)
                    renderOk = false;
#endif
            }
        });
        while (stage.load(std::memory_order_acquire) != 1)
            std::this_thread::yield();
        SetForeground(false);
        stage.store(2, std::memory_order_release);
        render.join();
        Check(renderOk, "render thread sees focus loss and restores priority");
        Check(!ForegroundActive(), "session releases on focus loss");
#ifdef _WIN32
        Check(GetPriorityClass(GetCurrentProcess()) == originalProcess, "original process class restored");
        Check(GetThreadPriority(GetCurrentThread()) == originalInput,
              "original input thread priority restored");
#endif
        SetForeground(true);
        Check(ForegroundActive() == enabled, "session reactivates");
        const auto before = std::chrono::steady_clock::now();
        const auto deadline = before + std::chrono::milliseconds(2);
        if (TryWaitUntil(deadline))
            Check(std::chrono::steady_clock::now() >= deadline - std::chrono::microseconds(100),
                  "OS timer reaches deadline");
        const double cpuBefore = CurrentThreadCpuMilliseconds();
        const auto finish = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
        while (std::chrono::steady_clock::now() < finish) {}
        const double cpuAfter = CurrentThreadCpuMilliseconds();
        Check(cpuAfter >= cpuBefore, "thread CPU time is monotonic");
    }
    Check(!ForegroundActive(), "session destructor releases foreground boost");
#ifdef _WIN32
    Check(GetPriorityClass(GetCurrentProcess()) == originalProcess, "process class restored on exit");
    Check(GetThreadPriority(GetCurrentThread()) == originalInput, "input priority restored on exit");
#endif
    std::printf("game performance: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
