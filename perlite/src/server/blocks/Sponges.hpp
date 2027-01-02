#pragma once
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/LevelBlocks.hpp"

namespace perlin::server {
    class BlockDrops;
    class GameRules;
    class PlayerList;
    class Weather;
    struct ServerConfig;

    // A sponge that touches water soaks up what is around it. A wet one dries out at once in the nether,
    // and slowly where it never rains.
    class Sponges {
    public:
        Sponges(LevelBlocks& blocks, const BlockRuleTable& table, const ServerConfig& config,
                const GameRules& rules, const Weather& weather, BlockDrops& drops, const PlayerList& players);

        void OnBlockChanged(const BlockChange& change);
        // The random tick of a wet sponge.
        void DryInHeat(const BlockPos& at);

    private:
        bool HasWater(const BlockPos& at) const;
        void Soak(const BlockPos& at);
        // Takes the water out of the cell. False when there is none.
        bool Drain(const BlockPos& at);
        void Dry(const BlockPos& at);

        LevelBlocks& blocks;
        const BlockRuleTable& table;
        const ServerConfig& config;
        const GameRules& rules;
        const Weather& weather;
        BlockDrops& drops;
        const PlayerList& players;
        bool drying = false; // a sponge that dries does not soak again at once
    };
}
