#pragma once
#include "server/blocks/BlockWorld.hpp"
#include "world/container/ContainerBehaviour.hpp"

#include <span>

namespace perlin::server {
    class BlockRuleTable;
    class PlayerList;
    struct WorldClock;

    // A beacon on one to four layers of metal or gems. Every four seconds it gives the players
    // around it the powers that were paid for, while nothing shuts out its light.
    class BeaconBehaviour final : public ContainerBehaviour {
    public:
        static constexpr int kMostLayers = 4;

        BeaconBehaviour(const BlockWorld& blocks, const BlockRuleTable& rules, const PlayerList& players,
                        const WorldClock& clock);

        ContainerNews Tick(BlockContainer& c) override;
        bool WriteActor(nbt::Writer& w, const BlockContainer& c) const override;
        void Save(const BlockContainer& c, nbt::Value& out) const override;
        void Load(BlockContainer& c, const nbt::Value& in) const override;

        // The first layer that offers the power, or nothing for any other effect.
        static int LayerOf(int effect);
        // Whether a beacon with this many layers sells these powers. No second power is 0.
        static bool Offers(int layers, int primary, int secondary);
        static bool Takes(const ItemStack& payment);

        int LayersBelow(const BlockPos& beacon) const;

    private:
        bool SeesTheSky(const BlockPos& beacon) const;
        void GivePowers(const BlockContainer& c) const;
        void Sound(const BlockPos& at, const char* sound) const;

        const BlockWorld& blocks;
        const BlockRuleTable& rules;
        const PlayerList& players;
        const WorldClock& clock;
    };
}
