#pragma once

#include "client/platform/Application.hpp"

#include <string>

namespace perlin::platform {
    std::string PrepareProcess(int argc, char** argv);
    void StartServices(const LaunchArgs& args, const std::string& dataDir);
    int RunApplication(LaunchArgs args, ApplicationFactory factory);

    void BootMark(const char* message);
    void StartLogging(const std::string& dataDir);
}
