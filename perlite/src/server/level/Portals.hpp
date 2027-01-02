#pragma once
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/LevelBlocks.hpp"

#include <optional>
#include <string>
#include <vector>

namespace perlin::server {
    class Dimensions;
    class DragonFight;
    class GameRules;
    class PlayerList;
    class Presence;
    class Session;
    class WorldSpawn;

    // Nether and end portals: lighting them, and the trips through them.
    class Portals {
    public:
        Portals(LevelBlocks& blocks, const BlockRuleTable& table, Dimensions& dimensions,
                const PlayerList& players, const GameRules& rules, const WorldSpawn& spawn,
                DragonFight& fight, Presence& presence);

        // Fills a nether portal frame around the block. False when there is none.
        bool Light(const BlockPos& at);
        // Fire inside a frame lights it, and a portal goes out when its frame or surface is broken.
        void OnBlockChanged(const BlockChange& change);
        void Tick();

        // The portals of a world are kept in portals.txt, so that a trip finds the portal it made.
        void Load(const std::string& directory);
        void Save(const std::string& directory) const;

    private:
        struct Frame {
            BlockPos corner; // the lowest block of the opening
            int axis = 0;    // 0 along x, 1 along z
            int width = 2, height = 3;

            BlockPos Inside(int across, int up) const {
                return axis == 0 ? corner.Offset(across, up, 0) : corner.Offset(0, up, across);
            }
        };

        bool IsPortal(const BlockPos& at) const;
        // Whether the portal around the block still fills a whole frame.
        bool Stands(const BlockPos& inside) const;
        void Collapse(const BlockPos& inside);
        std::optional<Frame> Measure(const BlockPos& inside, int axis) const;
        void Fill(const Frame& frame);
        std::optional<Frame> Known(const BlockPos& nearby, int reach);
        std::optional<Frame> Search(const BlockPos& nearby, int reach);
        Frame Build(const BlockPos& nearby);
        void BuildEndPlatform();
        // Asks for the chunks a trip needs. The trip waits until they are there.
        bool TargetReady(const Session& who, bool toEnd);
        void Travel(Session& who);
        void TravelToEnd(Session& who);
        void Stand(Session& who);

        LevelBlocks& blocks;
        const BlockRuleTable& table;
        Dimensions& dimensions;
        const PlayerList& players;
        const GameRules& rules;
        const WorldSpawn& spawn;
        DragonFight& fight;
        Presence& presence;
        std::vector<Frame> frames;
        bool changing = false; // a portal is being filled or is going out
    };
}
