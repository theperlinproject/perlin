#pragma once
#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    struct bedrock::InventoryState::InventoryMover {
        InventoryState& items;
        proto::ItemStackRequest& request;
        bool QuickMove(int src, const std::vector<std::pair<int, int>>& ranges);
        void CraftPrelude(session::ItemStackInfo outInfo, const proto::ItemV4& outRaw, uint32_t recipeId,
                          bool workbench, uint8_t crafts = 1);
        bool Move(int src, int dst, int n);

        bool Swap(int a, int b);
    };

    namespace bedrock::actions {
        int ArmorSlotOf(const std::string& full);
        bool OffhandAllowed(const std::string& full);
        const std::vector<uint8_t>* NbtOf(const proto::ItemV4& item);
        bool LockedInSlot(const proto::ItemV4& raw);
        uint8_t LegacyActionId(proto::ItemStackRequestActionsEntryTypeId id);
        int CraftGridAddress(bool workbench, int cell);
    }

}
