#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace perlin::diagnostics;
namespace {
    int checks = 0;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
    ProfileRequest Parse(std::initializer_list<const char*> args) {
        std::vector<std::string> storage{"Perlin"};
        for (const auto* arg : args)
            storage.emplace_back(arg);
        std::vector<char*> argv;
        for (auto& arg : storage)
            argv.push_back(arg.data());
        ProfileRequest result;
        for (int i = 1; i < static_cast<int>(argv.size()); ++i) {
            CHECK(ParseProfileArg(result, i, static_cast<int>(argv.size()), argv.data()) ==
                  ProfileArgResult::Consumed);
        }
        return result;
    }
    void Invalid(std::initializer_list<const char*> args) {
        std::vector<std::string> storage{"Perlin"};
        for (const auto* arg : args)
            storage.emplace_back(arg);
        std::vector<char*> argv;
        for (auto& arg : storage)
            argv.push_back(arg.data());
        int i = 1;
        ProfileRequest result;
        CHECK(ParseProfileArg(result, i, static_cast<int>(argv.size()), argv.data()) ==
              ProfileArgResult::Invalid);
        CHECK(i == 1 && !result.statsSeconds);
    }
}
int main() {
    auto off = ResolveProfileSettings({}, {});
    CHECK(!off.enabled && !off.views && off.statsSeconds == 0);
    auto normal = ResolveProfileSettings(Parse({"--profile"}), {});
    CHECK(normal.enabled && !normal.views && normal.statsSeconds == 5);
    auto envOnly = ResolveProfileSettings({}, {true, false, {}});
    CHECK(envOnly.enabled && !envOnly.views && envOnly.statsSeconds == 5);
    auto views = ResolveProfileSettings(Parse({"--profile-views"}), {});
    CHECK(views.enabled && views.views && views.statsSeconds == 5);
    auto envViews = ResolveProfileSettings({}, {false, true, {}});
    CHECK(envViews.enabled && envViews.views);
    auto normalOverride = ResolveProfileSettings(Parse({"--profile"}), {true, true, "3"});
    CHECK(normalOverride.enabled && !normalOverride.views && normalOverride.statsSeconds == 3);
    auto lastMode = ResolveProfileSettings(Parse({"--profile", "--profile-views"}), {});
    CHECK(lastMode.enabled && lastMode.views);
    auto stats = ResolveProfileSettings(Parse({"--frame-stats", "2.5"}), {});
    CHECK(!stats.enabled && !stats.views && stats.statsSeconds == 2.5);
    auto cliOverride = ResolveProfileSettings(Parse({"--profile", "--frame-stats", "7"}), {true, true, "2"});
    CHECK(cliOverride.enabled && !cliOverride.views && cliOverride.statsSeconds == 7);
    for (const char* v : {"", "0", "-1", "inf", "nan", "1x", "301", "1e9999", "--profile"}) {
        auto invalid = ResolveProfileSettings({}, {false, false, v});
        CHECK(invalid.invalidStatsEnv && invalid.statsSeconds == 5);
        Invalid({"--frame-stats", v});
    }
    Invalid({"--frame-stats"});
    CHECK(ParseStatsSeconds("1") == 1 && ParseStatsSeconds("300") == 300);
    std::string unknown = "--join";
    char* argv[] = {unknown.data()};
    int i = 0;
    ProfileRequest request;
    CHECK(ParseProfileArg(request, i, 1, argv) == ProfileArgResult::Unhandled && i == 0);
    // Exercise the actual production profiler with no environment flags, using CLI configuration.
    ConfigureProfile(Parse({"--profile", "--frame-stats", "5"}), {});
    CHECK(Profile().enabled && Profile().statsSeconds == 5 && !Profile().views);
    auto& profiler = perlin::frame::Profiler::Get();
    CHECK(profiler.Enabled());
    using Clock = std::chrono::steady_clock;
    for (int frame = 0; frame < 239; ++frame) {
        profiler.Add(perlin::frame::Profiler::Logic, 0.1);
        CHECK(!profiler.FinishFrame(Clock::now() - std::chrono::milliseconds(1)));
    }
    CHECK(profiler.FinishFrame(Clock::now() - std::chrono::milliseconds(1)));
    // A very low frame rate must also produce a report after five seconds.
    CHECK(profiler.FinishFrame(Clock::now() - std::chrono::seconds(6)));
    std::printf("profile_settings_selftest: %d checks passed\n", checks);
}
