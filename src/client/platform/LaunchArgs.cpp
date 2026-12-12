#include "client/platform/LaunchArgs.hpp"
#include "client/services/discord/DiscordRpc.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace perlin {
    namespace {
        void PrintHelp() {
            std::printf(
                "Perlin options:\n"
                "  --join <host:port>   server to join\n"
                "  --name <name>        offline player name\n"
                "  --skin <png>         skin image (64x32, 64x64 or 128x128)\n"
                "  --cape <png>         cape image (64x32)\n"
                "  --slim               slim (Alex) arms for the skin\n"
                "  --login              sign in with a Microsoft/Xbox account (remembered afterwards)\n"
                "  --offline            skip the saved Microsoft login for this run\n"
                "  --hidden             run without showing or focusing the game window\n"
                "  --control-port <n>   enable localhost developer HTTP controls\n"
                "  --headless           render offscreen without creating a window (desktop)\n"
                "  --replay <file>      open a replay automatically\n"
                "  --export             export replay with default settings and quit\n"
                "  --export-config <json>  export replay using a settings file and quit\n"
                "  --keep-running       remain running after automatic export\n"
                "  --headless-timeout <seconds>  quit with status 124 on timeout\n"
                "  --logout             forget the saved Microsoft login\n"
                "  --nethernet          connect over NetherNet (only supported transport)\n"
                "  --tls                use https for the NetherNet signaling requests\n"
                "  --stun <urls>        comma separated STUN servers for NetherNet\n"
                "  --profile          enable CPU/GPU profiling and paced frame statistics (normal rendering)\n"
                "  --profile-views    detailed GPU view profiling (may disable rendering optimizations)\n"
                "  --frame-stats <s>  report paced FPS and frame times every 1..300 seconds\n"
                "  --benchmark [secs]   fly through a fixed world, write the frame times and quit\n"
                "  --benchmark-seed <n> world seed for the benchmark (default 8675309)\n"
                "  --benchmark-out <f>  where the benchmark json goes (default <data>/benchmarks)\n"
                "  --benchmark-warmup <secs>  seconds before recording starts (default 10)\n"
                "  --benchmark-path <flight|still>  fly the circle, or hold the start pose to time\n"
                "                       rendering alone once the warm-up has loaded the world\n"
                "  --benchmark-commands <c;c|@file>  chat commands to run once the benchmark starts\n"
                "  --renderdoc          load RenderDoc in-process (F12 captures, attach from the RenderDoc UI)\n");
        }

        std::string ReadBenchmarkCommands(const std::string& source) {
            if (!source.starts_with('@'))
                return source;
            std::ifstream input(source.substr(1));
            std::stringstream text;
            text << input.rdbuf();
            std::string commands = text.str();
            std::replace(commands.begin(), commands.end(), '\n', ';');
            return commands;
        }

        void ValidateLaunchArgs(const LaunchArgs& args) {
            if ((args.exportRequested && args.replayPath.empty()) ||
                (!args.replayPath.empty() && !args.server.empty()) ||
                (args.headlessTimeout > 0 && !args.headless)) {
                std::fprintf(stderr, "Invalid replay/headless option combination\n");
                std::exit(2);
            }
#if defined(__EMSCRIPTEN__) || defined(PERLIN_MOBILE)
            if (args.headless || !args.replayPath.empty()) {
                std::fprintf(stderr, "Batch launch options require a desktop build\n");
                std::exit(2);
            }
#endif
        }
    }

    LaunchArgs ParseLaunchArgs(int argc, char** argv) {
        LaunchArgs args;
        if (std::getenv("PERLIN_PREVIEW_SHOT") && !std::getenv("PERLIN_PREVIEW_VISIBLE"))
            args.hidden = true;
        for (int i = 1; i < argc; i++) {
            const std::string arg = argv[i];
            const auto profileArg = diagnostics::ParseProfileArg(args.profile, i, argc, argv);
            if (profileArg == diagnostics::ProfileArgResult::Consumed)
                continue;
            if (profileArg == diagnostics::ProfileArgResult::Invalid) {
                std::fprintf(stderr, "Invalid --frame-stats interval (expected 1..300 seconds)\n");
                std::exit(2);
            }

            if (arg.starts_with("perlin://")) {
                args.server = discord::ServerFromUrl(arg);
                continue;
            }
            if (arg.starts_with("discord-"))
                continue;
            if (arg == "--java-experiment") // Compatibility with old launch scripts.
                continue;
            if (arg == "--join" && i + 1 < argc)
                args.server = argv[++i];
            else if (arg == "--name" && i + 1 < argc)
                args.playerName = argv[++i];
            else if (arg == "--skin" && i + 1 < argc)
                args.skin = argv[++i];
            else if (arg == "--cape" && i + 1 < argc)
                args.cape = argv[++i];
            else if (arg == "--slim")
                args.slimArms = true;
            else if (arg == "--login")
                args.login = true;
            else if (arg == "--offline")
                args.offline = true;
            else if (arg == "--headless") {
                args.headless = true;
                args.hidden = true;
            } else if (arg == "--replay" && i + 1 < argc)
                args.replayPath = argv[++i];
            else if (arg == "--export-config" && i + 1 < argc) {
                args.exportConfig = argv[++i];
                args.exportRequested = true;
            } else if (arg == "--export")
                args.exportRequested = true;
            else if (arg == "--keep-running")
                args.keepRunning = true;
            else if (arg == "--headless-timeout" && i + 1 < argc) {
                char* end = nullptr;
                args.headlessTimeout = std::strtod(argv[++i], &end);
                if (!end || *end || !(args.headlessTimeout > 0) || args.headlessTimeout > 8640000) {
                    std::fprintf(stderr, "Invalid headless timeout\n");
                    std::exit(2);
                }
            } else if (arg == "--replay" || arg == "--export-config" || arg == "--headless-timeout") {
                std::fprintf(stderr, "Missing option value: %s\n", arg.c_str());
                std::exit(2);
            } else if (arg == "--hidden")
                args.hidden = true;
            else if (arg == "--control-port" && i + 1 < argc) {
                const std::string port = argv[++i];
                char* end = nullptr;
                const long value = std::strtol(port.c_str(), &end, 10);
                if (!end || *end || value < 1024 || value > 65535) {
                    std::fprintf(stderr, "Invalid control port (expected 1024..65535)\n");
                    std::exit(2);
                }
                args.controlPort = static_cast<int>(value);
            } else if (arg == "--nethernet")
                args.transport = "nethernet";
            else if (arg == "--logout")
                args.logout = true;
            else if (arg == "--tls")
                args.secure = true;
            else if (arg == "--accept-eula")
                args.acceptEula = true;
            else if (arg == "--stun" && i + 1 < argc)
                args.stun = argv[++i];
            else if (arg == "--benchmark") {
                args.benchmarkSeconds = 60.0;
                if (i + 1 < argc && std::isdigit(static_cast<unsigned char>(argv[i + 1][0])))
                    args.benchmarkSeconds = std::max(5.0, std::atof(argv[++i]));
            } else if (arg == "--benchmark-seed" && i + 1 < argc)
                args.benchmarkSeed = std::strtoull(argv[++i], nullptr, 10);
            else if (arg == "--benchmark-out" && i + 1 < argc)
                args.benchmarkOut = argv[++i];
            else if (arg == "--benchmark-warmup" && i + 1 < argc)
                args.benchmarkWarmup = std::max(0.0, std::atof(argv[++i]));
            else if (arg == "--benchmark-commands" && i + 1 < argc) {
                args.benchmarkCommands = ReadBenchmarkCommands(argv[++i]);
            } else if (arg == "--benchmark-path" && i + 1 < argc)
                args.benchmarkStill = std::string(argv[++i]) == "still";
            else if (arg == "--help" || arg == "-h") {
                PrintHelp();
                std::exit(0);
            }
        }
        ValidateLaunchArgs(args);
        return args;
    }
}
