#pragma once
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/LevelBlocks.hpp"
#include "world/level/block/Blocks.hpp"

#include <optional>
#include <random>
#include <string>

namespace perlin::server {
    class BlockDrops;
    class Dimensions;
    class GameRules;
    class PlayerList;
    class Sponges;
    class Weather;
    struct WorldClock;
    struct ServerConfig;

    // Each tick a few random blocks in every section around the players change by themselves: crops
    // grow, saplings become trees, grass spreads, leaves decay, copper ages.
    class RandomTicks {
    public:
        RandomTicks(const ServerConfig& config, const Dimensions& dimensions, const PlayerList& players,
                    LevelBlocks& blocks, const BlockRuleTable& table, const GameRules& rules,
                    const Weather& weather, const WorldClock& clock, BlockDrops& drops, Sponges& sponges);

        void Tick();
        bool Till(const BlockPos& at, bool& wear);
        bool Fertilize(const BlockPos& at, bool creative);
        void OnBlockChanged(const BlockChange& change);

    private:
        void TickBlock(const BlockPos& at, uint16_t block);
        bool GrowthLight(const BlockPos& at) const;
        int GrowthInterval(const BlockPos& at, uint16_t block) const;
        bool SetGrowth(const BlockPos& at, uint16_t block, int age);
        bool GrowPitcher(const BlockPos& at, uint16_t block);
        void GrowCrop(const BlockPos& at, uint16_t block);
        void GrowStem(const BlockPos& at, uint16_t block);
        void DryFarmland(const BlockPos& at, uint16_t block);
        bool RipenPropagule(const BlockPos& at, uint16_t block);
        bool LeafAreaReady(const BlockPos& at, int radius) const;
        void GrowSapling(const BlockPos& at, uint16_t block);
        void SpreadGrass(const BlockPos& at, uint16_t block);
        void GrowColumn(const BlockPos& at, uint16_t block);
        void DecayLeaves(const BlockPos& at, uint16_t block);
        void GrowKelp(const BlockPos& at, uint16_t block);
        // The water that was there stays around the block.
        void GrowInto(const BlockPos& at, uint16_t block);
        void AgeCopper(const BlockPos& at, uint16_t block);
        void GrowAmethyst(const BlockPos& at);
        // Adds one to a number state below `limit`, one time in `oneIn`.
        void Raise(const BlockPos& at, uint16_t block, const char* state, int limit, int oneIn);
        bool GrowTree(const BlockPos& at, std::string wood);
        // The low corner of four such saplings that stand together.
        std::optional<BlockPos> SaplingSquare(const BlockPos& at, uint16_t sapling) const;

        bool Chance(int oneIn);
        // A block outside the loaded world counts as one that nothing passes.
        const BlockRules& RulesAt(const BlockPos& at) const;
        bool IsAir(const BlockPos& at) const {
            return blocks.Read(at) == BlockRegistry::kAir;
        }

        const ServerConfig& config;
        const Dimensions& dimensions;
        const PlayerList& players;
        LevelBlocks& blocks;
        const BlockRuleTable& table;
        const GameRules& rules;
        const Weather& weather;
        const WorldClock& clock;
        BlockDrops& drops;
        Sponges& sponges;
        uint32_t betaState;
        std::mt19937 rng{std::random_device{}()};
    };
}
