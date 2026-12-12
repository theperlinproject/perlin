#pragma once
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::diagnostics {
    // Resolved once on the main thread, before any renderer or game workers start.
    enum class ProfileMode { Inherit, Normal, Views };
    struct ProfileRequest {
        ProfileMode mode = ProfileMode::Inherit;
        std::optional<double> statsSeconds;
    };
    struct ProfileEnvironment {
        bool profile = false;
        bool views = false;
        std::optional<std::string> stats;
    };
    struct ProfileSettings {
        bool enabled = false;
        bool views = false;
        double statsSeconds = 0;
        bool invalidStatsEnv = false;
    };
    inline std::optional<double> ParseStatsSeconds(const char* text) {
        if (!text || !*text)
            return {};
        char* end = nullptr;
        const double value = std::strtod(text, &end);
        if (end == text || *end || !std::isfinite(value) || value < 1 || value > 300)
            return {};
        return value;
    }
    enum class ProfileArgResult { Unhandled, Consumed, Invalid };
    inline ProfileArgResult ParseProfileArg(ProfileRequest& request, int& i, int argc, char* const* argv) {
        const std::string_view arg(argv[i]);
        if (arg == "--profile" || arg == "--profile-views") {
            request.mode = arg == "--profile" ? ProfileMode::Normal : ProfileMode::Views;
            return ProfileArgResult::Consumed;
        }
        if (arg == "--frame-stats") {
            if (i + 1 >= argc)
                return ProfileArgResult::Invalid;
            auto seconds = ParseStatsSeconds(argv[i + 1]);
            if (!seconds)
                return ProfileArgResult::Invalid;
            request.statsSeconds = *seconds;
            ++i;
            return ProfileArgResult::Consumed;
        }
        return ProfileArgResult::Unhandled;
    }
    inline ProfileSettings ResolveProfileSettings(const ProfileRequest& request,
                                                  const ProfileEnvironment& env) {
        ProfileSettings result;
        result.views = request.mode == ProfileMode::Inherit ? env.views : request.mode == ProfileMode::Views;
        result.enabled = env.profile || result.views || request.mode != ProfileMode::Inherit;
        if (request.statsSeconds) {
            result.statsSeconds = *request.statsSeconds;
        } else if (env.stats) {
            auto seconds = ParseStatsSeconds(env.stats->c_str());
            result.invalidStatsEnv = !seconds;
            result.statsSeconds = seconds.value_or(5.0);
        } else if (result.enabled) {
            // A single --profile or PERLIN_PROFILE flag produces both work timings and paced FPS.
            result.statsSeconds = 5.0;
        }
        return result;
    }
    inline ProfileEnvironment ReadCrtProfileEnvironment() {
        ProfileEnvironment env;
        env.profile = std::getenv("PERLIN_PROFILE") != nullptr;
        env.views = std::getenv("PERLIN_PROFILE_VIEWS") != nullptr;
        if (const char* stats = std::getenv("PERLIN_FRAME_STATS"))
            env.stats = stats;
        return env;
    }
    inline ProfileSettings& ProfileStorage() {
        static ProfileSettings settings = ResolveProfileSettings({}, ReadCrtProfileEnvironment());
        return settings;
    }
    inline void ConfigureProfile(const ProfileRequest& request, const ProfileEnvironment& environment) {
        ProfileStorage() = ResolveProfileSettings(request, environment);
    }
    inline const ProfileSettings& Profile() {
        return ProfileStorage();
    }

    void ConfigureLaunchProfiling(const ProfileRequest& request);
}
