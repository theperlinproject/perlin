#include "client/platform/crash/CrashHandler.hpp"

#if defined(__ANDROID__)
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <unwind.h>

namespace {
    // Bionic has no glibc backtrace(): native crashes on Android left no trace in perlin.log, only a
    // tombstone the user cannot read without adb. This handler writes the signal, the fault address, the
    // crashing thread and a symbolised stack to perlin.log and logcat, then hands the signal back to the
    // previous handler (debuggerd), so the tombstone is still written.
    char gAndroidCrashLog[1024];
    struct sigaction gPreviousAction[NSIG];

    struct UnwindState {
        void** frames;
        int depth, max;
    };

    _Unwind_Reason_Code UnwindFrame(struct _Unwind_Context* context, void* arg) {
        auto* state = static_cast<UnwindState*>(arg);
        const uintptr_t pc = _Unwind_GetIP(context);
        if (pc) {
            if (state->depth >= state->max)
                return _URC_END_OF_STACK;
            state->frames[state->depth++] = reinterpret_cast<void*>(pc);
        }
        return _URC_NO_REASON;
    }

    void Put(int fd, const char* s) {
        if (fd >= 0 && s)
            (void)!write(fd, s, std::strlen(s));
    }

    void PutHex(int fd, uintptr_t v) {
        char buf[2 + sizeof(uintptr_t) * 2 + 1];
        int n = sizeof(buf) - 1;
        buf[n] = 0;
        do {
            const int d = static_cast<int>(v & 15u);
            buf[--n] = static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10);
            v >>= 4;
        } while (v && n > 2);
        buf[--n] = 'x';
        buf[--n] = '0';
        Put(fd, buf + n);
    }

    void PutDec(int fd, long v) {
        char buf[24];
        int n = sizeof(buf) - 1;
        buf[n] = 0;
        const bool negative = v < 0;
        unsigned long u = negative ? static_cast<unsigned long>(-v) : static_cast<unsigned long>(v);
        do {
            buf[--n] = static_cast<char>('0' + u % 10);
            u /= 10;
        } while (u && n > 1);
        if (negative)
            buf[--n] = '-';
        Put(fd, buf + n);
    }

    const char* SignalName(int sig) {
        switch (sig) {
        case SIGSEGV:
            return "SIGSEGV";
        case SIGABRT:
            return "SIGABRT";
        case SIGBUS:
            return "SIGBUS";
        case SIGFPE:
            return "SIGFPE";
        case SIGILL:
            return "SIGILL";
        case SIGTRAP:
            return "SIGTRAP";
        default:
            return "signal";
        }
    }

    void AndroidCrash(int sig, siginfo_t* info, void* context) {
        static volatile sig_atomic_t entered = 0;
        if (!entered) {
            entered = 1;
            const int fd = open(gAndroidCrashLog, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
            char thread[17] = {};
            prctl(PR_GET_NAME, thread, 0, 0, 0);
            Put(fd, "[crash] fatal signal ");
            Put(fd, SignalName(sig));
            Put(fd, " (code ");
            PutDec(fd, info ? info->si_code : 0);
            Put(fd, ", fault address ");
            PutHex(fd, info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0);
            Put(fd, ") on thread ");
            PutDec(fd, gettid());
            Put(fd, " \"");
            Put(fd, thread);
            Put(fd, "\"; stack:\n");
            void* frames[64];
            UnwindState state{frames, 0, 64};
            _Unwind_Backtrace(UnwindFrame, &state);
            for (int i = 0; i < state.depth; i++) {
                Dl_info dl{};
                const uintptr_t pc = reinterpret_cast<uintptr_t>(frames[i]);
                Put(fd, "[crash]   #");
                PutDec(fd, i);
                Put(fd, " pc ");
                if (dladdr(frames[i], &dl) && dl.dli_fbase) {
                    PutHex(fd, pc - reinterpret_cast<uintptr_t>(dl.dli_fbase));
                    Put(fd, " ");
                    const char* lib = dl.dli_fname ? std::strrchr(dl.dli_fname, '/') : nullptr;
                    Put(fd, lib ? lib + 1 : (dl.dli_fname ? dl.dli_fname : "?"));
                    if (dl.dli_sname) {
                        Put(fd, " (");
                        Put(fd, dl.dli_sname);
                        Put(fd, "+");
                        PutHex(fd, pc - reinterpret_cast<uintptr_t>(dl.dli_saddr));
                        Put(fd, ")");
                    }
                } else {
                    PutHex(fd, pc);
                }
                Put(fd, "\n");
            }
            if (fd >= 0) {
                fsync(fd);
                close(fd);
            }
            __android_log_print(ANDROID_LOG_FATAL, "Perlin", "native crash (%s) on thread %s; stack in %s",
                                SignalName(sig), thread, gAndroidCrashLog);
        }
        (void)context;
        sigaction(sig, &gPreviousAction[sig], nullptr);
        // A fault re-executes and reaches debuggerd's handler; a signal that was sent (abort, kill) has to
        // be raised again.
        if (!info || info->si_code <= 0)
            raise(sig);
    }
}

namespace perlin::platform {
    void InstallCrashHandler(const std::string& dataDir) {
        std::snprintf(gAndroidCrashLog, sizeof(gAndroidCrashLog), "%s/perlin.log", dataDir.c_str());
        // Warm the unwinder outside a signal handler, so its first use does not allocate there.
        {
            void* warm[4];
            UnwindState state{warm, 0, 4};
            _Unwind_Backtrace(UnwindFrame, &state);
        }
        struct sigaction action{};
        action.sa_sigaction = AndroidCrash;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTRAP})
            sigaction(sig, &action, &gPreviousAction[sig]);
    }
}
#endif
