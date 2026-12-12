#pragma once

#include "util/JavaBorderBounds.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace perlin::physics {
    struct BlockShape;
    struct State;
    class World;
}

namespace perlin::physics::java1201 {
    using PistonCell = std::array<int, 3>;

    struct MovingBlock {
        PistonCell position;
        uint16_t state;
        uint8_t direction;
        bool extending;
        bool source;
        uint8_t tick = 0;
    };

    struct PistonChange {
        PistonCell position;
        uint16_t wire;
        std::optional<MovingBlock> motion;
    };

    struct PistonWorld {
        int bottom;
        int top;
        java::BorderBounds border;
        std::function<uint16_t(PistonCell)> state;
        std::function<std::optional<MovingBlock>(PistonCell)> motion;
    };

    std::vector<PistonChange> PlanPiston(const PistonWorld& world, PistonCell base, bool adhesive,
                                         uint8_t action, uint8_t direction);

    BlockShape PistonCollision(const MovingBlock& block);
    void PushPlayer(State& player, const World& world, std::span<const MovingBlock> blocks);
}
