// Java creative inventory: twelve tabs filled from the client's own
// creative lists, with changes sent through java::Screens::ClickCreative.
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/screen/screens/inventory/CreativePage.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "network/java/1.8.9/JavaCreative189.hpp"
#include "util/Strings.hpp"

#include <algorithm>

namespace perlin::screen {
    namespace {
        namespace creativeMenu = java::creative;
        constexpr const char* kTitles[creativeMenu::kTabCount] = {
            "Building Blocks", "Decoration Blocks", "Redstone",   "Transportation",
            "Miscellaneous",   "Search Items",      "Foodstuffs", "Tools",
            "Combat",          "Brewing",           "Materials",  "Survival Inventory"};
        enum Button : int { LeftButton = 0, RightButton = 1, MiddleButton = 2 };

        std::string SearchText(const session::ItemStackInfo& item, int tab, size_t index) {
            const auto& tabDef = java::creative189::kTabs[tab];
            if (index >= tabDef.count)
                return str::Lower(item.name);
            const auto& entry = java::creative189::kEntries[tabDef.first + index];
            std::string text = str::Lower(entry.name);
            constexpr int unenchanted = 255;
            if (entry.ench != unenchanted)
                text += "\n" + str::Lower(ui::JavaEnchantmentName(entry.ench, entry.level));
            return text;
        }
    }

    JavaCreative::Target JavaCreative::TargetOf(const ui::SceneHit& hit, bool outside) const {
        const bool inventoryTab = tab == creativeMenu::kInventoryTab;
        if (const auto* control = std::get_if<ui::ControlRef>(&hit.target)) {
            if (control->kind == ui::ControlKind::DestroyItem)
                return {creativeMenu::Destroy, 0};
            if (control->kind != ui::ControlKind::CatalogItem || inventoryTab)
                return {};
            const auto at = static_cast<size_t>(FirstRow() * creative_scroll::kColumns + control->index);
            return at < shown.size() ? Target{creativeMenu::CatalogItem, shown[at]} : Target{};
        }
        const auto slot = ui::SlotOf(hit.target);
        if (!slot)
            return {hit.Empty() && outside ? creativeMenu::Outside : creativeMenu::Panel, 0};
        const bool hotbar = slot->part == ui::SlotPart::Inventory && slot->index < creativeMenu::kHotbarSize;
        if (!inventoryTab)
            return hotbar ? Target{creativeMenu::Hotbar, slot->index} : Target{};
        switch (slot->part) {
        case ui::SlotPart::Inventory:
            return {creativeMenu::PlayerSlot,
                    hotbar ? creativeMenu::kFirstHotbarSlot + slot->index : slot->index};
        case ui::SlotPart::Armor:
            return {creativeMenu::PlayerSlot, creativeMenu::kFirstArmorSlot + slot->index};
        case ui::SlotPart::Offhand:
            return {creativeMenu::PlayerSlot, creativeMenu::kOffhandSlot};
        default:
            return {};
        }
    }

    bool JavaCreative::Scrollable() const {
        return tab != creativeMenu::kInventoryTab &&
               creative_scroll::RowCount(shown.size()) > creative_scroll::kVisibleRows;
    }

    int JavaCreative::FirstRow() const {
        return creative_scroll::FirstRow(scroll, creative_scroll::RowCount(shown.size()));
    }

    bool JavaCreative::Key(const InputManager::Typed& typed, const ui::InventoryView& inventory,
                           GameSession* live, const Host& host) {
        const Target target = TargetOf(hover, false);
        if (target.kind != creativeMenu::CatalogItem && target.kind != creativeMenu::Hotbar &&
            target.kind != creativeMenu::PlayerSlot)
            return false;
        // GuiContainer.checkHotbarKeys: only with an empty cursor.
        for (int key = 0; key < creativeMenu::kHotbarSize; key++) {
            if (!MatchesBinding(host.options, typed,
                                static_cast<Action>(static_cast<int>(Action::Hotbar1) + key)))
                continue;
            if (inventory.cursor.Empty())
                java::Of(*live).javaScreens.ClickCreative(tab, target.kind, target.index, key,
                                                          creativeMenu::Swap);
            return true;
        }
        // The search field takes every other key.
        if (Searching() || !MatchesBinding(host.options, typed, Action::Drop))
            return false;
        java::Of(*live).javaScreens.ClickCreative(tab, target.kind, target.index, typed.ctrl ? 1 : 0,
                                                  creativeMenu::Drop);
        return true;
    }

    void JavaCreative::OpenTab(GameSession& live) {
        if (!opened) {
            opened = true;
            loadedTab.reset();
            drawn.reset();
            draggingThumb = false;
            dragButton.reset();
            dragSlots.clear();
            for (int i = 0; i < creativeMenu::kTabCount; ++i)
                icons[static_cast<size_t>(i)] = java::Of(live).javaScreens.CreativeIcon(i);
            java::Of(live).javaScreens.OpenCreative(); // initGui: onCraftGuiOpened on the player container
        }
        std::string needle = Searching() ? str::Lower(search) : std::string();
        if (loadedTab == tab && needle == shownNeedle)
            return;
        if (loadedTab != tab) {
            items = java::Of(live).javaScreens.CreativeItems(tab);
            loadedTab = tab;
        }
        shownNeedle = std::move(needle);
        shown.clear();
        for (size_t i = 0; i < items.size(); ++i)
            if (shownNeedle.empty() || SearchText(items[i], tab, i).contains(shownNeedle))
                shown.push_back(static_cast<int>(i));
    }

