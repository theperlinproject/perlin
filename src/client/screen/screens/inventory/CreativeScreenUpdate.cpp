#include "client/screen/screens/inventory/CreativeScroll.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/screen/screens/inventory/CreativeScreen.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/ui/Hud.hpp"
#include "client/systems/preview/PreviewWorld.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/Strings.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include <optional>

namespace perlin::screen {
    void InventoryScreen::UpdateCreative(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto now = Clock::now();
        if (creativeCatalogSession != live) {
            creativeCatalogSession = live;
            creativeCatalog = {};
            creativeCatalogVersion = ~0u;
            creative.expandedGroups.clear();
            creative.scroll = 0.0f;
            creative.signature.clear();
        }
        if (live && live->CreativeVersion() != creativeCatalogVersion) {
            creativeCatalog = live->Creative();
            // The version must describe this snapshot, not a second read that
            // can already belong to a newer CreativeContent packet.
            creativeCatalogVersion = creativeCatalog.version;
            creative.expandedGroups.clear();
            creative.scroll = 0.0f;
            creative.signature.clear();
        } else if (!live && creativeCatalog.items.empty()) {
            const char* names[4][6] = {{"minecraft:brick_block", "minecraft:stone", "minecraft:oak_planks",
                                        "minecraft:glass", "minecraft:cobblestone", "minecraft:sandstone"},
                                       {"minecraft:grass_block", "minecraft:dirt", "minecraft:oak_log",
                                        "minecraft:oak_leaves", "minecraft:sand", "minecraft:gravel"},
                                       {"minecraft:diamond_sword", "minecraft:iron_pickaxe", "minecraft:bow",
                                        "minecraft:iron_helmet", "minecraft:shield", "minecraft:elytra"},
                                       {"minecraft:apple", "minecraft:bucket", "minecraft:diamond",
                                        "minecraft:stick", "minecraft:torch", "minecraft:redstone"}};
            for (int g = 0; g < 4; g++) {
                GameSession::CreativeGroup group;
                group.category = g + 1;
                creativeCatalog.groups.push_back(group);
                for (int rep = 0; rep < 12; rep++)
                    for (int k = 0; k < 6; k++) {
                        GameSession::CreativeItem item;
                        item.entryId = static_cast<uint32_t>(1 + g * 100 + rep * 6 + k);
                        item.info.name = names[g][k];
                        item.info.count = 1;
                        item.group = g;
                        creativeCatalog.items.push_back(item);
                    }
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_ICONS")) {
                creativeCatalog = {};
                GameSession::CreativeGroup group;
                group.category = 1;
                creativeCatalog.groups.push_back(group);
                uint32_t id = 1;
                std::string only;
                if (const char* list = PERLIN_ENV("PERLIN_PREVIEW_ONLY"))
                    only = std::string(",") + list + ",";
                for (const auto& [hash, name] : PreviewBlockList()) {
                    if (!only.empty() && !only.contains("," + name.substr(10) + ","))
                        continue;
                    GameSession::CreativeItem item;
                    item.entryId = id++;
                    item.info.name = name;
                    item.info.count = 1;
                    item.info.blockRuntimeId = static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(
                        BlockPalette::Instance().Intern(static_cast<int32_t>(hash))));
                    item.group = 0;
                    creativeCatalog.items.push_back(item);
                }
            }
            creativeCatalogVersion = 0;
        }

        if (!live)
            if (const char* forced = PERLIN_ENV("PERLIN_PREVIEW_CREATIVETAB"))
                creative.tab = std::atoi(forced);
        std::array<bool, ui::kCreativeTabs> present{};
        for (const auto& group : creativeCatalog.groups) {
            const int tab = perlin::creative::TabForCategory(group.category);
            if (tab >= 0)
                present[static_cast<size_t>(tab)] = true;
        }
        present[ui::kCreativeSearchTab] = true;
        present[ui::kCreativeSurvivalTab] = true;
        creative.tab = std::clamp(creative.tab, 0, ui::kCreativeTabs - 1);
        if (!present[static_cast<size_t>(creative.tab)])
            creative.tab = ui::kCreativeSearchTab;

