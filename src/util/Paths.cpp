#include "util/Paths.hpp"
#include "util/Platform.hpp"
#include <cstdlib>
#include <cstring>
#include <filesystem>

#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#ifdef PERLIN_UWP
#include "util/UwpApartment.hpp"
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.ApplicationModel.h>
#endif
#elif defined(__APPLE__)
#include <limits.h>
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#include <climits>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>
#else
#include <climits>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#if defined(__OpenBSD__) || defined(__NetBSD__)
#include "util/ExecutablePath.hpp"
#endif

namespace perlin::paths {
#if defined(__OpenBSD__) || defined(__NetBSD__)
    namespace {
        std::string& StartupExecutable() {
            static std::string path;
            return path;
        }
    }
#endif
    void RememberExecutablePath(const char* argv0) {
#if defined(__OpenBSD__) || defined(__NetBSD__)
        auto& startupExecutable = StartupExecutable();
        if (!startupExecutable.empty())
            return;
#if defined(__NetBSD__)
        // NetBSD's kernel path works without procfs, even for PATH/symlink launches.
        int mib[] = {CTL_KERN, KERN_PROC_ARGS, getpid(), KERN_PROC_PATHNAME};
        char buf[PATH_MAX] = {};
        size_t size = sizeof(buf);
        if (sysctl(mib, 4, buf, &size, nullptr, 0) == 0 && size > 0 && size <= sizeof(buf)) {
            startupExecutable =
                detail::ResolveExecutable(std::string_view(buf, strnlen(buf, sizeof(buf))), nullptr);
        }
#endif
        if (startupExecutable.empty() && argv0)
            startupExecutable = detail::ResolveExecutable(argv0, std::getenv("PATH"));
#else
        (void)argv0;
#endif
    }

    std::string ExePath() {
#if defined(PERLIN_UWP)
        uwp::EnsureApartment();
        static const std::string path =
            (fs::path(
                 winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path().c_str()) /
             "Perlin.exe")
                .generic_string();
        return path;
#elif defined(_WIN32)
        char buf[MAX_PATH] = {};
        DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
        if (n == 0)
            return {};
        return fs::path(std::string(buf, n)).generic_string();
#elif defined(__APPLE__)
        char buf[PATH_MAX] = {};
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) != 0)
            return {};
        std::error_code ec;
        fs::path p = fs::canonical(buf, ec);
        return (ec ? fs::path(buf) : p).generic_string();
#elif defined(__FreeBSD__)
        int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
        char buf[PATH_MAX] = {};
        size_t size = sizeof(buf);
        if (sysctl(mib, 4, buf, &size, nullptr, 0) != 0 || size == 0)
            return {};
        return fs::path(buf).generic_string();
#elif defined(__OpenBSD__) || defined(__NetBSD__)
        return StartupExecutable();
#else
        char buf[PATH_MAX] = {};
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n <= 0)
            return {};
        return fs::path(std::string(buf, static_cast<size_t>(n))).generic_string();
#endif
    }

    std::string ExeDir() {
        const std::string exe = ExePath();
        return exe.empty() ? std::string() : fs::path(exe).parent_path().generic_string();
    }

    std::string DataDir() {
#ifdef PERLIN_UWP
        uwp::EnsureApartment();
        static const std::string local =
            fs::path(winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path().c_str())
                .generic_string();
        return local;
#else
        if (const char* override = std::getenv("PERLIN_DATA_DIR"); override && *override)
            return fs::path(override).generic_string();
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !defined(PERLIN_IOS)
        // Portable copies (the portable zip ships portable.txt beside the program) keep
        // everything in a data folder next to it, so the whole install moves on a USB stick.
        static const std::string portable = [] {
            const std::string exe = ExeDir();
            std::error_code ec;
            if (!exe.empty() && fs::exists(fs::path(exe) / "portable.txt", ec))
                return (fs::path(exe) / "data").generic_string();
            return std::string();
        }();
        if (!portable.empty())
            return portable;
#endif
#if defined(__EMSCRIPTEN__)
        return "/perlin";
#elif defined(__ANDROID__)
        if (const char* path = SDL_GetAndroidInternalStoragePath(); path && *path)
            return (fs::path(path) / "Perlin").generic_string();
        return "/data/local/tmp/Perlin";
#elif defined(PERLIN_IOS)
        const char* home = std::getenv("HOME");
        return (fs::path(home ? home : ".") / "Documents").generic_string();
#elif defined(_WIN32)
        const char* base = std::getenv("APPDATA");
        return (fs::path(base ? base : ".") / "Perlin").generic_string();
#elif defined(__APPLE__)
        const char* home = std::getenv("HOME");
        return (fs::path(home ? home : ".") / "Library" / "Application Support" / "Perlin").generic_string();
#else
        if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
            return (fs::path(xdg) / "Perlin").generic_string();
        const char* home = std::getenv("HOME");
        return (fs::path(home ? home : ".") / ".local" / "share" / "Perlin").generic_string();
#endif
#endif // PERLIN_UWP
    }

    std::string RelocateIosDataPath(const std::string& old, const std::string& root) {
        // App updates can change the container UUID while preserving Documents.
        if (!old.starts_with("/var/mobile/Containers/Data/Application/") &&
            !old.starts_with("/private/var/mobile/Containers/Data/Application/"))
            return old;
        const auto container = old.find("/Application/") + sizeof("/Application/") - 1;
        const auto documents = old.find('/', container);
        if (documents == std::string::npos || documents == container ||
            old.compare(documents, 11, "/Documents/") != 0)
            return old;
        const fs::path relative(old.substr(documents + 11));
        if (relative.empty() || relative.is_absolute())
            return old;
        for (const auto& part : relative)
            if (part == "..")
                return old;
        const auto candidate = fs::path(root) / relative;
        std::error_code ec;
        return fs::is_regular_file(candidate, ec) ? candidate.generic_string() : old;
    }

    void EnsureDir(const std::string& dir) {
        std::error_code ec;
        fs::create_directories(dir, ec);
    }
}
