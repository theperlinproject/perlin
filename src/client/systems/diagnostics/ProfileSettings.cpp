#include "client/systems/diagnostics/ProfileSettings.hpp"

#include <cstdio>
#include <utility>

#if defined(_WIN32) && !defined(PERLIN_UWP)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace perlin::diagnostics {
    void ConfigureLaunchProfiling(const ProfileRequest& request) {
        const auto crt = ReadCrtProfileEnvironment();
        auto environment = crt;
#if defined(_WIN32) && !defined(PERLIN_UWP)
        const auto readNative = [](const char* name) -> std::optional<std::string> {
            SetLastError(ERROR_SUCCESS);
            const DWORD capacity = GetEnvironmentVariableA(name, nullptr, 0);
            if (!capacity) {
                if (GetLastError() == ERROR_SUCCESS)
                    return std::string{};
                return {};
            }
            std::string value(capacity, '\0');
            const DWORD size = GetEnvironmentVariableA(name, value.data(), capacity);
            if (size >= capacity)
                return {};
            value.resize(size);
            return value;
        };
        environment.profile = crt.profile || readNative("PERLIN_PROFILE").has_value();
        environment.views = crt.views || readNative("PERLIN_PROFILE_VIEWS").has_value();
        if (auto native = readNative("PERLIN_FRAME_STATS"))
            environment.stats = std::move(native);
#endif
        ConfigureProfile(request, environment);
        const auto& settings = Profile();
        const char* mode = request.mode == ProfileMode::Normal  ? "normal-cli"
                           : request.mode == ProfileMode::Views ? "views-cli"
                                                                : "environment";
        std::printf("[diagnostics] profile_config=v2 profile=%s frame_stats=%g profile_views=%s source=%s "
                    "env_profile=%s env_frame_stats=%s env_profile_views=%s\n",
                    settings.enabled ? "true" : "false", settings.statsSeconds,
                    settings.views ? "true" : "false", mode, environment.profile ? "present" : "absent",
                    environment.stats ? "present" : "absent", environment.views ? "present" : "absent");
        if (settings.invalidStatsEnv)
            std::printf("[diagnostics] invalid PERLIN_FRAME_STATS; using 5 seconds (valid range 1..300)\n");
        std::fflush(stdout);
    }
}