        auto& assets = ui::UiAssets::Instance();
        std::vector<perlin::creative::Cell> shown;
        if (creative.tab < 4) {
            shown = perlin::creative::Category(
                creativeCatalog, perlin::creative::kTabCategories[static_cast<size_t>(creative.tab)],
                creative.expandedGroups);
        } else if (creative.tab == ui::kCreativeSearchTab) {
            const std::string needle = str::Lower(creative.search);
            shown = perlin::creative::Search(creativeCatalog, [&](const auto& c) {
                return needle.empty() || str::Lower(c.info.customName).contains(needle) ||
                       str::Lower(assets.ItemName(c.info.name, c.info.aux)).contains(needle) ||
                       str::Lower(c.info.name).contains(needle);
            });
        }
        const int rows = static_cast<int>((shown.size() + 8) / 9);
        const bool scrollable = rows > 5;
        const int maxRow = std::max(0, rows - 5);
        if (!scrollable)
            creative.scroll = 0.0f;
        if (scrollable && creative.tab != ui::kCreativeSurvivalTab)
            creative.scroll = creative_scroll::Wheel(creative.scroll, host.inputManager.Scroll(), rows);
        int firstRow = creative_scroll::FirstRow(creative.scroll, rows);
        if (const char* row = PERLIN_ENV("PERLIN_PREVIEW_ROW"))
            firstRow = std::clamp(std::atoi(row), 0, maxRow);

        creative.dollVisible = creative.tab == ui::kCreativeSurvivalTab;
        ui::CreativeView v;
        v.javaEdition = live && live->IsJava();
        v.tab = creative.tab;
        v.tabPresent = present;
        v.tabTitles[0] = i18n::TrOr("craftingScreen.tab.construction", "Construction");
        v.tabTitles[1] = i18n::TrOr("craftingScreen.tab.equipment", "Equipment");
        v.tabTitles[2] = i18n::TrOr("craftingScreen.tab.items", "Items");
        v.tabTitles[3] = i18n::TrOr("craftingScreen.tab.nature", "Nature");
        v.tabTitles[ui::kCreativeSearchTab] = i18n::TrOr("itemGroup.search", "Search Items");
        v.tabTitles[ui::kCreativeSurvivalTab] = i18n::TrOr("itemGroup.name.inventory", "Survival Inventory");
        v.title = v.tabTitles[static_cast<size_t>(creative.tab)];
        v.advancedTooltips = host.advancedTooltips;
        v.effects = host.hudState.effects;
        v.scroll = creative.scroll;
        v.scrollable = scrollable;
        v.search = creative.search;
        std::array<uint32_t, 45> entry{};
        std::array<std::optional<size_t>, 45> group{};
        for (int i = 0; i < 45; i++) {
            const size_t idx = static_cast<size_t>((firstRow * 9) + i);
            if (idx < shown.size()) {
                const auto& cell = shown[idx];
                v.gridKinds[static_cast<size_t>(i)] = cell.kind;
                if (cell.IsHeader()) {
                    const auto& header = creativeCatalog.groups[cell.index];
                    v.grid[static_cast<size_t>(i)] = ToHudItem(header.icon);
                    v.gridNames[static_cast<size_t>(i)] = i18n::Tr(header.name);
                    group[static_cast<size_t>(i)] = cell.index;
                } else {
                    const auto& item = creativeCatalog.items[cell.index];
                    v.grid[static_cast<size_t>(i)] = ToHudItem(item.info);
                    v.gridNames[static_cast<size_t>(i)] = item.info.customName.empty()
                                                              ? assets.ItemName(item.info.name, item.info.aux)
                                                              : item.info.customName;
                    entry[static_cast<size_t>(i)] = item.entryId;
                }
                v.grid[static_cast<size_t>(i)].count = 1;
            }
        }
        if (live) {
            const auto inv = live->GetInventory();
            for (int i = 0; i < 9; i++)
                v.slots[static_cast<size_t>(i)] = ToHudItem(inv.hotbar[i]);
            for (int i = 0; i < 27; i++)
                v.slots[static_cast<size_t>(9 + i)] = ToHudItem(inv.main[i]);
            for (int i = 0; i < 4; i++)
                v.armor[static_cast<size_t>(i)] = ToHudItem(inv.armor[i]);
            v.offhand = ToHudItem(inv.offhand);
            v.cursor = ToHudItem(inv.cursor);
        } else {
            for (int i = 0; i < 9; i++)
                v.slots[static_cast<size_t>(i)] = host.hudState.hotbar[i];
            for (int i = 0; i < 4; i++)
                v.armor[static_cast<size_t>(i)] = host.hudState.armorItems[i];
        }

