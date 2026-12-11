#pragma once

#include <cstdint>
#include <string_view>

namespace perlin::java {
    enum class Version : uint32_t { Release189 = 47, Release1122 = 340, Release1201 = 763 };

    struct VersionProfile {
        Version version;
        std::string_view name;
        uint32_t clientboundPlayCount;
        uint32_t serverboundPlayCount;
        bool stable;
    };

    inline constexpr VersionProfile kVersion189{Version::Release189, "1.8.9", 74, 26, true};
    inline constexpr VersionProfile kVersion1122{Version::Release1122, "1.12.2", 80, 33, false};

    extern const VersionProfile kVersion1201;

    const VersionProfile* FindVersion(Version version);
    bool RegisteredPlay(Version version, uint32_t id, bool clientbound);
}
