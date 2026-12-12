#include "client/platform/Startup.hpp"
#include "client/platform/crash/CrashHandler.hpp"
#include "client/services/discord/DiscordRpc.hpp"
#include "client/services/update/Updater.hpp"
#include "client/systems/diagnostics/SampleProfiler.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/Paths.hpp"
#include "util/Platform.hpp"
#include "util/Relaunch.hpp"
#include "util/TaskGroup.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>

#if defined(__GLIBC__)
#include <malloc.h>
#endif
#if defined(__ANDROID__)
#include <dlfcn.h>
#include <sys/system_properties.h>
#endif
#if defined(_WIN32) && !defined(PERLIN_UWP)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
// Driver-level hybrid-GPU preferences; the OS/user adapter choice still wins.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}
#endif

namespace perlin::platform {
    namespace {
        void AttachParentConsole() {
#if defined(_WIN32) && !defined(PERLIN_UWP)
            HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
            DWORD mode = 0;
            const bool isConsole = out && out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode);
            if (isConsole && AttachConsole(ATTACH_PARENT_PROCESS)) {
                FILE* f = nullptr;
                freopen_s(&f, "CONOUT$", "w", stdout);
                freopen_s(&f, "CONOUT$", "w", stderr);
            }
#endif
            setvbuf(stdout, nullptr, _IONBF, 0);
        }

#if defined(__ANDROID__)
        std::string AndroidProperty(const char* name) {
            char value[PROP_VALUE_MAX] = {};
            return __system_property_get(name, value) > 0 ? std::string(value) : std::string();
        }

        void LogAndroidDevice() {
            Dl_info self{};
            dladdr(reinterpret_cast<void*>(&LogAndroidDevice), &self);
            std::printf("[boot] native library %s\n", self.dli_fname ? self.dli_fname : "?");
            std::printf("[boot] device %s %s (%s), Android %s (API %s), %s, %u cores\n",
                        AndroidProperty("ro.product.manufacturer").c_str(),
                        AndroidProperty("ro.product.model").c_str(),
                        AndroidProperty("ro.board.platform").c_str(),
                        AndroidProperty("ro.build.version.release").c_str(),
                        AndroidProperty("ro.build.version.sdk").c_str(),
                        AndroidProperty("ro.product.cpu.abi").c_str(), std::thread::hardware_concurrency());
        }
#endif
    }

    std::string PrepareProcess(int argc, char** argv) {
#if defined(__GLIBC__)
        mallopt(M_ARENA_MAX, 2);
        mallopt(M_MMAP_THRESHOLD, 256 * 1024);
        mallopt(M_TRIM_THRESHOLD, 512 * 1024);
#endif
        BootMark("main reached");
        if (std::getenv("PERLIN_SAMPLE_ALL"))
            perlin::StartSampleProfiler();
        perlin::RememberCommandLine(argc, argv);
        AttachParentConsole();
        const std::string dataDir = perlin::paths::DataDir();
        perlin::paths::EnsureDir(dataDir);
        StartLogging(dataDir);
#if defined(__ANDROID__) || defined(__GLIBC__) || (defined(_WIN32) && !defined(PERLIN_UWP))
        InstallCrashHandler(dataDir);
#endif
#if defined(__ANDROID__)
        LogAndroidDevice();
#else
        std::printf("[boot] exe dir %s\n", perlin::paths::ExeDir().c_str());
#endif
        if (perlin::gfxdebug::WantsRenderDoc(argc, argv)) {
            perlin::paths::EnsureDir(dataDir + "/captures");
            perlin::gfxdebug::LoadRenderDoc(dataDir + "/captures");
        }
        if (const char* tool = perlin::gfxdebug::Attached())
            std::printf("[perlin] %s is attached: single device, no pipeline cache, no failure records\n",
                        tool);
        return dataDir;
    }

    void StartServices(const LaunchArgs& args, const std::string& dataDir) {
#if defined(__ANDROID__)
        std::printf("[android] abi=%s pointer_bits=%zu wasm_runtime=%s\n", perlin::platform::kAndroidAbi,
                    sizeof(void*) * 8, perlin::platform::kAndroidArm32 ? "wasm3" : "WasmEdge");
        std::fflush(stdout);
#endif
#ifndef __EMSCRIPTEN__
        if (!args.headless)
            perlin::ProcessTasks().Run([] {
                const std::string exe = perlin::paths::ExePath();
                perlin::discord::RegisterUrlScheme("perlin", exe);
                perlin::discord::RegisterLaunch("1568359857915039784", exe);
            });
#endif
        std::printf("[boot] embedded resources registered\n");
        if (kOs == Os::Web || !args.headless)
            update::OnStartup();
        perlin::paths::EnsureDir(dataDir + "/texturepacks");
        perlin::paths::EnsureDir(dataDir + "/shaderpacks");
        const std::time_t now = std::time(nullptr);
        char stamp[64];
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
        std::printf("[perlin] starting %s, data dir %s, log %s/perlin.log\n", stamp, dataDir.c_str(),
                    dataDir.c_str());
    }
}
