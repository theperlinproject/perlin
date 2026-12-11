#pragma once

#include "protocol/Packets.hpp"
#include "world/movement/PerlinStatusEffect.hpp"

#include <cstdint>
#include <vector>

namespace perlin {
    struct MovementSpeedEffect {
        int32_t level = 0;
        bool owned = false;

        bool Sync(std::vector<proto::PlayerAttributesEntryModifiersEntry>& modifiers,
                  const physics::bds::EffectSpeedModifier& effect, int32_t nextLevel);
    };
}
