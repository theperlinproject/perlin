#pragma once
#include <string>

namespace perlin::paths {
    void RememberExecutablePath(const char* argv0);
    std::string ExePath();
    std::string ExeDir();
    std::string DataDir();
    std::string RelocateIosDataPath(const std::string& old, const std::string& root);
    void EnsureDir(const std::string& dir);
}
