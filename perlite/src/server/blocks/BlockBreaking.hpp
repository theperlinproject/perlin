#pragma once
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/LevelBlocks.hpp"

namespace perlin::server {
    class BlockDrops;
    class Containers;
    class Equipment;
    class GameRules;
    class PlayerList;
    class PluginEvents;
    class Session;
    class Support;

    // A player finishes breaking a block.
    class BlockBreaking {
    public:
        BlockBreaking(LevelBlocks& blocks, const BlockRuleTable& table, BlockDrops& drops,
                      Containers& containers, Support& support, const GameRules& rules,
                      const PlayerList& players, PluginEvents& events, Equipment& equipment);

        // False when the block stays.
        bool Break(Session& by, const BlockPos& at);

    private:
        bool MayBreak(const Session& by, uint16_t block, const std::string& name) const;

        LevelBlocks& blocks;
        const BlockRuleTable& table;
        BlockDrops& drops;
        Containers& containers;
        Support& support;
        const GameRules& rules;
        const PlayerList& players;
        PluginEvents& events;
        Equipment& equipment;
    };
}
