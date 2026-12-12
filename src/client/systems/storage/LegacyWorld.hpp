#pragma once
#include <filesystem>
#include <fstream>
#include <string>

namespace perlin::screen {
    // Older releases stored the external-server backend in this marker. Perlite
    // must never silently modify an externally generated save.
    inline bool IsLegacyExternalWorld(const std::filesystem::path& save) {
        std::ifstream in(save / ".perlin-software");
        std::string backend;
        if (!std::getline(in, backend))
            return false;
        if (!backend.empty() && backend.back() == '\r')
            backend.pop_back();
        return backend == "BDS";
    }
    inline constexpr const char* kLegacyWorldMessage =
        "External-server save preserved; cannot open with Perlite.";
}
