#pragma once
#include <cstdint>
#include <string>
#include "client/systems/diagnostics/ProfileSettings.hpp"

namespace perlin {
    struct LaunchArgs {
        std::string server;
        std::string playerName;
        std::string skin;
        std::string cape;
        bool slimArms = false;
        bool login = false;
        bool offline = false;
        std::string transport;
        bool logout = false;
        bool secure = false;
        bool acceptEula = false;
        std::string stun;
        bool hidden = false;
        bool headless = false;
        bool exportRequested = false;
        bool keepRunning = false;
        std::string replayPath;
        std::string exportConfig;
        double headlessTimeout = 0;
        int controlPort = 0;
        double benchmarkSeconds = 0;
        uint64_t benchmarkSeed = 0;
        std::string benchmarkOut;
        double benchmarkWarmup = -1;
        bool benchmarkStill = false;
        std::string benchmarkCommands;
        diagnostics::ProfileRequest profile;
    };

    LaunchArgs ParseLaunchArgs(int argc, char** argv);
}
