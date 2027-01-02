#include "client/screen/screens/inventory/CreativePage.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/systems/preview/PreviewWorld.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/Hud.hpp"
#include "util/Env.hpp"
#include "util/Strings.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <cstdlib>

namespace perlin::screen {
    namespace {
        // What a click in the item grid takes from the catalog.
        enum TakeMode : int { TakeStack = 0, TakeOne = 1, QuickMove = 2 };

        session::CreativeCatalog PreviewCatalog() {
            session::CreativeCatalog catalog;
            const char* names[4][6] = {{"minecraft:brick_block", "minecraft:stone", "minecraft:oak_planks",
                                        "minecraft:glass", "minecraft:cobblestone", "minecraft:sandstone"},
                                       {"minecraft:grass_block", "minecraft:dirt", "minecraft:oak_log",
                                        "minecraft:oak_leaves", "minecraft:sand", "minecraft:gravel"},
                                       {"minecraft:diamond_sword", "minecraft:iron_pickaxe", "minecraft:bow",
                                        "minecraft:iron_helmet", "minecraft:shield", "minecraft:elytra"},
                                       {"minecraft:apple", "minecraft:bucket", "minecraft:diamond",
                                        "minecraft:stick", "minecraft:torch", "minecraft:redstone"}};
            for (int g = 0; g < 4; g++) {
                session::CreativeGroup group;
                group.category = g + 1;
                catalog.groups.push_back(group);
                for (int rep = 0; rep < 12; rep++)
                    for (int k = 0; k < 6; k++) {
                        session::CreativeItem item;
                        item.entryId = static_cast<uint32_t>(1 + g * 100 + rep * 6 + k);
                        item.info.name = names[g][k];
                        item.info.count = 1;
                        item.group = g;
                        catalog.items.push_back(item);
                    }
            }
            if (PERLIN_ENV("PERLIN_PREVIEW_ICONS")) {
                catalog = {};
                session::CreativeGroup group;
                group.category = 1;
                catalog.groups.push_back(group);
                uint32_t id = 1;
                std::string only;
                if (const char* list = PERLIN_ENV("PERLIN_PREVIEW_ONLY"))
                    only = std::string(",") + list + ",";
                auto& palette = BlockPalette::Instance();
                for (const std::string& name : PreviewBlockList()) {
                    if (!only.empty() && !only.contains("," + name.substr(10) + ","))
                        continue;
                    session::CreativeItem item;
                    item.entryId = id++;
                    item.info.name = name;
                    item.info.count = 1;
                    item.info.blockRuntimeId =
                        static_cast<uint32_t>(palette.RuntimeId(palette.Registry().FindState(name)));
                    item.group = 0;
                    catalog.items.push_back(item);
                }
            }
            return catalog;
        }

        struct PageEntry {
            uint32_t item = 0; // 0 in an empty cell
            std::optional<size_t> group;
        };

        std::optional<int> TabAt(glm::vec2 at, glm::ivec2 panel,
                                 const std::array<bool, ui::kCreativeTabs>& present) {
            for (int tab = 0; tab < ui::kCreativeTabs; tab++) {
                if (!present[static_cast<size_t>(tab)])
                    continue;
                int x, y;
                bool top;
                ui::CreativeTabPos(tab, x, y, top);
                const auto left = static_cast<float>(panel.x + x),
                           above = static_cast<float>(panel.y + (top ? y : y + 4));
                const float below = top ? static_cast<float>(panel.y) : above + 28.0f;
                if (at.x >= left && at.x < left + 26.0f && at.y >= above && at.y < below)
                    return tab;
            }
            return std::nullopt;
        }
    }

    // What the visible cells stand for.
    struct BedrockCreative::Page {
        glm::ivec2 panel;
        bool scrollable = false;
        std::array<bool, ui::kCreativeTabs> tabs{};
        std::array<PageEntry, creative_scroll::kVisibleCells> entries;

        const PageEntry* At(const ui::SceneHit& hit) const {
            const auto* control = std::get_if<ui::ControlRef>(&hit.target);
            return control && control->kind == ui::ControlKind::CatalogItem
                       ? &entries[static_cast<size_t>(control->index)]
                       : nullptr;
        }
        float TrackTop() const {
            return static_cast<float>(panel.y + creative_scroll::kTrackTop);
        }
    };

    void BedrockCreative::ReadCatalog(const GameSession* live) {
        if (catalogSession == live &&
            (live ? live->Carried().creative.version == catalogVersion : !catalog.items.empty()))
            return;
        catalogSession = live;
        catalog = live ? live->Carried().creative : PreviewCatalog();
        // The version must describe this snapshot, not a second read that
        // can already belong to a newer CreativeContent packet.
        catalogVersion = catalog.version;
        listed.reset();
        expandedGroups.clear();
        scroll = 0.0f;
    }

