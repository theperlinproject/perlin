#pragma once
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace perlin::entity {
    inline bool HiddenByMetadata(uint64_t flags, float scale) {
        constexpr uint64_t invisible = 1ull << 5;
        return (flags & invisible) != 0 || !std::isfinite(scale) || scale <= 0.0f;
    }
    inline bool RenderHiddenEquipment(uint64_t flags, float scale, bool hasEquipment, bool spectator) {
        constexpr uint64_t invisible = 1ull << 5;
        return (flags & invisible) != 0 && std::isfinite(scale) && scale > 0.0f && hasEquipment && !spectator;
    }
    // The dedicated always-show byte uses 0xff as an unchanged sentinel.
    inline std::optional<bool> DecodeAlwaysShowName(int64_t value) {
        if (value < -128 || value > 255 || value == -1 || value == 255)
            return std::nullopt;
        return value != 0;
    }
    inline bool NameAllowedByMetadata(uint64_t flags, float scale, bool isPlayer,
                                      std::optional<bool> alwaysShow = std::nullopt) {
        constexpr uint64_t invisible = 1ull << 5, alwaysShowFlag = 1ull << 15;
        if (!std::isfinite(scale) || scale < 0.0f)
            return false;
        if (!HiddenByMetadata(flags, scale))
            return true;
        // An invisible model can intentionally carry an always-visible hologram.
        // Do not expose an invisible player's name, even with the legacy flag set.
        return !(isPlayer && (flags & invisible)) && alwaysShow.value_or((flags & alwaysShowFlag) != 0);
    }
    inline bool AcceptNameTagUpdate(std::string_view text, bool playerSpawn) {
        return !playerSpawn || !text.empty();
    }
    inline std::string_view NameTagText(bool isPlayer, bool nameTagKnown, std::string_view nameTag,
                                        std::string_view username) {
        return nameTagKnown || !nameTag.empty() || !isPlayer ? nameTag : username;
    }
}
