#pragma once
#include "client/screen/screens/inventory/InventoryView.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "util/JsonValue.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perlin {
    class GameSession;
}

namespace perlin::ui {
    struct WindowPress {
        GameSession& live;
        const InventoryView& view;
        bool left;
        int& menuPage;
        bool& close;
    };

    // One kind of window: its slots, its background, its widgets and what their clicks do.
    class InventoryWindow {
    public:
        virtual ~InventoryWindow() = default;

        virtual glm::ivec2 Size(const InventoryView&) const {
            return {kInvPanelW, kInvPanelH};
        }
        virtual Theme SceneTheme() const {
            return Theme::Chest;
        }
        // Where the first main inventory slot is. The hotbar follows below the three main rows.
        virtual glm::ivec2 PlayerRows(const InventoryView&) const {
            return {7, 83};
        }
        // Where one of this window's own slots is.
        virtual glm::ivec2 SlotAt(SlotRef slot) const = 0;

        virtual void DrawBackground(SceneBuilder& b, const InventoryView& view) const = 0;
        virtual void DrawContents(SceneBuilder& b, const InventoryView& view, glm::ivec2 panel) const = 0;
        virtual std::vector<TooltipLine> Tooltip(ControlRef, const InventoryView&) const {
            return {};
        }
        // What an empty slot is for.
        virtual std::string EmptySlotHint(SlotRef, const InventoryView&) const {
            return {};
        }
        // Whether the pictures of the empty slots take turns.
        virtual bool CyclesHints() const {
            return false;
        }
        // The item that an armour stand next to the slots shows.
        virtual const HudItem* StandItem(const InventoryView&) const {
            return nullptr;
        }

        virtual void Press(ControlRef, const WindowPress&) const {}
        // Every press, wherever it lands.
        virtual void PressAnywhere(const SceneTarget&, GameSession&) const {}
        virtual bool Typing(const InventoryView&) const {
            return false;
        }
        // Whether the key went into the window's text field.
        virtual bool Type(const InputManager::Typed&, const InventoryView&, GameSession&) const {
            return false;
        }

        virtual bool ShowsPlayer() const {
            return false;
        }
        // How many pages the window's list of choices has.
        virtual int MenuPages(const InventoryView&) const {
            return 1;
        }
        // The size of the crafting grid whose recipes the recipe book lists, or 0 without a book.
        virtual int CraftingGrid() const {
            return 0;
        }
        virtual glm::ivec2 BookButton() const {
            return {};
        }

        // The JSON UI screen a pack can replace this window with, and the slots behind its collections.
        virtual std::string PackScreen(const InventoryView&) const {
            return {};
        }
        virtual std::optional<SlotRef> PackSlot(std::string_view collection, int index) const;
        virtual int PackSlotCount(std::string_view collection, const InventoryView& view) const;
        // A binding of the pack's screen that only this window knows.
        virtual std::optional<json::Value> PackBinding(std::string_view, const InventoryView&) const {
            return std::nullopt;
        }
    };

    extern const InventoryWindow& playerWindow;
    extern const InventoryWindow& playerWindowWithoutOffhand;
    extern const InventoryWindow& workbenchWindow;
    extern const InventoryWindow& chestWindow;
    extern const InventoryWindow& furnaceWindow;
    extern const InventoryWindow& blastFurnaceWindow;
    extern const InventoryWindow& smokerWindow;
    extern const InventoryWindow& horseWindow;
    extern const InventoryWindow& javaHorseWindow;
    extern const InventoryWindow& hopperWindow;
    extern const InventoryWindow& dispenserWindow;
    extern const InventoryWindow& brewingWindow;
    extern const InventoryWindow& brewingWindowWithoutFuel;
    extern const InventoryWindow& enchantingWindow;
    extern const InventoryWindow& anvilWindow;
    extern const InventoryWindow& beaconWindow;
    extern const InventoryWindow& smithingWindow;
    extern const InventoryWindow& javaSmithingWindow;
    extern const InventoryWindow& villagerWindow;
    // The 1.20.1 workstations and the lectern, or nullptr for any other kind.
    const InventoryWindow* WorkstationWindow(java::WindowKind kind);
}
