// Java creative inventory: twelve tabs filled from the client's own
// creative lists, with changes sent through java::Screens::ClickCreative.
#include "client/screen/screens/inventory/CreativeScreen.hpp"
#include "client/screen/screens/inventory/CreativeScroll.hpp"
#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "network/java/1.8.9/JavaCreative189.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <vector>
#include <array>
#include <cctype>

namespace perlin::screen {
    namespace {
        constexpr const char* kTitles[12] = {
            "Building Blocks", "Decoration Blocks", "Redstone",   "Transportation",
            "Miscellaneous",   "Search Items",      "Foodstuffs", "Tools",
            "Combat",          "Brewing",           "Materials",  "Survival Inventory"};
        // GuiContainerCreative.handleMouseClick targets (java::Screens::ClickCreative).
        struct Target {
            int kind = 0, index = 0;
        };
        Target TargetFor(const std::string& id, int tab, const std::vector<int>& shown, int firstRow,
                         bool outside) {
            if (id.empty())
                return {outside ? 1 : 0, 0};
            if (id == "del")
                return {5, 0};
            if (id == "off" && tab == 11)
                return {4, 45};
            const int n = id.size() > 1 ? std::atoi(id.c_str() + 1) : -1;
            if (id[0] == 'g' && tab != 11) {
                const int at = firstRow * 9 + n;
                if (at < 0 || at >= static_cast<int>(shown.size()))
                    return {0, 0}; // an empty tab slot
                return {2, shown[static_cast<size_t>(at)]};
            }
            if (id[0] == 's' && n >= 0 && n < 36) {
                if (tab != 11)
                    return n < 9 ? Target{3, n} : Target{0, 0};
                return {4, n < 9 ? 36 + n : n};
            }
            if (id[0] == 'a' && n >= 0 && n < 4 && tab == 11)
                return {4, 5 + n};
            return {0, 0};
        }
    }

    bool InventoryScreen::JavaCreativeKey(GameSession& live, const InputManager::Typed& t) {
        const auto is = [&](Action a) {
            const Binding& b = host.options.GetKey(a);
            if (t.mouse >= 0)
                return b.device == Binding::Device::Mouse && b.code == t.mouse;
            return !t.character && b.device == Binding::Device::Keyboard && t.key == b.code;
        };
        const bool hoverSlot = !hoverId.empty() && hoverId != "del" && hoverId[0] != 't' &&
                               hoverId != "scroll" && hoverId != "sbar";
        if (!hoverSlot)
            return false;
        const auto inv = live.GetInventory();
        const Target target = TargetFor(
            hoverId, javaTab, javaShown,
            creative_scroll::FirstRow(javaScroll, static_cast<int>((javaShown.size() + 8) / 9)), false);
        if (target.kind < 2)
            return false;
        // GuiContainer.checkHotbarKeys: only with an empty cursor.
        for (int h = 0; h < 9; h++)
            if (is(static_cast<Action>(static_cast<int>(Action::Hotbar1) + h))) {
                if (inv.cursor.Empty())
                    live.javaScreens.ClickCreative(javaTab, target.kind, target.index, h, 2);
                return true;
            }
        if (javaTab == 5)
            return false; // the search field takes every other key
        if (is(Action::Drop)) {
            live.javaScreens.ClickCreative(javaTab, target.kind, target.index, t.ctrl ? 1 : 0, 4);
            return true;
        }
        return false;
    }

