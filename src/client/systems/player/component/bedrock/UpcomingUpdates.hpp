#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/player/component/bedrock/PredictedTick.hpp"
#include "world/movement/MovementEffects.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace perlin::movement {
    // What the server sent for the ticks that are not predicted yet.
    struct UpcomingUpdates {
        size_t failedFrames = 0;
        std::vector<session::MotionUpdate> motion;
        std::vector<session::ServerMotion> teleports;
        std::vector<physics::bds::MovementEffect> movementEffects;
        std::vector<session::EffectUpdate> effects;
        std::vector<session::AttributeUpdate> attributes;
        // A velocity stamped up to the last teleport belongs to the place the player left.
        std::optional<uint64_t> lastTeleport;

        std::optional<session::ServerMotion> takeTeleport(uint64_t tick);
        std::optional<std::array<double, 3>> takeMotion();
    };
}