    void JavaCreative::Update(InventoryFrame& frame, const ui::InventoryView& inventory, InventoryPointer&) {
        OpenTab(*frame.live);
        const bool scrollable = Scrollable();
        scroll = scrollable ? creative_scroll::Wheel(scroll, frame.host.inputManager.Scroll(),
                                                     creative_scroll::RowCount(shown.size()))
                            : 0.0f;

        ui::JavaCreativeView view;
        view.ReadPlayer(inventory);
        view.tab = tab;
        for (size_t i = 0; i < view.icons.size(); ++i) {
            view.icons[i] = ToHudItem(icons[i]);
            view.titles[i] = kTitles[i];
        }
        const auto first = static_cast<size_t>(FirstRow() * creative_scroll::kColumns);
        if (tab != creativeMenu::kInventoryTab)
            for (size_t i = 0; i < view.grid.size() && first + i < shown.size(); ++i)
                view.grid[i] = ToHudItem(items[static_cast<size_t>(shown[first + i])]);
        view.hasOffhand = frame.live->Rules().offhand;
        view.search = search;
        view.scrollable = scrollable;

        auto& overlay = frame.hud.Overlay();
        if (overlay.HasOverlay())
            hover = frame.HitAt(frame.pointer);
        view.hovered = hover;

        const glm::ivec2 panel{(frame.guiW - ui::kCreativeW) / 2, (frame.guiH - ui::kCreativeH) / 2};
        const auto at = frame.pointer;
        const bool outside = at.x < panel.x || at.y < panel.y || at.x >= panel.x + ui::kCreativeW ||
                             at.y >= panel.y + ui::kCreativeH;
        const Target target = TargetOf(hover, outside);
        if (frame.left.pressed || frame.right.pressed || frame.middle.pressed)
            Press(frame, panel, target, inventory.cursor.Empty());
        Drag(frame, target);
        if (const int by = frame.host.input.TakePadTabs())
            ShowTab((tab + (by < 0 ? java::creative::kTabCount - 1 : 1)) % java::creative::kTabCount);
        if (!frame.left.down)
            draggingThumb = false;
        if (draggingThumb && scrollable)
            scroll = creative_scroll::Track(at.y,
                                            static_cast<float>(panel.y + creative_scroll::kTrackTop) +
                                                creative_scroll::kThumbCenter,
                                            creative_scroll::kTravel);
        if (loadedTab != tab)
            return;
        view.scroll = scroll;

        Drawn<ui::JavaCreativeView> next{std::move(view), frame.guiW, frame.guiH};
        if (drawn != next || !overlay.HasOverlay()) {
            drawn = std::move(next);
            std::string error;
            overlay.SetOverlay(
                ui::WithInventoryClose(ui::BuildJavaCreativeScreen(drawn->view, at, frame.guiW, frame.guiH),
                                       frame.guiW),
                error);
            overlay.MouseMove(at.x, at.y);
        }
        frame.FollowPointer();
    }

    void JavaCreative::Click(GameSession& live, const Target& target, int button, bool shift) const {
        const auto mode = button == MiddleButton                          ? creativeMenu::Clone
                          : shift && target.kind != creativeMenu::Outside ? creativeMenu::QuickMove
                                                                          : creativeMenu::Pickup;
        java::Of(live).javaScreens.ClickCreative(tab, target.kind, target.index, button, mode);
    }

    void JavaCreative::ShowTab(int next) {
        if (next == tab)
            return;
        tab = next;
        scroll = 0.0f;
        search.clear();
    }

    void JavaCreative::Press(InventoryFrame& frame, glm::ivec2 panel, const Target& target,
                             bool cursorEmpty) {
        typing = Searching() && InSearchBox(frame.pointer.x - panel.x, frame.pointer.y - panel.y);
        const auto* control = std::get_if<ui::ControlRef>(&hover.target);
        if (frame.left.pressed && control && control->kind == ui::ControlKind::CreativeTab) {
            // setCurrentCreativeTab (on release in the reference client; no packets).
            ShowTab(control->index);
            return;
        }
        if (frame.left.pressed && Scrollable() &&
            creative_scroll::HitTrack(frame.pointer.x, frame.pointer.y, panel.x, panel.y)) {
            draggingThumb = true;
            return;
        }
        const int button = frame.left.pressed ? LeftButton : frame.right.pressed ? RightButton : MiddleButton;
        if (!cursorEmpty) {
            dragButton = button;
            dragSlots.clear();
        } else if (target.kind == creativeMenu::Outside && button != MiddleButton) {
            // GuiContainer.mouseClicked without a held stack.
            java::Of(*frame.live)
                .javaScreens.ClickCreative(tab, target.kind, target.index, button, creativeMenu::Drop);
        } else {
            Click(*frame.live, target, button, frame.shift);
        }
    }

    // Splits the held stack over the hotbar on an item tab, or over the player's slots.
    void JavaCreative::Drag(InventoryFrame& frame, const Target& target) {
        if (!dragButton)
            return;
        const auto& button = *dragButton == LeftButton    ? frame.left
                             : *dragButton == RightButton ? frame.right
                                                          : frame.middle;
        if (button.down) {
            if ((target.kind == creativeMenu::Hotbar || target.kind == creativeMenu::PlayerSlot) &&
                !std::ranges::contains(dragSlots, target.index))
                dragSlots.push_back(target.index);
            return;
        }
        // The quick-craft kinds of the session: split evenly, one each, a full stack each.
        if (dragSlots.size() > 1)
            java::Of(*frame.live).javaScreens.DragCreative(tab, dragSlots, *dragButton + 1);
        else
            Click(*frame.live, target, *dragButton, frame.shift);
        dragButton.reset();
        dragSlots.clear();
    }
}
