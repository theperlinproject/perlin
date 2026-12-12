#pragma once
#include <string>
#include <string_view>
#ifndef PERLIN_VERSION
#define PERLIN_VERSION "unknown"
#endif
#ifndef PERLIN_BUILD_CHANNEL
#define PERLIN_BUILD_CHANNEL "dev"
#endif
#ifndef PERLIN_TITLE_COMMIT
#define PERLIN_TITLE_COMMIT ""
#endif
namespace perlin::build {
    inline std::string WindowTitle(std::string_view version, std::string_view channel,
                                   std::string_view commit = {}) {
        std::string ref;
        if (!commit.empty())
            ref = std::string(commit.substr(0, 6)) + "/";
        ref += channel.empty() ? "dev" : channel;
        return "Perlin " + std::string(version) + " (" + ref + ")";
    }
}