        const auto [scale, guiW, guiH] = ui::OverlayViewport(hud, fbW, fbH);
        const glm::vec2 pointer = screen::PointerOrPreview(host.input);
        float mx = pointer.x, my = pointer.y;
        const float gx = mx / static_cast<float>(scale), gy = my / static_cast<float>(scale);
        this->mouseX = gx;
        this->mouseY = gy;
        std::string hoverId;
        if (hud.Overlay().HasOverlay()) {
            hud.Overlay().MouseMove(gx, gy);
            hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
            hoverId = hud.Overlay().OverlayHover();
        }
        this->hoverAddr = ui::InventoryAddrFromId(hoverId);
        if (hoverId == "del" || (!hoverId.empty() && hoverId[0] == 'g'))
            this->hoverAddr = -1;
        v.hovered = hoverId;
        v.mouseX = gx;
        v.mouseY = gy;

        const bool left = host.input.IsMouseDown(Mouse::Left), right = host.input.IsMouseDown(Mouse::Right);
        const bool fresh = now - this->openedAt > std::chrono::milliseconds(v.javaEdition ? 0 : 150);
        const int px = (guiW - ui::kCreativeW) / 2, py = (guiH - ui::kCreativeH) / 2;
        const bool leftEdge = left && !this->leftDown, rightEdge = right && !this->rightDown;
        if (live && fresh && (leftEdge || rightEdge)) {
            int clickedTab = -1;
            if (leftEdge)
                for (int t = 0; t < ui::kCreativeTabs; t++) {
                    if (!present[static_cast<size_t>(t)])
                        continue;
                    int tx, ty;
                    bool top;
                    ui::CreativeTabPos(t, tx, ty, top);
                    const float x0 = static_cast<float>(px + tx),
                                y0 = static_cast<float>(py + (top ? ty : ty + 4));
                    const float y1 = top ? static_cast<float>(py) : y0 + 28.0f;
                    if (gx >= x0 && gx < x0 + 26.0f && gy >= y0 && gy < y1) {
                        clickedTab = t;
                        break;
                    }
                }
            if (clickedTab >= 0) {
                if (clickedTab != creative.tab) {
                    creative.tab = clickedTab;
                    creative.scroll = 0.0f;
                    creative.signature.clear();
                }
            } else if (leftEdge && scrollable && gx >= static_cast<float>(px + 174) &&
                       gx < static_cast<float>(px + 190) && gy >= static_cast<float>(py + 18) &&
                       gy < static_cast<float>(py + 130)) {
                // Hit-test the entire track, not just an overlay hover ID. The
                // moving thumb can otherwise prevent subsequent drag events.
                creative.dragging = true;
                const float thumbTop = static_cast<float>(py + 18) + 97.0f * creative.scroll;
                // Keep the cursor's offset inside the thumb during a drag.
                // Clicking the empty track instead jumps toward that position.
                const bool onThumb = gy >= thumbTop && gy < thumbTop + 15.0f;
                creative.dragOffset = onThumb ? gy - thumbTop : 7.5f;
                if (!onThumb)
                    creative.scroll =
                        creative_scroll::Track(gy, static_cast<float>(py + 18) + creative.dragOffset, 97.0f);
            } else if (!hoverId.empty() && hoverId[0] == 'g') {
                const int n = std::atoi(hoverId.c_str() + 1);
                if (n >= 0 && n < 45) {
                    if (const auto header = group[static_cast<size_t>(n)]) {
                        if (!creative.expandedGroups.erase(*header))
                            creative.expandedGroups.insert(*header);
                        creative.signature.clear();
                    } else if (!v.cursor.Empty())
                        live->Inventory().DestroyCursor();
                    else if (entry[static_cast<size_t>(n)] != 0)
                        live->Inventory().CreativeTake(
                            entry[static_cast<size_t>(n)],
                            host.input.IsKeyDown(Key::Shift) ? 2 : (rightEdge ? 1 : 0));
                }
            } else if (hoverId == "del") {
                live->Inventory().DestroyCursor();
            } else if (this->hoverAddr >= 0) {
                if (host.dispatchSlotClick(this->hoverAddr, rightEdge, host.input.IsKeyDown(Key::Shift))) {
                } else if (host.input.IsKeyDown(Key::Shift))
                    live->Inventory().ShiftClick(this->hoverAddr);
                else if (!v.cursor.Empty() && this->hoverAddr != ui::kInvAddrOutput &&
                         this->dragButton == 0) {
                    this->dragButton = leftEdge ? 1 : 2;
                    this->dragSlots.assign(1, this->hoverAddr);
                } else
                    live->Inventory().ClickSlot(this->hoverAddr, rightEdge);
            } else if (v.cursor.Empty() == false && (gx < px - 30 || gx > px + ui::kCreativeW + 30 ||
                                                     gy < py - 30 || gy > py + ui::kCreativeH + 30)) {
                live->Inventory().DropCursor(!rightEdge);
            }
        }
        bool needRefresh = leftEdge || rightEdge || (!left && this->dragButton != 0);
        const bool middle = host.input.IsMouseDown(Mouse::Middle);
        const bool middleEdge = middle && !this->middleDown;
        if (live && fresh) {
            const bool slotTarget = this->hoverAddr >= 0 && this->hoverAddr != ui::kInvAddrOutput;
            if (middleEdge) {
                if (!hoverId.empty() && hoverId[0] == 'g') {
                    const int n = std::atoi(hoverId.c_str() + 1);
                    if (n >= 0 && n < 45 && entry[static_cast<size_t>(n)] != 0 && v.cursor.Empty())
                        live->Inventory().CreativeTake(entry[static_cast<size_t>(n)], 0);
                } else if (slotTarget) {
                    if (v.cursor.Empty())
                        live->Inventory().CreativeClone(this->hoverAddr);
                    else
                        live->Inventory().CreativePlace(this->hoverAddr);
                    this->dragSlots.assign(1, this->hoverAddr);
                }
            } else if (middle && slotTarget && !v.cursor.Empty() &&
                       std::ranges::find(this->dragSlots, this->hoverAddr) == this->dragSlots.end()) {
                this->dragSlots.push_back(this->hoverAddr);
                live->Inventory().CreativePlace(this->hoverAddr);
            }
            if (!middle && this->dragButton == 0)
                this->dragSlots.clear();
            if (this->dragButton != 0) {
                const bool held = this->dragButton == 1 ? left : right;
                if (held) {
                    if (slotTarget &&
                        std::ranges::find(this->dragSlots, this->hoverAddr) == this->dragSlots.end())
                        this->dragSlots.push_back(this->hoverAddr);
                } else {
                    if (this->dragSlots.size() >= 2)
                        live->Inventory().Spread(this->dragSlots, this->dragButton == 2 ? 1 : 0);
                    else if (this->dragSlots.size() == 1)
                        live->Inventory().ClickSlot(this->dragSlots[0], this->dragButton == 2);
                    this->dragButton = 0;
                    this->dragSlots.clear();
                }
            }
            if (middleEdge || middle)
                needRefresh = true;
        }
        this->middleDown = middle;
        if (!left)
            creative.dragging = false;
        if (creative.dragging && scrollable) {
            creative.scroll =
                creative_scroll::Track(gy, static_cast<float>(py + 18) + creative.dragOffset, 97.0f);
        }
        this->leftDown = left;
        this->rightDown = right;
        // The thumb and visible rows must reflect this frame's drag value,
        // rather than the value captured before pointer processing.
        v.scroll = creative.scroll;
        v.scrollable = scrollable;

        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "|" + hoverId + "|" +
                                std::to_string(creative.tab) + "|" +
                                std::to_string(static_cast<int>(creative.scroll * 1000)) + "|" +
                                creative.search + "|" + std::to_string(creativeCatalogVersion);
        for (const size_t groupIndex : creative.expandedGroups)
            signature += ":g" + std::to_string(groupIndex);
        for (const auto& e : v.effects)
            signature += std::to_string(e.id) + ":" + std::to_string(e.amplifier) + ":" +
                         std::to_string(e.ticks / 20) + ";";
        const auto sig = [&](const ui::HudItem& it) {
            signature += it.name + ":" + std::to_string(it.count) + ":" + std::to_string(it.aux) +
                         (it.enchanted ? "g" : "") + ";";
        };
        for (const auto& it : v.slots)
            sig(it);
        for (const auto& it : v.armor)
            sig(it);
        sig(v.offhand);
        sig(v.cursor);
        if (signature != creative.signature || !hud.Overlay().HasOverlay()) {
            creative.signature = signature;
            std::string error;
            hud.Overlay().SetOverlay(ui::BuildCreativeScreen(v, guiW, guiH), error);
            hud.Overlay().MouseMove(gx, gy);
        }
        if (needRefresh)
            creative.signature.clear();
        hud.Overlay().MoveOverlayElement("cursor", static_cast<int>(gx) - 8, static_cast<int>(gy) - 8);
        {
            int tx, ty;
            ui::PlaceTooltip(static_cast<int>(gx), static_cast<int>(gy), guiW, guiH, tx, ty);
            hud.Overlay().MoveOverlayElement("tip", tx, ty);
        }
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
    }
}