    void BedrockCreative::ListCells() {
        const bool searching = tab == ui::kCreativeSearchTab;
        Listing wanted{tab, expandedGroups, searching ? str::Lower(search) : std::string(),
                       i18n::Lang::Get().Version()};
        if (listed == wanted)
            return;
        listed = std::move(wanted);
        if (searching) {
            auto& assets = ui::UiAssets::Instance();
            const std::string& needle = listed->needle;
            cells = perlin::creative::Search(catalog, [&](const auto& item) {
                return needle.empty() || str::Lower(item.info.customName).contains(needle) ||
                       str::Lower(assets.ItemName(item.info.name, item.info.aux)).contains(needle) ||
                       str::Lower(item.info.name).contains(needle);
            });
        } else if (tab != ui::kCreativeSurvivalTab) {
            cells = perlin::creative::Category(
                catalog, perlin::creative::kTabCategories[static_cast<size_t>(tab)], expandedGroups);
        } else {
            cells.clear();
        }
        cellNames.assign(cells.size(), {});
    }

    const std::string& BedrockCreative::CellName(size_t cell) {
        std::string& name = cellNames[cell];
        if (!name.empty())
            return name;
        const size_t index = cells[cell].index;
        if (cells[cell].IsHeader()) {
            name = i18n::Tr(catalog.groups[index].name);
        } else {
            const auto& info = catalog.items[index].info;
            name = info.customName.empty() ? ui::UiAssets::Instance().ItemName(info.name, info.aux)
                                           : info.customName;
        }
        return name;
    }

    BedrockCreative::Page BedrockCreative::Layout(InventoryFrame& frame, ui::CreativeView& view) {
        Page page{.panel = {(frame.guiW - ui::kCreativeW) / 2, (frame.guiH - ui::kCreativeH) / 2}};
        for (const auto& group : catalog.groups)
            if (const int category = perlin::creative::TabForCategory(group.category); category >= 0)
                page.tabs[static_cast<size_t>(category)] = true;
        page.tabs[ui::kCreativeSearchTab] = true;
        page.tabs[ui::kCreativeSurvivalTab] = true;
        tab = std::clamp(tab, 0, ui::kCreativeTabs - 1);
        if (!page.tabs[static_cast<size_t>(tab)])
            tab = ui::kCreativeSearchTab;

        ListCells();
        const int rows = creative_scroll::RowCount(cells.size());
        page.scrollable = rows > creative_scroll::kVisibleRows;
        scroll =
            page.scrollable ? creative_scroll::Wheel(scroll, frame.host.inputManager.Scroll(), rows) : 0.0f;
        int firstRow = creative_scroll::FirstRow(scroll, rows);
        if (const char* row = PERLIN_ENV("PERLIN_PREVIEW_ROW"))
            firstRow = std::clamp(std::atoi(row), 0, std::max(0, rows - creative_scroll::kVisibleRows));

        const auto first = static_cast<size_t>(firstRow * creative_scroll::kColumns);
        for (size_t i = 0; i < page.entries.size() && first + i < cells.size(); i++) {
            const auto& cell = cells[first + i];
            view.gridKinds[i] = cell.kind;
            view.gridNames[i] = CellName(first + i);
            if (cell.IsHeader()) {
                view.grid[i] = ToHudItem(catalog.groups[cell.index].icon);
                page.entries[i].group = cell.index;
            } else {
                const auto& item = catalog.items[cell.index];
                view.grid[i] = ToHudItem(item.info);
                page.entries[i].item = item.entryId;
            }
            view.grid[i].count = 1;
        }
        view.tabPresent = page.tabs;
        return page;
    }

    void BedrockCreative::Update(InventoryFrame& frame, const ui::InventoryView& inventory,
                                 InventoryPointer& pointer) {
        ReadCatalog(frame.live);
        if (!frame.live)
            if (const char* forced = PERLIN_ENV("PERLIN_PREVIEW_CREATIVETAB"))
                tab = std::atoi(forced);

        ui::CreativeView view;
        view.ReadPlayer(inventory);
        const Page page = Layout(frame, view);
        view.tab = tab;
        view.tabTitles = {i18n::TrOr("craftingScreen.tab.construction", "Construction"),
                          i18n::TrOr("craftingScreen.tab.equipment", "Equipment"),
                          i18n::TrOr("craftingScreen.tab.items", "Items"),
                          i18n::TrOr("craftingScreen.tab.nature", "Nature"),
                          i18n::TrOr("itemGroup.search", "Search Items"),
                          i18n::TrOr("itemGroup.name.inventory", "Survival Inventory")};
        view.scrollable = page.scrollable;
        view.search = search;

        auto& overlay = frame.hud.Overlay();
        pointer.hover = overlay.HasOverlay() ? frame.HitAt(frame.pointer) : ui::SceneHit{};
        view.hovered = pointer.hover;

        if (frame.acceptsPointer) {
            if (frame.left.pressed || frame.right.pressed)
                Press(frame, page, view.cursor, pointer);
            PressMiddle(frame, page, view.cursor, pointer);
            if (pointer.drag.Active())
                Drag(frame, pointer);
        }
        if (const int by = frame.host.input.TakePadTabs())
            StepTab(page, by);
        if (!frame.left.down)
            thumbGrip.reset();
        if (thumbGrip && page.scrollable)
            scroll = creative_scroll::Track(frame.pointer.y, page.TrackTop() + *thumbGrip,
                                            creative_scroll::kTravel);
        // The thumb must reflect this frame's drag, not the value before it.
        view.scroll = scroll;

        Drawn<ui::CreativeView> next{std::move(view), frame.guiW, frame.guiH};
        if (drawn != next || !overlay.HasOverlay()) {
            drawn = std::move(next);
            std::string error;
            overlay.SetOverlay(
                ui::WithInventoryClose(
                    ui::BuildCreativeScreen(drawn->view, frame.pointer, frame.guiW, frame.guiH), frame.guiW),
                error);
            overlay.MouseMove(frame.pointer.x, frame.pointer.y);
        }
        frame.FollowPointer();
    }

