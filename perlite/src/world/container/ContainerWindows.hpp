#pragma once
#include "server/blocks/BlockWorld.hpp"
#include "world/container/ContainerBehaviour.hpp"

#include <memory>
#include <string>

namespace perlin::server {
    class BlockRuleTable;
    class Containers;
    class DroppedItems;
    class PlayerList;
    class PluginEvents;
    class Redstone;
    class Session;
    struct ItemStack;

    // The windows that players have open on the world's containers and stations.
    class ContainerWindows {
    public:
        ContainerWindows(Containers& containers, BlockWorld& blocks, const BlockRuleTable& rules,
                         const PlayerList& players, Redstone& redstone, DroppedItems& items,
                         PluginEvents& events);

        // True when the block has a window; also when a plugin kept it shut.
        bool Open(Session& by, const BlockPos& at, uint16_t block);
        // Puts what the player did in their window into the container.
        void Sync(Session& by);
        // Closes the player's window and gives back what lies in the crafting grid and on the cursor.
        void Close(Session& by);
        // Closes everyone's window on a container that stays.
        void Shut(const BlockPos& at);
        // Closes everyone's window on a container that is gone.
        void Forget(const BlockPos& at);
        // Shows the viewers what changed.
        void Push(BlockContainer& c, ContainerNews news);
        void ToggleCrafterSlot(Session& by, const BlockPos& at, int slot, bool disabled);
        // The layers below the beacon the player looks into, and the powers they paid for.
        int BeaconLayers(const Session& by) const;
        void SetBeacon(Session& by, int primary, int secondary);
        int Viewers(const BlockPos& at) const;

    private:
        bool OpenEnderChest(Session& by, const BlockPos& at, int window);
        bool OpenStation(Session& by, const BlockPos& at, int kind, int window);
        bool OpenBlock(Session& by, const BlockPos& at, int kind, int window);
        // The lid opens for the first viewer and shuts after the last one.
        void MoveLid(const BlockPos& at, int kind, bool opening);

        Containers& containers;
        BlockWorld& blocks;
        const BlockRuleTable& rules;
        const PlayerList& players;
        Redstone& redstone;
        DroppedItems& items;
        PluginEvents& events;
        int lastWindow = 0;
    };
}
