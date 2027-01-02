#pragma once
#include <cstdint>
#include <string_view>

namespace perlin {
    enum class VineFamily : uint8_t { None, Weeping, Twisting, Cave };

    constexpr VineFamily VineFamilyOf(std::string_view name) {
        if (name.starts_with("minecraft:weeping_vines"))
            return VineFamily::Weeping;
        if (name.starts_with("minecraft:twisting_vines"))
            return VineFamily::Twisting;
        if (name.starts_with("minecraft:cave_vines"))
            return VineFamily::Cave;
        return VineFamily::None;
    }

    // The last block of a vine has the "down" texture of blocks.json and the others have the "side" one.
    constexpr bool IsVineTip(VineFamily vine, VineFamily above, VineFamily below) {
        return vine != VineFamily::None && vine != (vine == VineFamily::Twisting ? above : below);
    }
}
