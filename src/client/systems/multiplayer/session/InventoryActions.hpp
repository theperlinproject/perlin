#pragma once

#include "client/systems/multiplayer/session/Views.hpp"

namespace perlin::session {
    struct InventoryWindow {
        bool open = false;
        bool workbenchOpen = false;
        bool workbenchJustOpened = false;
        bool chestJustOpened = false;
    };

    class InventoryActions {
    public:
        virtual bool Busy() const = 0;
        // Something waits to be sent until the player stops walking.
        virtual bool NeedsStandstill() const {
            return false;
        }
        virtual void ClickSlot(int addr, bool right) = 0;
        virtual void ShiftClick(int addr) = 0;
        virtual void AutoPlaceOne(int) {}
        virtual void SelectBeaconEffect(int /*button*/) {}
        // Whether the window has to be closed after the button.
        virtual bool ConfirmBeacon() {
            return false;
        }
        virtual bool CancelBeacon() {
            return true;
        }
        virtual bool SelectHotbarSlot(int slot) = 0;
        virtual void HotbarKey(int addr, int hotbar) = 0;
        virtual void SwapOffhand(int addr) = 0;
        virtual void SwapOffhand() = 0;
        virtual void Spread(const std::vector<int>& slots, int mode) = 0;
        virtual void FillRecipe(int index) = 0;
        virtual void CreativeClone(int addr) = 0;
        virtual void CreativePlace(int addr) = 0;
        virtual void CreativeTake(uint32_t entryId, int mode) = 0;
        virtual void DestroyCursor() = 0;
        virtual void DropCursor(bool whole) = 0;
        virtual void DropSlot(int addr, bool whole) = 0;
        virtual bool SwapSlots(int a, int b) = 0;
        virtual FurnaceProgress Furnace() const = 0;
        virtual bool Open() = 0;
        virtual bool OpenMount() = 0;
        virtual bool Close() = 0;
        virtual bool TakeServerClose() = 0;
        virtual bool SendDropRequest(int slot, int count) = 0;
        virtual void Pump() = 0;

    protected:
        ~InventoryActions() = default;
    };
}