    void BedrockCreative::StepTab(const Page& page, int by) {
        int next = tab;
        do
            next = (next + (by < 0 ? ui::kCreativeTabs - 1 : 1)) % ui::kCreativeTabs;
        while (next != tab && !page.tabs[static_cast<size_t>(next)]);
        if (next != tab)
            SelectTab(next);
    }

    void BedrockCreative::Press(InventoryFrame& frame, const Page& page, const ui::HudItem& cursor,
                                InventoryPointer& pointer) {
        const bool primary = frame.left.pressed;
        const glm::vec2 at = frame.pointer;
        typing = Searching() && InSearchBox(at.x - page.panel.x, at.y - page.panel.y);
        auto& actions = frame.live->Inventory();
        if (const auto clicked = primary ? TabAt(at, page.panel, page.tabs) : std::nullopt) {
            if (*clicked != tab)
                SelectTab(*clicked);
        } else if (primary && page.scrollable &&
                   creative_scroll::HitTrack(at.x, at.y, page.panel.x, page.panel.y)) {
            // Keep the pointer's place inside the thumb. A click beside the thumb moves its centre there.
            const float thumbTop = page.TrackTop() + creative_scroll::kTravel * scroll;
            const bool onThumb = at.y >= thumbTop && at.y < thumbTop + creative_scroll::kThumbHeight;
            thumbGrip = onThumb ? at.y - thumbTop : creative_scroll::kThumbCenter;
        } else if (const auto* entry = page.At(pointer.hover)) {
            if (entry->group) {
                if (!expandedGroups.erase(*entry->group))
                    expandedGroups.insert(*entry->group);
            } else if (!cursor.Empty()) {
                actions.DestroyCursor();
            } else if (entry->item != 0) {
                actions.CreativeTake(entry->item, frame.shift ? QuickMove : primary ? TakeStack : TakeOne);
            }
        } else if (pointer.hover.target == ui::SceneTarget{ui::ControlRef{ui::ControlKind::DestroyItem}}) {
            actions.DestroyCursor();
        } else if (const auto slot = pointer.Slot()) {
            if (cursor.Empty() || frame.shift || pointer.drag.Active())
                frame.ClickSlot(*slot, !primary, frame.shift);
            else if (!frame.host.dispatchSlotClick(ui::SlotAddress(*slot).value(), !primary, false))
                pointer.drag.Start(!primary, *slot);
        } else if (constexpr int margin = 30;
                   !cursor.Empty() && (at.x < page.panel.x - margin || at.y < page.panel.y - margin ||
                                       at.x > page.panel.x + ui::kCreativeW + margin ||
                                       at.y > page.panel.y + ui::kCreativeH + margin)) {
            actions.DropCursor(primary);
        }
    }

    void BedrockCreative::PressMiddle(InventoryFrame& frame, const Page& page, const ui::HudItem& cursor,
                                      const InventoryPointer& pointer) {
        if (!frame.middle.down) {
            filled.clear();
            return;
        }
        auto& actions = frame.live->Inventory();
        const auto slot = pointer.Slot();
        if (const auto* entry = page.At(pointer.hover)) {
            if (frame.middle.pressed && entry->item != 0 && cursor.Empty())
                actions.CreativeTake(entry->item, TakeStack);
        } else if (slot && frame.middle.pressed) {
            if (cursor.Empty())
                actions.CreativeClone(ui::SlotAddress(*slot).value());
            else
                actions.CreativePlace(ui::SlotAddress(*slot).value());
            filled.assign(1, *slot);
        } else if (slot && !cursor.Empty() && !std::ranges::contains(filled, *slot)) {
            filled.push_back(*slot);
            actions.CreativePlace(ui::SlotAddress(*slot).value());
        }
    }

    void BedrockCreative::Drag(InventoryFrame& frame, InventoryPointer& pointer) {
        auto& drag = pointer.drag;
        if (drag.Held(frame)) {
            if (const auto slot = pointer.DropSlot())
                drag.Visit(*slot);
            return;
        }
        const bool secondary = drag.button == SlotDrag::Button::Right;
        if (const auto slot = drag.Release(*frame.live))
            frame.live->Inventory().ClickSlot(ui::SlotAddress(*slot).value(), secondary);
    }
}
