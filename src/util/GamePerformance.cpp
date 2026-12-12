#include "util/GamePerformance.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdint>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#include <time.h>
#elif (defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)) &&         \
    !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#include <time.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif
#endif

namespace perlin::performance {
    namespace {
        std::atomic<bool> foregroundActive{false};
        // Session ownership and process-policy changes are event-thread only.
        bool running = false;
        FocusPolicy focus;

#if defined(_WIN32) && !defined(PERLIN_UWP)
        int ClassRank(DWORD value) {
            switch (value) {
            case IDLE_PRIORITY_CLASS:
                return 1;
            case BELOW_NORMAL_PRIORITY_CLASS:
                return 2;
            case NORMAL_PRIORITY_CLASS:
                return 3;
            case ABOVE_NORMAL_PRIORITY_CLASS:
                return 4;
            case HIGH_PRIORITY_CLASS:
                return 5;
            case REALTIME_PRIORITY_CLASS:
                return 6;
            default:
                return 0;
            }
        }

        struct ProcessPolicy {
            DWORD originalClass = 0, appliedClass = 0;
#if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_EXECUTION_SPEED)
            using InfoFn = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
            InfoFn setInfo = nullptr;
            PROCESS_POWER_THROTTLING_STATE originalPower{};
            bool powerChanged = false;
#endif
            void Enter(Mode mode) {
                HANDLE process = GetCurrentProcess();
                originalClass = GetPriorityClass(process);
                const DWORD want = mode == Mode::High ? HIGH_PRIORITY_CLASS : ABOVE_NORMAL_PRIORITY_CLASS;
                if (ClassRank(originalClass) && ClassRank(originalClass) < ClassRank(want)) {
                    if (SetPriorityClass(process, want)) {
                        appliedClass = want;
                        std::printf("[performance] process priority: %s\n",
                                    mode == Mode::High ? "high" : "above normal");
                    } else {
                        std::printf("[performance] process priority request denied (Win32 %lu)\n",
                                    static_cast<unsigned long>(GetLastError()));
                    }
                } else {
                    std::printf("[performance] existing process priority retained (0x%lx)\n",
                                static_cast<unsigned long>(originalClass));
                }
#if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_EXECUTION_SPEED)
                // Get and Set are optional at runtime; preserve all existing power bits.
                const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
                const auto getInfo =
                    kernel ? reinterpret_cast<InfoFn>(GetProcAddress(kernel, "GetProcessInformation"))
                           : nullptr;
                setInfo = kernel ? reinterpret_cast<InfoFn>(GetProcAddress(kernel, "SetProcessInformation"))
                                 : nullptr;
                originalPower = {};
                originalPower.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
                if (getInfo && setInfo &&
                    getInfo(process, ProcessPowerThrottling, &originalPower, sizeof(originalPower))) {
                    auto requested = originalPower;
                    requested.ControlMask |= PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
                    requested.StateMask &= ~PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
                    if (setInfo(process, ProcessPowerThrottling, &requested, sizeof(requested))) {
                        powerChanged = true;
                        std::printf("[performance] HighQoS requested; execution-speed throttling disabled\n");
                    } else {
                        std::printf("[performance] HighQoS request denied (Win32 %lu)\n",
                                    static_cast<unsigned long>(GetLastError()));
                    }
                } else {
                    std::printf("[performance] process power policy unavailable; leaving OS defaults\n");
                }
#else
                std::printf("[performance] SDK has no process power-throttling API; leaving OS defaults\n");
#endif
            }
            void Leave() {
                HANDLE process = GetCurrentProcess();
#if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_EXECUTION_SPEED)
                if (powerChanged &&
                    !setInfo(process, ProcessPowerThrottling, &originalPower, sizeof(originalPower)))
                    std::printf("[performance] could not restore power policy (Win32 %lu)\n",
                                static_cast<unsigned long>(GetLastError()));
                powerChanged = false;
#endif
                // Do not undo a priority change made externally while the game was focused.
                if (appliedClass && GetPriorityClass(process) == appliedClass &&
                    !SetPriorityClass(process, originalClass))
                    std::printf("[performance] could not restore process priority (Win32 %lu)\n",
                                static_cast<unsigned long>(GetLastError()));
                appliedClass = originalClass = 0;
            }
        } processPolicy;
#endif

