#include "client/screen/screens/inventory/InventoryPointer.hpp"

#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/ItemTooltip.hpp"

#include <algorithm>

namespace perlin::screen {
    ui::SceneHit InventoryFrame::HitAt(glm::vec2 position) const {
        hud.Overlay().MouseMove(position.x, position.y);
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
        return hud.Overlay().OverlayHit();
    }

    void InventoryFrame::FollowPointer() const {
        const glm::ivec2 at(pointer);
        hud.Overlay().MoveOverlayElement("cursor", at.x - 8, at.y - 8);
        int x, y;
        ui::PlaceTooltip(at.x, at.y, guiW, guiH, x, y);
        hud.Overlay().MoveOverlayElement("tip", x, y);
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
    }

    void InventoryFrame::ClickSlot(ui::SlotRef slot, bool secondary, bool quickMove) const {
        const int address = ui::SlotAddress(slot).value();
        if (host.dispatchSlotClick(address, secondary, quickMove))
            return;
        if (quickMove)
            live->Inventory().ShiftClick(address);
        else
            live->Inventory().ClickSlot(address, secondary);
    }

    SlotPress SlotPress::Of(std::string_view action, bool secondary, bool shift) {
        if (action == "button.container_auto_place")
            return {.quickMove = true};
        return {.half = secondary || action == "button.container_take_half_place_one", .quickMove = shift};
    }

    void SlotDrag::Start(bool secondary, ui::SlotRef slot) {
        button = secondary ? Button::Right : Button::Left;
        slots.assign(1, slot);
    }

    void SlotDrag::Visit(ui::SlotRef slot) {
        if (!std::ranges::contains(slots, slot))
            slots.push_back(slot);
    }

    void SlotDrag::Cancel() {
        button = Button::None;
        slots.clear();
    }

    std::optional<ui::SlotRef> SlotDrag::Release(GameSession& live) {
        std::optional<ui::SlotRef> clicked;
        if (slots.size() == 1) {
            clicked = slots.front();
        } else if (!slots.empty()) {
            std::vector<int> addresses;
            for (const auto slot : slots)
                addresses.push_back(ui::SlotAddress(slot).value());
            live.Inventory().Spread(addresses, button == Button::Right ? 1 : 0);
        }
        Cancel();
        return clicked;
    }
}
