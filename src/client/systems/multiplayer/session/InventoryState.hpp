#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/multiplayer/InventoryTransactions.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/multiplayer/ItemCooldowns.hpp"
#include "client/systems/multiplayer/RecipeUnlocks.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace perlin::session {
    struct InventoryState {
        void ResetRevisions();

        std::atomic<bool> legacyInventory{false};
        std::vector<proto::ItemV4> legacyDrops;

        proto::ItemV4 inventoryRaw[36];

        proto::ItemV4 extraRaw[20];
        proto::ItemV4 horseRaw[17];
        int horseWindow = -1;
        proto::ItemV4 chestRaw[54];
        // Contents a server sent for a container window before (or between) its ContainerOpen.
        // Some servers send InventoryContent first; the open would otherwise wipe it.
        struct PendingWindow {
            std::map<int, proto::ItemV4> slots;
            int size = 0;
            std::chrono::steady_clock::time_point at;
        };
        std::map<int, PendingWindow> pendingWindows;
        int chestWindow = -1;
        bool chestJustOpened = false;
        proto::ContainerSlotType chestSlotType = proto::ContainerSlotType::Container;
        // Session of the open 26.70 virtual container (VirtualContainerOpen), closed with
        // VirtualContainerClose instead of ContainerClose; set when the server asked to close it.
        std::optional<uint64_t> virtualContainerSession;
        bool virtualCloseRequested = false;
        std::chrono::steady_clock::time_point serverAt[36]{};
        struct RecipeIngredientInfo {
            bool empty = true;
            std::string name, tag;
            int meta = 0;
        };
        struct RecipeInfo {
            bool shaped = false;
            bool alwaysUnlocked = true;
            std::string id;
            int w = 0, h = 0;
            std::vector<RecipeIngredientInfo> in;
            proto::ItemV4 out;
            ItemStackInfo outInfo;
            uint32_t netId = 0;
        };
        std::vector<RecipeInfo> recipes;
        perlin::recipes::Unlocks recipeUnlocks;

        std::map<int32_t, std::string> summaries;
        struct InvSnapshot {
            InventoryView view;
            proto::ItemV4 raw[36];
            proto::ItemV4 extra[20];
            proto::ItemV4 chest[54];
            proto::ItemV4 horse[17];
            uint64_t containerGeneration = 0, stateRevision = 0;
            perlin::inventory::PredictionJournal<inventory::kTotal> journal;
            const proto::ItemV4& Raw(int address) const;
            const ItemStackInfo& Info(int address) const;
        };
        uint64_t containerGeneration = 0;

        std::map<int32_t, InvSnapshot> snapshots;
        // Authoritative write generations distinguish even byte-identical
        // corrections from unrelated slot/category updates during a send.
        uint64_t itemStateRevision = 0;
        std::array<uint64_t, inventory::kTotal> itemSlotRevisions{};
        std::map<std::string, uint64_t, std::less<>> itemCooldownRevisions;

        int craftedRecipe = -1;
        std::atomic_flag pumping = ATOMIC_FLAG_INIT;
        std::deque<std::function<bool(proto::ItemStackRequest&)>> queue;
        bool closeWanted = false;
        std::map<int32_t, std::chrono::steady_clock::time_point> inFlight;

        bool inventoryOpen = false, serverClosedInventory = false, workbenchOpen = false,
             workbenchJustOpened = false;
        bool horseJustOpened = false;
        int inventoryWindow = 0;
        proto::WindowType inventoryWindowType = proto::WindowType::Inventory;
        proto::WindowType serverCloseWindowType = proto::WindowType::None;
        std::optional<std::chrono::steady_clock::time_point> ownInventoryAskedAt;
        static constexpr int32_t kFirstStackRequestId = -3;
        int32_t nextStackRequestId = kFirstStackRequestId;

        std::map<int, std::string> itemNames;
        std::map<std::string, itemcooldown::Definition, std::less<>> itemCooldownDefinitions;
        itemcooldown::State itemCooldowns;

        std::map<uint32_t, proto::ItemV4> creativeRaw;
        std::map<uint64_t, proto::ItemV4> droppedRaw;
    };
}
