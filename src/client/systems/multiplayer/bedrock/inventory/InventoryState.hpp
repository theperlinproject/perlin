#pragma once
#include "client/systems/multiplayer/session/InventoryActions.hpp"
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

namespace perlin {
    class GameSession;
}

namespace perlin::bedrock {
    struct InventoryState final : public session::InventoryActions {
        explicit InventoryState(GameSession& game);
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
        proto::ContainerSlotType chestSlotType = proto::ContainerSlotType::Container;
        // Session of the open 26.70 virtual container (VirtualContainerOpen), closed with
        // VirtualContainerClose instead of ContainerClose; set when the server asked to close it.
        std::optional<uint64_t> virtualContainerSession;
        bool virtualCloseRequested = false;
        std::chrono::steady_clock::time_point serverAt[36]{};
        struct RecipeIngredientInfo {
            bool Matches(const session::ItemStackInfo& item) const;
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
            session::ItemStackInfo outInfo;
            uint32_t netId = 0;
        };
        std::vector<RecipeInfo> recipes;
        perlin::recipes::Unlocks recipeUnlocks;

        std::map<int32_t, std::string> summaries;
        struct InvSnapshot {
            session::InventoryView view;
            proto::ItemV4 raw[36];
            proto::ItemV4 extra[20];
            proto::ItemV4 chest[54];
            proto::ItemV4 horse[17];
            uint64_t containerGeneration = 0, stateRevision = 0;
            perlin::inventory::PredictionJournal<inventory::kTotal> journal;
            const proto::ItemV4& Raw(int address) const;
            const session::ItemStackInfo& Info(int address) const;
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

        bool serverClosedInventory = false;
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

        struct InventoryMover;
        void StackAddress(proto::StackRequestSlotInfo& slot, int address, const proto::ItemV4& raw);
        session::ItemStackInfo ConvertItemStack(const proto::ItemV4& raw);
        void StoreInventoryItems(proto::WindowIDVarint window,
                                 const std::optional<proto::FullContainerName>& container, int firstSlot,
                                 const std::vector<proto::ItemV4>& items, bool whole);
        bool RecipeBookUsesUnlocks() const;
        bool RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const;
        InvSnapshot CaptureInventoryLocked() const;
        void RecordInventoryPredictionLocked(InvSnapshot& snapshot);
        void RollbackInventoryLocked(const InvSnapshot& snapshot);
        void ForgetInventoryRequestsLocked(bool rollback);
        bool BuildLegacyInventoryLocked(const InvSnapshot& before, proto::InventoryTransactionPacket& packet);
        int WearableSwapSlotLocked(int heldAddress, bool creative);
        void RecomputeOutputLocked();
        session::ItemStackInfo& InfoLocked(int addr);
        proto::ItemV4& RawLocked(int addr);
        void Enqueue(std::function<bool(proto::ItemStackRequest&)> op);
        bool SendCloseNow();
        void ResetContainerStateLocked();
        bool ItemOnCooldownLocked(const proto::ItemV4& item,
                                  std::optional<itemcooldown::Type> action = std::nullopt) const;
        bool Open() override;
        bool OpenMount() override;
        bool Close() override;
        bool TakeServerClose() override;
        bool Busy() const override;
        void Pump() override;
        void FillRecipe(int index) override;
        uint32_t CreativeEntryFor(const session::ItemStackInfo& info) const;
        void CreativeClone(int addr) override;
        void CreativePlace(int addr) override;
        void CreativeTake(uint32_t entryId, int mode) override;
        void DestroyCursor() override;
        void DropCursor(bool whole) override;
        bool SendDropRequest(int slot, int count) override;
        bool SwapSlots(int a, int b) override;
        void DropSlot(int addr, bool whole) override;
        void ReturnCursor();
        session::FurnaceProgress Furnace() const override;
        void ClickSlot(int addr, bool right) override;
        void ShiftClick(int addr) override;
        bool SelectHotbarSlot(int slot) override;
        void HotbarKey(int addr, int hotbar) override;
        void SwapOffhand(int addr) override;
        void SwapOffhand() override;
        void Spread(const std::vector<int>& slots, int mode) override;

    private:
        GameSession& game;
    };
}
