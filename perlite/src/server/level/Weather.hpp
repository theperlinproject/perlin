#pragma once
#include "world/level/BlockPos.hpp"

#include <cstdint>
#include <random>

namespace perlin::server {
    class Dimensions;
    class GameRules;
    class PlayerList;

    class Weather {
    public:
        enum class Kind : uint8_t { Clear, Rain, Thunder };

        Weather(const GameRules& rules, const Dimensions& dimensions, const PlayerList& players);

        void Tick();
        void Set(Kind kind, int durationTicks);
        // What the saved world was left with.
        void Restore(bool raining, bool thundering);

        bool Raining() const {
            return kind != Kind::Clear;
        }
        bool Thundering() const {
            return kind == Kind::Thunder;
        }
        bool RainAt(int dimension, double x, double y, double z) const;
        // Whether the place is in an overworld biome that never sees rain.
        bool DryAt(const BlockPos& at) const;
        // In water between feet and head, or rained on.
        bool WetAt(int dimension, double x, double feet, double head, double z) const;

    private:
        const GameRules& rules;
        const Dimensions& dimensions;
        const PlayerList& players;
        std::mt19937 rng{std::random_device{}()};
        Kind kind = Kind::Clear;
        int ticksLeft = 0;
    };
}
