#include "client/platform/Startup.hpp"
#include "client/platform/sdl/AppPlatform_SDL.hpp"
#include "client/services/update/Updater.hpp"
#include "util/GamePerformance.hpp"
#include "util/TaskGroup.hpp"

#include <cstdio>
#include <utility>

namespace perlin::platform {
    int RunApplication(LaunchArgs args, ApplicationFactory factory) {
#ifdef __EMSCRIPTEN__
        // Browser callbacks keep the platform alive after the entry point returns.
        auto* platform = new AppPlatform_SDL(std::move(args), std::move(factory));
        return platform->Initialize() ? 0 : 1;
#else
        const bool headless = args.headless;
        performance::Session performanceSession(!args.hidden);
        AppPlatform_SDL platform(std::move(args), std::move(factory));
        std::printf("[boot] starting the window and renderer\n");
        BootMark("starting the window and renderer");
        if (!platform.Initialize()) {
            BootMark("startup failed");
            std::printf("[boot] startup failed\n");
            return 1;
        }
        BootMark("running");

        platform.Run();
        platform.Shutdown();
        perlin::ProcessTasks().Shutdown();
        if (!headless)
            perlin::update::OnExit();
        return platform.exitCode.load();
#endif
    }
}
