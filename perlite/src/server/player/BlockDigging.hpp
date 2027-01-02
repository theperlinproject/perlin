#pragma once
#include "server/blocks/BlockWorld.hpp"

#include <string>

namespace perlin::server {
    namespace player {
        struct Digging;
    }
    class BlockBreaking;
    class BlockTouches;
    class Fire;
    class PlayerList;
    class Session;

    // The cracks in a block while a player digs, and the end of it.
    class BlockDigging {
    public:
        BlockDigging(const BlockWorld& blocks, const BlockTouches& touches, const PlayerList& players,
                     BlockBreaking& breaking, Fire& fire);

        // A hit on a block puts out the fire on that face and leaves the block. False without a fire.
        bool Extinguish(Session& who, const BlockPos& at, int face);
        void Start(Session& who, const BlockPos& at, int face);
        void Stop(Session& who);
        void Finish(Session& who, const BlockPos& at);
        // One tick: bits fly off the block, and the cracks follow the tool, the effects and the block.
        void Update(Session& who);

    private:
        double ProgressPerTick(const Session& who, const std::string& block) const;
        void ShowCracks(int event, const BlockPos& at, int data) const;
        void ShowPunch(player::Digging& digging) const;

        const BlockWorld& blocks;
        const BlockTouches& touches;
        const PlayerList& players;
        BlockBreaking& breaking;
        Fire& fire;
    };
}
