#pragma once

#include <chrono>
#include <deque>

#include "client/systems/multiplayer/session/InventoryActions.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaSlot.hpp"

namespace perlin {
    class GameSession;
}

namespace perlin::java {
    class InventoryActions final : public perlin::session::InventoryActions {
    public:
        // ItemStack.stackSize changes made by the client before the server's slot update.
        void AdjustHeldCount(int delta, bool offhand = false);
        bool SendCreativeSlot(int slot, const java::Slot& item);
        java::Slot HeldStack() const;
        bool PickBlock(int x, int y, int z);
        bool PickEntity(uint64_t target);
        bool PickItem(int item, int damage);
        java::Slot PlayerStack(int playerSlot) const;
        bool HandleWindowPacket(uint32_t id, java::Reader& in);
        perlin::session::ItemStackInfo DescribeItem(const java::Slot& item);
        void SyncInventoryLocked();
        bool Click(int addr, int button, int mode);
        void ResetWindowLocked();
        bool Open() override;
        bool Close() override;
        void Pump() override;
        void CreativePlace(int addr) override;
        void DestroyCursor() override;
        void DropCursor(bool whole) override;
        void ShiftClick(int addr) override;
        void DropSlot(int addr, bool whole) override;
        bool SendDropRequest(int slot, int count) override;
        void SwapOffhand(int addr) override;
        void CreativeTake(uint32_t entryId, int mode) override;
        bool CloseRequestedLocked() const;
        std::vector<perlin::session::RecipeEntry> Recipes(int side) const;
        void FillRecipe(int index) override;
        bool OpenMount() override;
        bool TakeServerClose() override;
        bool Busy() const override;
        void CreativeClone(int addr) override;
        bool SwapSlots(int a, int b) override;
        perlin::session::FurnaceProgress Furnace() const override;
        void ClickSlot(int addr, bool right) override;
        bool SelectHotbarSlot(int slot) override;
        void HotbarKey(int addr, int hotbar) override;
        void SwapOffhand() override;
        void Spread(const std::vector<int>& slots, int mode) override;

    private:
        struct ClickRequest {
            int slot, button, mode;
        };
        std::deque<ClickRequest> clicks;
        std::deque<uint16_t> pendingClicks;
        std::chrono::steady_clock::time_point clickAt{};
        int lastClickAddr = -1;
        std::chrono::steady_clock::time_point lastClickAt{};
        bool awaitWindowSync = false, awaitCursorSync = false;
        bool closeWanted = false;

        friend class perlin::GameSession;
        explicit InventoryActions(GameSession& game);
        bool ClickLocked(int slot, int button, int mode);
        int WireSlotLocked(int addr) const;

        GameSession& game;
    };
}
