#pragma once
#include "client/screen/ScreenHost.hpp"
#include "client/screen/screens/inventory/InventoryView.hpp"
#include "client/ui/ItemTooltip.hpp"

#include <chrono>
#include <optional>
#include <string_view>
#include <vector>

namespace perlin {
    class GameSession;
}
namespace perlin::ui {
    class Hud;
}

namespace perlin::screen {
    struct InventoryFrame {
        struct Button {
            bool down = false, pressed = false;
        };
        const Host& host;
        ui::Hud& hud;
        GameSession* live;
        int fbW, fbH;
        float scale; // framebuffer pixels per GUI unit
        int guiW, guiH;
        glm::vec2 pointer;
        Button left, right, middle;
        bool shift = false;
        bool acceptsPointer = false; // false for a moment after the screen opened

        ui::SceneHit HitAt(glm::vec2 position) const;
        // Moves the held stack and the tooltip along with the pointer.
        void FollowPointer() const;
        // Clicks a slot unless a mod takes the click.
        void ClickSlot(ui::SlotRef slot, bool secondary, bool quickMove) const;
    };

    // How a press moves the stack of a slot.
    struct SlotPress {
        bool half = false, quickMove = false;
        // `action` is the event that the pack gave to the press, if any.
        static SlotPress Of(std::string_view action, bool secondary, bool shift);
    };

    // A held stack that is spread over the slots the pointer visits.
    struct SlotDrag {
        enum class Button { None, Left, Right };
        Button button = Button::None;
        std::vector<ui::SlotRef> slots;

        bool Active() const {
            return button != Button::None;
        }
        bool Held(const InventoryFrame& frame) const {
            return button == Button::Left ? frame.left.down : frame.right.down;
        }
        void Start(bool secondary, ui::SlotRef slot);
        void Visit(ui::SlotRef slot);
        void Cancel();
        // Spreads the stack, or returns the only slot, which was simply clicked.
        std::optional<ui::SlotRef> Release(GameSession& live);
    };

    struct InventoryPointer {
        ui::SceneHit hover;
        SlotDrag drag;

        std::optional<ui::SlotRef> Slot() const {
            return ui::SlotOf(hover.target);
        }
        // A slot that a held stack can be put into.
        std::optional<ui::SlotRef> DropSlot() const {
            const auto slot = Slot();
            return slot && slot->part != ui::SlotPart::Output ? slot : std::nullopt;
        }
    };

    // What the overlay shows. It is built again when this value changes.
    template <class View> struct Drawn {
        View view;
        int guiW = 0, guiH = 0;
        uint32_t tooltip = ui::TooltipRevision();
        bool operator==(const Drawn&) const = default;
    };
}