        struct ThreadPolicy {
            bool active = false, changed = false;
#if defined(_WIN32)
            int original = THREAD_PRIORITY_ERROR_RETURN, applied = THREAD_PRIORITY_NORMAL;
#elif defined(__APPLE__)
            qos_class_t original = QOS_CLASS_UNSPECIFIED;
            int relative = 0;
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
            int original = 0;
            int applied = 0;
            bool deniedLogged = false;
#endif
            void Enter() {
#if defined(_WIN32)
                HANDLE thread = GetCurrentThread();
                original = GetThreadPriority(thread);
                // High class already has a base priority of 13. Do not make busy
                // rendering time-critical or starve driver/audio threads.
#ifdef PERLIN_UWP
                applied = THREAD_PRIORITY_ABOVE_NORMAL;
#else
                applied = ClassRank(GetPriorityClass(GetCurrentProcess())) >= ClassRank(HIGH_PRIORITY_CLASS)
                              ? THREAD_PRIORITY_NORMAL
                              : THREAD_PRIORITY_ABOVE_NORMAL;
#endif
                changed = original != THREAD_PRIORITY_ERROR_RETURN && original < applied &&
                          SetThreadPriority(thread, applied);
                if (changed)
                    std::printf("[performance] critical thread %lu priority raised to %d\n",
                                static_cast<unsigned long>(GetCurrentThreadId()), applied);
                else if (original != THREAD_PRIORITY_ERROR_RETURN && original < applied)
                    std::printf("[performance] critical thread priority request denied (Win32 %lu)\n",
                                static_cast<unsigned long>(GetLastError()));
#elif defined(__APPLE__)
                if (pthread_get_qos_class_np(pthread_self(), &original, &relative) == 0 &&
                    original != QOS_CLASS_USER_INTERACTIVE)
                    changed = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
                const auto tid = static_cast<id_t>(syscall(SYS_gettid));
                errno = 0;
                original = getpriority(PRIO_PROCESS, tid);
                if (errno == 0 && original > -4) {
                    applied = -4;
                    changed = setpriority(PRIO_PROCESS, tid, applied) == 0;
                    if (!changed && !deniedLogged) {
                        deniedLogged = true;
                        std::printf(
                            "[performance] critical thread nice boost not granted (errno %d); using OS scheduler\n",
                            errno);
                    }
                }
#endif
            }
            void Leave() {
                if (changed) {
#if defined(_WIN32)
                    if (GetThreadPriority(GetCurrentThread()) == applied &&
                        !SetThreadPriority(GetCurrentThread(), original))
                        std::printf("[performance] could not restore thread priority (Win32 %lu)\n",
                                    static_cast<unsigned long>(GetLastError()));
#elif defined(__APPLE__)
                    // UNSPECIFIED cannot be set explicitly; use the normal QoS class instead.
                    pthread_set_qos_class_self_np(
                        original == QOS_CLASS_UNSPECIFIED ? QOS_CLASS_DEFAULT : original, relative);
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
                    const auto tid = static_cast<id_t>(syscall(SYS_gettid));
                    errno = 0;
                    if (getpriority(PRIO_PROCESS, tid) == applied && errno == 0)
                        setpriority(PRIO_PROCESS, tid, original);
#endif
                }
                changed = false;
            }
            void Update(bool want) {
                if (active == want)
                    return;
                active = want;
                if (want)
                    Enter();
                else
                    Leave();
            }
        };
        thread_local ThreadPolicy criticalThread;
    }

    Session::Session(bool foreground) {
        focus = {RequestedMode(), false};
        running = true;
        std::printf("[performance] foreground policy: %s\n", focus.mode == Mode::Off    ? "off"
                                                             : focus.mode == Mode::High ? "high (opt-in)"
                                                                                        : "auto");
        SetForeground(foreground);
    }

    Session::~Session() {
        SetForeground(false);
        running = false;
    }

    void SetForeground(bool foreground) {
        if (!running || !focus.Update(foreground))
            return;
        if (focus.active) {
#if defined(_WIN32) && !defined(PERLIN_UWP)
            processPolicy.Enter(focus.mode);
#endif
            foregroundActive.store(true, std::memory_order_release);
            SyncCriticalThread();
        } else {
            foregroundActive.store(false, std::memory_order_release);
            RestoreCriticalThread();
#if defined(_WIN32) && !defined(PERLIN_UWP)
            processPolicy.Leave();
#endif
            std::printf("[performance] foreground boost released\n");
        }
    }

    bool ForegroundActive() noexcept {
        return foregroundActive.load(std::memory_order_acquire);
    }
    void SyncCriticalThread() {
        criticalThread.Update(ForegroundActive());
    }
    void RestoreCriticalThread() {
        criticalThread.Update(false);
    }

    bool TryWaitUntil(std::chrono::steady_clock::time_point deadline) {
#if defined(_WIN32) && !defined(PERLIN_UWP)
        using namespace std::chrono;
        if (!ForegroundActive())
            return false;
        // A per-thread, one-shot high-resolution timer avoids changing system-wide
        // timer resolution or keeping the CPU busy in the capped-FPS wait.
        struct Timer {
            HANDLE handle =
                CreateWaitableTimerExW(nullptr, nullptr, 0x00000002u, TIMER_MODIFY_STATE | SYNCHRONIZE);
            ~Timer() {
                if (handle)
                    CloseHandle(handle);
            }
        };
        static thread_local Timer timer;
        if (!timer.handle)
            return false;
        const auto remaining = deadline - steady_clock::now();
        if (remaining <= steady_clock::duration::zero())
            return true;
        using HundredNs = duration<std::int64_t, std::ratio<1, 10000000>>;
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<std::int64_t>(1, ceil<HundredNs>(remaining).count());
        return SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE) &&
               WaitForSingleObject(timer.handle, INFINITE) == WAIT_OBJECT_0;
#else
        (void)deadline;
        return false;
#endif
    }

    double CurrentThreadCpuMilliseconds() noexcept {
#if defined(_WIN32) && !defined(PERLIN_UWP)
        FILETIME create{}, exit{}, kernel{}, user{};
        if (GetThreadTimes(GetCurrentThread(), &create, &exit, &kernel, &user)) {
            const auto ticks = [](FILETIME ft) {
                return (std::uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
            };
            return double(ticks(kernel) + ticks(user)) / 10000.0;
        }
#elif !defined(__EMSCRIPTEN__) &&                                                                            \
    (defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) ||             \
     defined(__NetBSD__)) &&                                                                                 \
    defined(CLOCK_THREAD_CPUTIME_ID)
        timespec ts{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
            return double(ts.tv_sec) * 1000.0 + double(ts.tv_nsec) / 1e6;
#endif
        return 0.0;
    }
}
