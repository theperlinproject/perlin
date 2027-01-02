#include "client/systems/player/component/bedrock/UpcomingUpdates.hpp"

#include <algorithm>
#include <utility>

namespace perlin::movement {
    std::optional<session::ServerMotion> UpcomingUpdates::takeTeleport(uint64_t tick) {
        std::optional<session::ServerMotion> due;
        std::erase_if(teleports, [&](const auto& teleport) {
            if (teleport.tick >= tick) {
                return false;
            }
            due = teleport;
            return true;
        });
        return due;
    }

    std::optional<std::array<double, 3>> UpcomingUpdates::takeMotion() {
        const auto due = std::exchange(motion, {});
        return due.empty() ? std::nullopt : std::optional(due.back().velocity);
    }
}