    void InventoryScreen::UpdateJavaCreative(ui::Hud& hud, GameSession& live, int fbW, int fbH) {
        const auto now = Clock::now();
        if (javaOpenedFor != openedAt) {
            javaOpenedFor = openedAt;
            javaLoadedTab = -1;
            for (int tab = 0; tab < 12; ++tab)
                javaTabIcons[tab] = live.javaScreens.CreativeIcon(tab);

            javaSignature.clear();
            live.javaScreens.OpenCreative(); // initGui: onCraftGuiOpened on the player container
        }
        javaTab = std::clamp(javaTab, 0, 11);
        if (javaLoadedTab != javaTab) {
            javaTabItems = live.javaScreens.CreativeItems(javaTab);
            javaLoadedTab = javaTab;
        }

        const auto& tabDef = java::creative189::kTabs[javaTab];
        javaShown.clear();
        const std::string needle = str::Lower(creative.search);
        for (size_t i = 0; i < javaTabItems.size(); ++i) {
            if (javaTab == 5 && !needle.empty()) {
                std::string text = str::Lower(javaTabItems[i].name);
                if (i < tabDef.count) {
                    const auto& entry = java::creative189::kEntries[tabDef.first + i];
                    text = str::Lower(entry.name);
                    if (entry.ench != 255)
                        text += "\n" + str::Lower(ui::JavaEnchantmentName(entry.ench, entry.level));
                }
                if (!text.contains(needle))
                    continue;
            }

            javaShown.push_back(static_cast<int>(i));
        }

        const int rows = static_cast<int>((javaShown.size() + 8) / 9);
        const bool scrollable = javaTab != 11 && rows > 5;
        if (!scrollable)
            javaScroll = 0.0f;
        else
            javaScroll = creative_scroll::Wheel(javaScroll, host.inputManager.Scroll(), rows);
        int firstRow = creative_scroll::FirstRow(javaScroll, rows);

        ui::JavaCreativeView v;
        v.tab = javaTab;
        for (int t = 0; t < 12; ++t) {
            v.icons[static_cast<size_t>(t)] = ToHudItem(javaTabIcons[static_cast<size_t>(t)]);
            v.titles[static_cast<size_t>(t)] = kTitles[t];
        }
        for (int i = 0; i < 45; ++i) {
            const size_t at = static_cast<size_t>(firstRow * 9 + i);
            if (javaTab != 11 && at < javaShown.size() &&
                static_cast<size_t>(javaShown[at]) < javaTabItems.size())
                v.grid[static_cast<size_t>(i)] = ToHudItem(javaTabItems[static_cast<size_t>(javaShown[at])]);
        }
        const auto inv = live.GetInventory();
        for (int i = 0; i < 9; i++)
            v.slots[static_cast<size_t>(i)] = ToHudItem(inv.hotbar[i]);
        for (int i = 0; i < 27; i++)
            v.slots[static_cast<size_t>(9 + i)] = ToHudItem(inv.main[i]);
        for (int i = 0; i < 4; i++)
            v.armor[static_cast<size_t>(i)] = ToHudItem(inv.armor[i]);
        v.hasOffhand =
            live.IsJava1122() || live.ServerProtocol() == static_cast<int>(java::Version::Release1201);
        if (v.hasOffhand)
            v.offhand = ToHudItem(inv.offhand);
        v.cursor = ToHudItem(inv.cursor);
        v.search = creative.search;
        v.effects = host.hudState.effects;
        v.advancedTooltips = host.advancedTooltips;

        const auto [scale, guiW, guiH] = ui::OverlayViewport(hud, fbW, fbH);
        const glm::vec2 pointer = screen::PointerOrPreview(host.input);
        const float gx = pointer.x / static_cast<float>(scale), gy = pointer.y / static_cast<float>(scale);
        if (hud.Overlay().HasOverlay()) {
            hud.Overlay().MouseMove(gx, gy);
            hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
            hoverId = hud.Overlay().OverlayHover();
        }
        v.hovered = hoverId;
        v.mouseX = gx;
        v.mouseY = gy;
        const int px = (guiW - ui::kCreativeW) / 2, py = (guiH - ui::kCreativeH) / 2;
        const bool outside = gx < px || gy < py || gx >= px + ui::kCreativeW || gy >= py + ui::kCreativeH;

        const bool left = host.input.IsMouseDown(Mouse::Left), right = host.input.IsMouseDown(Mouse::Right);
        const bool middle = host.input.IsMouseDown(Mouse::Middle);
        const bool leftEdge = left && !leftDown, rightEdge = right && !rightDown,
                   middleEdge = middle && !middleDown;
        const bool shift = host.input.IsKeyDown(Key::Shift);
        const Target target = TargetFor(hoverId, javaTab, javaShown, firstRow, outside);
        bool refresh = false;
        if (leftEdge && hoverId.size() > 1 && hoverId[0] == 't' &&
            std::isdigit(static_cast<unsigned char>(hoverId[1]))) {
            // setCurrentCreativeTab (on release in the reference client; no packets).
            const int t = std::atoi(hoverId.c_str() + 1);
            if (t != javaTab) {
                javaTab = t;
                javaScroll = 0.0f;
                creative.search.clear();
            }
            refresh = true;
        } else if (leftEdge && scrollable && gx >= px + 174 && gx < px + 190 && gy >= py + 18 &&
                   gy < py + 130) {
            javaScrollDrag = true;
        } else if (leftEdge || rightEdge || middleEdge) {
            const int button = leftEdge ? 0 : rightEdge ? 1 : 2;
            if (inv.cursor.Empty()) {
                // GuiContainer.mouseClicked without a held stack.
                if (button == 2)
                    live.javaScreens.ClickCreative(javaTab, target.kind, target.index, 2, 3);
                else
                    live.javaScreens.ClickCreative(javaTab, target.kind, target.index, button,
                                                   target.kind != 1 && shift ? 1
                                                   : target.kind == 1        ? 4
                                                                             : 0);
            } else {
                dragButton = button + 1;
                dragSlots.clear();
            }
            refresh = true;
        }
        // Drag splitting over hotbar (item tabs) or player slots (inventory tab).
        if (dragButton != 0) {
            const bool held = dragButton == 1 ? left : dragButton == 2 ? right : middle;
            if (held) {
                if (target.kind == 3 || target.kind == 4) {
                    if (std::ranges::find(dragSlots, target.index) == dragSlots.end())
                        dragSlots.push_back(target.index);
                }
            } else {
                const int button = dragButton - 1;
                if (dragSlots.size() > 1)
                    live.javaScreens.DragCreative(javaTab, dragSlots, button == 1 ? 2 : button == 2 ? 3 : 1);
                else if (button == 2)
                    live.javaScreens.ClickCreative(javaTab, target.kind, target.index, 2, 3);
                else
                    live.javaScreens.ClickCreative(javaTab, target.kind, target.index, button,
                                                   target.kind != 1 && shift ? 1 : 0);
                dragButton = 0;
                dragSlots.clear();
                refresh = true;
            }
        }
        if (!left)
            javaScrollDrag = false;
        if (javaScrollDrag && scrollable)
            javaScroll = creative_scroll::Track(gy, static_cast<float>(py + 18) + 7.5f, 97.0f);
        leftDown = left;
        rightDown = right;
        middleDown = middle;
        (void)now;
        v.scroll = javaScroll;
        v.scrollable = scrollable;
        v.tab = javaTab;

        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "|" + hoverId + "|" +
                                std::to_string(javaTab) + "|" +
                                std::to_string(static_cast<int>(javaScroll * 1000)) + "|" + creative.search;
        const auto sig = [&](const ui::HudItem& it) {
            signature += it.name + ":" + std::to_string(it.count) + ":" + std::to_string(it.aux) +
                         (it.enchanted ? "g;" : ";");
        };
        for (const auto& it : v.slots)
            sig(it);
        for (const auto& it : v.armor)
            sig(it);
        sig(v.offhand);
        sig(v.cursor);
        if (refresh)
            javaSignature.clear();
        if (javaLoadedTab != javaTab)
            return;
        if (signature != javaSignature || !hud.Overlay().HasOverlay()) {
            javaSignature = signature;
            std::string error;
            hud.Overlay().SetOverlay(ui::BuildJavaCreativeScreen(v, guiW, guiH), error);
            hud.Overlay().MouseMove(gx, gy);
        }
        hud.Overlay().MoveOverlayElement("cursor", static_cast<int>(gx) - 8, static_cast<int>(gy) - 8);
        {
            int tx, ty;
            ui::PlaceTooltip(static_cast<int>(gx), static_cast<int>(gy), guiW, guiH, tx, ty);
            hud.Overlay().MoveOverlayElement("tip", tx, ty);
        }
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
    }
}
