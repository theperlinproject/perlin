#include "client/platform/Startup.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/Paths.hpp"

#include <SDL3/SDL_log.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <thread>

#if defined(__ANDROID__)
#include <android/log.h>
#endif
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <unistd.h>
#endif

namespace perlin::platform {
    void BootMark(const char* what) {
        const std::string dir = perlin::paths::DataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (FILE* f = std::fopen((dir + "/boot.log").c_str(), "ab")) {
            const std::time_t now = std::time(nullptr);
            char stamp[64];
            std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
            std::fprintf(f, "%s %s%s\n", stamp, what,
                         perlin::gfxdebug::Attached() ? " (graphics debugger attached)" : "");
            std::fclose(f);
        }
    }

    namespace {
#if !defined(PERLIN_UWP) && !defined(__NetBSD__) && !defined(__OpenBSD__)
        struct BootMarker {
            BootMarker();
        };

        BootMarker::BootMarker() {
            BootMark("process started");
        }

        BootMarker bootMarker;
#endif

#if defined(__ANDROID__)
        // Everything the game prints also goes to logcat (stdout is /dev/null in an Android app), one entry per
        // line so `adb logcat -s Perlin` reads like perlin.log. Crashes and warnings get their logcat priority.
        class LogcatTee {
        public:
            void Feed(const char* data, size_t size);

        private:
            static constexpr size_t kMax = 3800;
            static int Priority(std::string_view line);
            static void Emit(std::string_view line);
            std::string pending;
        };

        void LogcatTee::Feed(const char* data, size_t size) {
            pending.append(data, size);
            size_t start = 0;
            for (size_t nl = pending.find('\n'); nl != std::string::npos; nl = pending.find('\n', start)) {
                Emit(std::string_view(pending).substr(start, nl - start));
                start = nl + 1;
            }
            pending.erase(0, start);
            // A runaway line without a newline is flushed in logcat-sized pieces.
            while (pending.size() > kMax) {
                Emit(std::string_view(pending).substr(0, kMax));
                pending.erase(0, kMax);
            }
        }

        int LogcatTee::Priority(std::string_view line) {
            if (line.starts_with("[crash]"))
                return ANDROID_LOG_FATAL;
            if (line.find("error") != std::string_view::npos || line.find("failed") != std::string_view::npos)
                return ANDROID_LOG_ERROR;
            if (line.find("warning") != std::string_view::npos ||
                line.find("could not") != std::string_view::npos)
                return ANDROID_LOG_WARN;
            return ANDROID_LOG_INFO;
        }

        void LogcatTee::Emit(std::string_view line) {
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty())
                return;
            const std::string text(line);
            __android_log_write(Priority(line), "Perlin", text.c_str());
        }
#endif

#ifndef __EMSCRIPTEN__
        // The previous run's log is kept as perlin.prev.log: after a crash, the log that explains it is not
        // overwritten by the launch made to go and read it.
        void KeepPreviousLog(const std::string& path) {
            std::error_code ec;
            if (!std::filesystem::exists(path, ec))
                return;
            const std::filesystem::path p(path);
            const std::filesystem::path previous =
                p.parent_path() / (p.stem().string() + ".prev" + p.extension().string());
            std::filesystem::remove(previous, ec);
            std::filesystem::rename(p, previous, ec);
        }

        void StartLogCapture(const std::string& path) {
            KeepPreviousLog(path);
            FILE* log = std::fopen(path.c_str(), "wb");
            if (!log)
                return;
            std::fputs("[perlin] log opened\n", log);
            std::fflush(log);
            std::fflush(stdout);
            std::fflush(stderr);
#ifdef _WIN32
            std::fclose(log);
            if (!std::freopen(path.c_str(), "ab", stdout) || !std::freopen(path.c_str(), "ab", stderr))
                return;
            setvbuf(stdout, nullptr, _IONBF, 0);
            setvbuf(stderr, nullptr, _IONBF, 0);
            std::ios::sync_with_stdio(true);
#else
            const int saved = dup(STDOUT_FILENO);
            int fds[2];
            if (pipe(fds) != 0) {
                if (saved >= 0)
                    close(saved);
                std::fclose(log);
                return;
            }
            dup2(fds[1], STDOUT_FILENO);
            dup2(fds[1], STDERR_FILENO);
            close(fds[1]);
            setvbuf(stdout, nullptr, _IONBF, 0);
            setvbuf(stderr, nullptr, _IONBF, 0);
            std::thread([log, saved, readFd = fds[0]] {
#if defined(__ANDROID__)
                LogcatTee logcat;
#endif
                char buffer[8192];
                for (;;) {
                    const ssize_t count = read(readFd, buffer, sizeof(buffer));
                    if (count <= 0)
                        break;
                    const size_t size = static_cast<size_t>(count);
                    std::fwrite(buffer, 1, size, log);
                    std::fflush(log);
#if defined(__ANDROID__)
                    logcat.Feed(buffer, size);
#else
                    if (saved >= 0)
                        (void)!write(saved, buffer, size);
#endif
                }
            }).detach();
            std::atexit([] {
                std::fflush(stdout);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
            });
#endif
        }
#endif

        // SDL's own messages (audio and video drivers, the Android glue) are written through the game's
        // log, tagged, so they reach perlin.log and logcat like everything else.
        void SdlLogToPerlin(void*, int category, SDL_LogPriority priority, const char* message) {
            const char* area = category == SDL_LOG_CATEGORY_AUDIO    ? "sdl-audio"
                               : category == SDL_LOG_CATEGORY_VIDEO  ? "sdl-video"
                               : category == SDL_LOG_CATEGORY_RENDER ? "sdl-render"
                               : category == SDL_LOG_CATEGORY_INPUT  ? "sdl-input"
                               : category == SDL_LOG_CATEGORY_SYSTEM ? "sdl-system"
                                                                     : "sdl";
            const char* level = priority >= SDL_LOG_PRIORITY_ERROR  ? "error: "
                                : priority == SDL_LOG_PRIORITY_WARN ? "warning: "
                                                                    : "";
            std::printf("[%s] %s%s\n", area, level, message ? message : "");
        }
    }

    void StartLogging(const std::string& dataDir) {
#ifndef __EMSCRIPTEN__
        StartLogCapture(dataDir + "/perlin.log");
#else
        (void)dataDir;
#endif
        SDL_SetLogOutputFunction(SdlLogToPerlin, nullptr);
    }
}
