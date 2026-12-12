#include "client/application/Perlin.hpp"
#include "client/platform/EmbeddedProvider.hpp"
#include "client/platform/LaunchArgs.hpp"
#include "client/platform/Startup.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/renderer/chunk/MeshBench.hpp"
#include "util/Paths.hpp"

#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace {
    std::unique_ptr<perlin::Application> MakeApplication(const perlin::LaunchArgs& args) {
        return std::make_unique<perlin::Perlin>(args);
    }

    void TraceBoot(const char* message) {
        if (!std::getenv("PERLIN_BOOT_TRACE"))
            return;
        std::fprintf(stderr, "[boot-trace] %s\n", message);
        std::fflush(stderr);
    }

    std::optional<int> RunBenchmark(int argc, char** argv) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view option(argv[i]);
            if (option == "--uibench" && i + 1 < argc)
                return perlin::RunUiBench(argv[i + 1], i + 2 < argc ? std::atoi(argv[i + 2]) : 3);
            if (option == "--meshbench") {
                const int radius = i + 1 < argc ? std::atoi(argv[i + 1]) : 6;
                const int rounds = i + 2 < argc ? std::atoi(argv[i + 2]) : 3;
                return perlin::RunMeshBench(radius, rounds);
            }
        }
        return std::nullopt;
    }
}

int main(int argc, char** argv) {
    TraceBoot("main reached");
    perlin::paths::RememberExecutablePath(argc > 0 ? argv[0] : nullptr);
    TraceBoot("executable path initialized");

    const std::string_view command = argc > 1 ? argv[1] : "";
    if (argc == 2 && (command == "--help" || command == "-h")) {
        perlin::RegisterEmbeddedResources();
        TraceBoot("embedded provider registered");
        perlin::ParseLaunchArgs(argc, argv);
        return 0;
    }
    if (argc >= 3 && command == "--selftest") {
        perlin::RegisterEmbeddedResources();
        return perlin::selftest::Run(argv[2]);
    }

    const auto dataDir = perlin::platform::PrepareProcess(argc, argv);
    perlin::RegisterEmbeddedResources();
    if (const auto result = RunBenchmark(argc, argv))
        return *result;

    auto args = perlin::ParseLaunchArgs(argc, argv);
    perlin::diagnostics::ConfigureLaunchProfiling(args.profile);
    perlin::platform::StartServices(args, dataDir);
    return perlin::platform::RunApplication(std::move(args), MakeApplication);
}
