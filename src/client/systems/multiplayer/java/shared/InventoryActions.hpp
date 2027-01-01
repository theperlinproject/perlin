#pragma once

#include <chrono>
#include <deque>

#include "client/systems/multiplayer/session/InventoryActions.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaSlot.hpp"

namespace perlin::java {
    class GameSession;

    class InventoryActions final : public perlin::session::InventoryActions {
    public:
        struct ClickRequest {
            int slot, button, mode;
        };
        bool SendNumberedClick(const ClickRequest& click);
        bool SendPredictedClick(const ClickRequest& click);
        // ItemStack.stackSize changes made by the client before the server's slot update.
        void AdjustHeldCount(int delta, bool offhand = false);
        bool SendCreativeSlot(int slot, const java::Slot& item);
        java::Slot HeldStack() const;
        // EntityPlayer.setItemInUse and clearItemInUse; zero means no item.
        void SetItemInUse(uint64_t object);
        // EntityPlayer.onItemUseFinish on the client, run by entity status 9 (1.8.9).
        void FinishItemUse();
        // ItemStack.damageItem for the held tool, predicted until the server's slot update.
        void DamageHeld(int amount);
        // ItemBow.onPlayerStoppedUsing after the given number of ticks.
        void ReleaseBow(int ticks);
        // GuiInventory and GuiContainerCreative keep processing input (allowUserInput).
        bool OwnInventoryOpen() const;
        bool PickBlock(int x, int y, int z);
        bool PickEntity(uint64_t target);
        bool PickItem(int item, int damage);
        java::Slot PlayerStack(int playerSlot) const;
        bool HandleWindowPacket(uint32_t id, java::Reader& in);
        perlin::session::ItemStackInfo DescribeItem(const java::Slot& item);
        // Remembers a stack of an actor for plugins; see session::ActorItems.
        void KeepActorItem(uint64_t actor, int slot, const java::Slot& item);
        void SyncInventory();
        bool Click(int addr, int button, int mode);
        void ResetWindow();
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
        bool CloseRequested() const;
        std::vector<perlin::session::RecipeEntry> Recipes(int side) const;
        void FillRecipe(int index) override;
        bool OpenMount() override;
        bool TakeServerClose() override;
        bool Busy() const override;
        void CreativeClone(int addr) override;
        bool SwapSlots(int a, int b) override;
        perlin::session::FurnaceProgress Furnace() const override;
        void ClickSlot(int addr, bool right) override;
        void SelectBeaconEffect(int button) override;
        bool ConfirmBeacon() override;
        bool CancelBeacon() override;
        bool SelectHotbarSlot(int slot) override;
        void HotbarKey(int addr, int hotbar) override;
        void SwapOffhand() override;
        void Spread(const std::vector<int>& slots, int mode) override;

    private:
        std::deque<ClickRequest> clicks;
        std::deque<uint16_t> pendingClicks;
        std::chrono::steady_clock::time_point clickAt{};
        int lastClickAddr = -1;
        std::chrono::steady_clock::time_point lastClickAt{};
        bool awaitWindowSync = false, awaitCursorSync = false;
        bool closeWanted = false;

        friend class GameSession;
        explicit InventoryActions(GameSession& game);
        bool ClickWireSlot(int slot, int button, int mode);
        int WireSlot(int addr) const;

        GameSession& game;
    };
}
