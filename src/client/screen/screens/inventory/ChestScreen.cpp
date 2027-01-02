#include "client/ui/SceneKit.hpp"
#include "client/screen/screens/inventory/InventoryBindings.hpp"
#include "client/screen/screens/inventory/ChestScreen.hpp"
#include "client/screen/screens/inventory/windows/InventoryWindow.hpp"
#include "util/Resources.hpp"
#include "client/ui/AssetServices.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/systems/i18n/Lang.hpp"

#include "client/systems/resources/TexturePack.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/FormInteraction.hpp"
#include "client/ui/HudData.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/TextTokens.hpp"
#include "client/ui/TenFont.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/UiPatches.hpp"
#include "util/Env.hpp"
#include "util/Paths.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <functional>
#include <iterator>
#include <utility>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

namespace perlin::ui {
    namespace {
        const char* const kScreens[] = {"small_chest_screen", "large_chest_screen", "ender_chest_screen",
                                        "barrel_screen", "shulker_box_screen"};

        const HudItem* PackItem(const InventoryView& view, std::string_view collection, int index) {
            const auto slot = view.window->PackSlot(collection, index);
            return slot ? ItemAt(view, *slot) : nullptr;
        }

        class ChestData final : public UiData {
        public:
            ChestData(const InventoryView& view, UiAssets& assets) : v(view), assets(assets) {}

            bool Global(const std::string& name, json::Value& out) const override {
                if (ShowSlotHover(name)) {
                    out = json::Value(true);
                    return true;
                }
                if (v.window->CraftingGrid() > 0) {
                    const auto layout = v.bookOpen ? InventoryLayout::RecipeBook : InventoryLayout::Survival;
                    if (const auto flag = InventoryLayoutFlag(name, layout)) {
                        out = json::Value(*flag);
                        return true;
                    }
                }
                if (name == "#crafting_label_text") {
                    out = json::Value(i18n::Tr("container.crafting"));
                    return true;
                }
                if (name == "#needs_crafting_table") {
                    out = json::Value(false);
                    return true;
                }
                if (name == "#furnace_arrow_ratio" || name == "#furnace_flame_ratio") {
                    out = json::Value(static_cast<double>(name == "#furnace_arrow_ratio" ? v.furnace.cook
                                                                                         : v.furnace.burn));
                    return true;
                }
                if (auto value = v.window->PackBinding(name, v)) {
                    out = std::move(*value);
                    return true;
                }
                return patches::Binding(name, out);
            }

            int CollectionSize(const std::string& collection) const override {
                return v.window->PackSlotCount(collection, v);
            }

            bool CollectionValue(const std::string& collection, int index, const std::string& binding,
                                 json::Value& out) const override {
                const HudItem* item = PackItem(v, collection, index);
                if (!item)
                    return false;
                const auto set = [&](json::Value value) {
                    out = std::move(value);
                    return true;
                };
                const bool empty = item->Empty();
                if (binding == "#hover_text") {
                    if (empty)
                        return set(
                            json::Value(v.window->EmptySlotHint(*v.window->PackSlot(collection, index), v)));
                    const auto name =
                        item->customName.empty() ? assets.ItemName(item->name, item->aux) : std::string{};
                    return set(json::Value(InventoryHoverText(*item, name, !v.javaTooltips)));
                }
                if (binding == "#item_id_aux" || binding == "#item_renderer_data")
                    return set(json::Value(empty ? 0.0 : 1.0));
                if (binding == "#show_item")
                    return set(json::Value(!empty));
                if (binding == "#inventory_stack_count")
                    return set(
                        json::Value(!empty && item->count > 1 ? std::to_string(item->count) : std::string()));
                if (binding == "#stack_count_visible")
                    return set(json::Value(!empty && item->count > 1));
                if (binding == "#item_durability_visible")
                    return set(json::Value(!empty && item->maxDamage > 0 && item->aux > 0));
                if (binding == "#item_durability_total_amount")
                    return set(json::Value(static_cast<double>(item->maxDamage)));
                if (binding == "#item_durability_current_amount")
                    return set(json::Value(static_cast<double>(std::max(0, item->maxDamage - item->aux))));
                if (binding == "#item_storage_visible" || binding == "#inactive_item" ||
                    binding == "#slot_selected" || binding == "#is_selected_slot" ||
                    binding == "#is_item_locked" || binding == "#item_lock_cell_image_visible")
                    return set(json::Value(false));
                // Background 0 is the plain slot and modifier 0 no icon. The other values mark recipe
                // book entries.
                if (binding == "#item_storage_total_amount" || binding == "#item_storage_current_amount" ||
                    binding == "#container_item_background" || binding == "#container_item_modifier")
                    return set(json::Value(0.0));
                if (binding == "#empty_armor_image_visible" || binding == "#empty_offhand_image_visible")
                    return set(json::Value(empty));
                return false;
            }

        private:
            const InventoryView& v;
            UiAssets& assets;
        };

        bool ClosesScreen(const LNode& n) {
            const auto* mappings = n.Get("button_mappings");
            return mappings && std::ranges::any_of(mappings->ArrayOrEmpty(), [](const json::Value& mapping) {
                       const auto* to = mapping.Find("to_button_id");
                       return to && to->StringOrEmpty() == "button.menu_exit";
                   });
        }

        // Packs draw their slots as slot panels or as plain buttons. Until the items arrive, a pack
        // menu may show nothing but its close button.
        bool HasAnimatedControl(const LNode& n, const InventoryView& view, bool empty) {
            if (!n.visible)
                return false;
            if (n.enabled && (n.type == "input_panel" || n.type == "button") &&
                (view.window->PackSlot(n.collection, n.index) || (empty && ClosesScreen(n))))
                return true;
            return std::ranges::any_of(n.kids, [&](const auto& child) {
                return HasAnimatedControl(*child, view, empty);
            });
        }

        bool HasContainerControl(const std::vector<SceneNode>& nodes) {
            return std::ranges::any_of(nodes, [](const SceneNode& node) {
                const auto* slot = std::get_if<SlotRef>(&node.target);
                const auto* control = std::get_if<ControlRef>(&node.target);
                return (slot && slot->part == SlotPart::Container) ||
                       (control && control->kind == ControlKind::PlaceOne) ||
                       HasContainerControl(node.children);
            });
        }

        // The pictures that a menu names itself, each once.
        std::vector<std::string> PicturesOf(const Node& menu) {
            std::vector<std::string> pictures;
            std::unordered_set<std::string_view> known;
            const auto walk = [&](const auto& self, const Node& node) -> void {
                if (const auto* texture = node.props.Find("texture");
                    texture && texture->StringOrEmpty().starts_with("textures/") &&
                    known.insert(texture->StringOrEmpty()).second)
                    pictures.push_back(texture->StringOrEmpty());
                for (const auto& child : node.children)
                    self(self, *child);
                if (node.gridTemplate)
                    self(self, *node.gridTemplate);
            };
            walk(walk, menu);
            return pictures;
        }

        const LNode* FindNode(const LNode& n, const std::string& id) {
            return findNodeIf(n, [&](const LNode& node) {
                return node.id == id;
            });
        }

        template <class Fn> void VisitScrollViews(const LNode& n, const Fn& fn) {
            if (!n.visible)
                return;
            if (n.type == "scroll_view" && n.scrollRange > 0)
                fn(n);
            for (const auto& kid : n.kids)
                VisitScrollViews(*kid, fn);
        }
    }

    std::string ChestScreenName(const std::string& titleKey, int rows) {
        if (titleKey == "container.enderchest")
            return "ender_chest_screen";
        if (titleKey == "container.barrel")
            return "barrel_screen";
        if (titleKey == "container.shulkerbox")
            return "shulker_box_screen";
        return rows > 3 ? "large_chest_screen" : "small_chest_screen";
    }

    ChestUi::ChestUi(UiAssets& assets) : assets(assets) {
        animations.Bind(services, library);
        services.radioSelection = &radioSelection;
        services.scrollOffsets = &scrollOffsets;
        services.factoryTemplate = [this](DeferredFactory& factory) {
            if (factory.attempted)
                return factory.compiled;
            BuildReport report;
            auto compiled = CompileFactory(library, factory, report);
            if (compiled)
                PrepareMenu(library, animations.definitions, *compiled);
            return compiled;
        };
        factoryTemplates.Bind(
            services,
            [this]() -> UiLibrary& {
                return library;
            },
            [this](Node& node) {
                PrepareMenu(library, animations.definitions, node);
            });
        BindAssetServices(services);
        RegisterHudRenderers(emitter, hudState, services);
        RegisterPlayerPreviews(emitter);
        emitter.Register("inventory_item_renderer", [this](const LNode& n, SceneWriter& w) {
            // The selected item is a global cursor binding, even inside a collection row.
            // AddInventoryCursor already draws it above the menu.
            if (n.src && std::ranges::any_of(n.src->bindings, [](const auto& binding) {
                    const auto* name = binding.Find("binding_name");
                    return name && name->StringOrEmpty() == "#inventory_selected_item";
                }))
                return;
            const HudItem* item = current ? PackItem(*current, n.collection, n.index) : nullptr;
            if (item && !item->Empty())
                w.Item(n.ax, n.ay, n.w, n.h, n.layer, item->Key(), n.alpha, item->enchanted);
        });
        // The result of a smithing table, larger than in its slot.
        emitter.Register("equipment_preview_renderer", [this](const LNode& n, SceneWriter& w) {
            const HudItem* item = current ? PackItem(*current, "smithing_table_result_items", 0) : nullptr;
            if (item && !item->Empty())
                w.Item(n.ax, n.ay, n.w, n.h, n.layer, item->Key(), n.alpha, item->enchanted);
        });
        emitter.SetSlotFinder([this](const LNode& n) {
            return current && n.type == "input_panel" ? current->window->PackSlot(n.collection, n.index)
                                                      : std::nullopt;
        });
        emitter.SetWidgetNamer([this](const LNode& n) {
            const bool gameToggle =
                n.type == "toggle" && !n.Bool("radio_toggle_group", false) &&
                (!current || PackWidgets::ownedByGame(n, ChestData(*current, this->assets)));
            return gameToggle ? std::string() : PackWidgets::command(n);
        });
        emitter.SetEditText([this](const LNode& n, std::string& text, std::string&, bool& focused) {
            widgets.readText(n, text, focused);
            return true;
        });
    }

    ChestUi::~ChestUi() {
        DropPendingTree();
        if (worker.joinable())
            worker.join();
    }

    void ChestUi::ResetInteraction() {
        animations.Restart();
        radioSelection.clear();
        scrollOffsets.clear();
        scrollDrag = {};
        const bool changed = widgets.changed();
        widgets.clear();
        if (changed) {
            services.controlOverrides = nullptr;
            evalCache.Reset();
            layout = nullptr;
        }
        ++interactionRevision;
    }

    std::string_view ChestUi::PointerAction(const SceneHit& hit, bool secondary) {
        const bool animate = !animations.host.observedEvents.empty();
        if (animate)
            animations.Sample();
        const auto action = emitter.FirePointerAction(animate ? &animations.host : nullptr, hit, secondary);
        if (animate && !action.empty())
            ++interactionRevision;
        return action;
    }

    bool ChestUi::PressWidget(std::string_view command) {
        if (widgets.stopEditing())
            ++interactionRevision;
        if (SelectRadio(command, radioSelection)) {
            scrollOffsets.clear();
            scrollDrag = {};
            ++interactionRevision;
            return true;
        }
        if (!layout || !widgets.press(*layout, command))
            return false;
        ShowWidgets();
        return true;
    }

    void ChestUi::ShowWidgets() {
        if (widgets.changed() && widgets.bind(services)) {
            evalCache.Reset();
            layout = nullptr;
        }
        ++interactionRevision;
    }

    void ChestUi::ScrollTo(const LNode& view, float offset) {
        if (offset == view.scrollOffset)
            return;
        scrollOffsets.insert_or_assign(view.instanceKey, offset);
        ++interactionRevision;
    }

    bool ChestUi::ScrollPointer(float x, float y, bool pressed, bool down) {
        if (!layout)
            return false;
        const LNode* view = nullptr;
        SceneEmitter::ScrollThumb thumb;
        VisitScrollViews(*layout, [&](const LNode& candidate) {
            const LNode* box = findNodeIf(candidate, SceneEmitter::IsScrollBar);
            if (!box)
                return;
            const auto bar = SceneEmitter::ThumbOf(*box);
            if (scrollDrag.active ? candidate.instanceKey == draggedView
                                  : bar.Bar().Contains(bar.horizontal ? y : x, bar.horizontal ? x : y)) {
                view = &candidate;
                thumb = bar;
            }
        });
        if (!view) {
            scrollDrag = {};
            return false;
        }
        float offset = view->scrollOffset;
        const bool captured = scrollDrag.Update(thumb.Bar(), thumb.horizontal, view->scrollViewportLength, x,
                                                y, pressed, down, offset);
        if (captured)
            draggedView = view->instanceKey;
        ScrollTo(*view, offset);
        return captured;
    }

    void ChestUi::Scroll(float delta, float x, float y) {
        if (delta == 0 || !layout)
            return;
        const LNode* pointed = nullptr;
        const LNode* longest = nullptr;
        VisitScrollViews(*layout, [&](const LNode& view) {
            if (x >= view.ax && x < view.ax + view.w && y >= view.ay && y < view.ay + view.h)
                pointed = &view;
            if (!longest || view.scrollRange > longest->scrollRange)
                longest = &view;
        });
        const LNode* view = pointed ? pointed : longest;
        if (!view)
            return;
        const float speed = std::clamp(static_cast<float>(view->Num("scroll_speed", 16.0)), 0.f, 65536.f);
        ScrollTo(*view, std::clamp(view->scrollOffset - delta * speed, 0.f, view->scrollRange));
    }

    unsigned ChestUi::InteractionRevision() const {
        return interactionRevision + ProfileImages::Instance().Revision();
    }

    bool ChestUi::CanBuild(std::string_view screen) const {
        if (!Ready())
            return false;
        const auto dot = screen.find('.');
        const auto ns =
            dot == std::string_view::npos ? std::string("chest") : std::string(screen.substr(0, dot));
        return overriddenNamespaces.contains(ns);
    }

    void ChestUi::Reset() {
        if (worker.joinable())
            worker.join();
        state = 0;
        key.clear();
        problem.clear();
        DropLayouts();
        trees.clear();
        overriddenNamespaces.clear();
        library = UiLibrary{};
        factoryTemplates.Clear();
        hudState = HudState{};
        current = nullptr;
        dumped.clear();
    }

    void ChestUi::DropLayouts() {
        DropPendingTree();
        recentLayouts.clear();
        evalCache.Reset();
        layout = nullptr;
        drawnMenu.reset();
        const bool fades = animations.screenFades;
        animations = ContainerAnimations{};
        animations.screenFades = fades;
        contextualTree.reset();
        contextualKey.clear();
        prewarmed = 0;
    }

    void ChestUi::DropPendingTree() {
        if (pendingTree.valid())
            pendingTree.wait();
        pendingTree = {};
        pendingKey.clear();
    }

    void ChestUi::ShowLayout(std::string wanted, Layout shown) {
        constexpr size_t maxRecent = 4;
        if (contextualTree) {
            if (recentLayouts.size() == maxRecent)
                recentLayouts.erase(recentLayouts.begin());
            recentLayouts.push_back({std::move(contextualKey), std::move(contextualTree),
                                     std::move(evalCache), std::move(animations.host)});
        }
        contextualKey = std::move(wanted);
        contextualTree = std::move(shown.tree);
        evalCache = std::move(shown.cache);
        animations.host = std::move(shown.animations);
        layout = nullptr;
        drawnMenu.reset();
        ResetInteraction();
    }

    bool ChestUi::SelectLayout(const std::string& screen, const std::string& title) {
        const std::string wanted = screen + '\n' + title;
        if (contextualKey == wanted)
            return true;
        if (const auto kept = std::ranges::find(recentLayouts, wanted, &Layout::key);
            kept != recentLayouts.end()) {
            Layout shown = std::move(*kept);
            recentLayouts.erase(kept);
            ShowLayout(wanted, std::move(shown));
            return true;
        }
        if (pendingTree.valid()) {
            if (pendingTree.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            Layout shown;
            shown.tree = pendingTree.get();
            if (std::exchange(pendingKey, {}) == wanted) {
                if (shown.tree)
                    PrepareMenu(library, animations.definitions, *shown.tree);
                ShowLayout(wanted, std::move(shown));
                return true;
            }
        }
        const std::string reference = screen.contains('.') ? screen : "chest." + screen;
        auto vars = ChestTitleVariables(title);
        if (platform::kMobile && reference.starts_with("virtual_container.")) {
            vars["$desktop_screen"] = json::Value(false);
            vars["$pocket_screen"] = json::Value(true);
            vars["$touch"] = json::Value(true);
            vars["$touch_supported"] = json::Value(true);
        }
        pendingKey = wanted;
        // Resolve control templates and prepare images off the render thread.
        pendingTree = std::async(std::launch::async,
                                 [this, reference, vars = std::move(vars), vanilla = assets.VanillaRoot()] {
                                     constexpr auto patience = std::chrono::milliseconds(80);
                                     const auto deadline = std::chrono::steady_clock::now() + patience;
                                     BuildReport report;
                                     auto tree = BuildTree(library, reference, vars, report, true);
                                     if (tree)
                                         assets.PrepareImages(vanilla, PicturesOf(*tree), deadline);
                                     return tree;
                                 });
        return false;
    }

    void ChestUi::Prewarm(int guiW, int guiH) {
        struct Chest {
            const char *screen, *title;
            int rows;
        };
        static constexpr Chest common[] = {{"small_chest_screen", "container.chest", 3},
                                           {"large_chest_screen", "container.chestDouble", 6}};
        if (prewarmed >= std::size(common) || !CanBuild(common[prewarmed].screen))
            return;
        const Chest& chest = common[prewarmed];
        InventoryView view;
        view.chestRows = chest.rows;
        view.window = &chestWindow;
        view.chestItems.resize(static_cast<size_t>(chest.rows) * 9);
        view.title = i18n::Tr(chest.title);
        if (!Prepare(chest.screen, view.title))
            return;
        ++prewarmed;
        Evaluate(view, chest.screen, guiW, guiH);
    }

    void ChestUi::Warm(const std::vector<std::string>& packDirs) {
        const std::string wanted = WarmKey(packDirs);
        if (state.load() == 1)
            return;
        if (state.load() != 0 && wanted == key)
            return;
        if (worker.joinable())
            worker.join();
        key = wanted;
        state = 1;
        dumped.clear();
        DropLayouts();
        const std::string vanilla = assets.VanillaRoot();
        worker = std::thread([this, packDirs, vanilla]() {
            const std::string data = paths::DataDir();
            std::vector<std::string> roots = ExtractPackUi(data, "pack_ui_chest");
            for (size_t i = packDirs.size(); i-- > 0;)
                roots.push_back(packDirs[i] + "/ui");
            roots.push_back(data + "/ui");
            roots.push_back(data + "/ui_defaults");
            roots.push_back(vanilla + "/ui");
            patches::AddRoots(roots);
            library.SetRoots(roots);
            factoryTemplates.Clear();
            trees.clear();
            problem.clear();
            overriddenNamespaces.clear();
            if (!library.Scan()) {
                problem = "no ui folder";
                state = 3;
                return;
            }
            // The last two roots contain Perlin defaults and vanilla samples.
            // Only an actual pack/user chest override needs the JSON renderer.
            for (const char* ns : {"chest", "crafting", "horse", "furnace", "blast_furnace", "smoker",
                                   "smithing_table", "smithing_table_2", "virtual_container"})
                if (library.DefinedBefore(ns, roots.size() - 2))
                    overriddenNamespaces.insert(ns);
            // The first one only opens the panel of the second.
            if (overriddenNamespaces.contains("smithing_table_2"))
                overriddenNamespaces.insert("smithing_table");
            if (!overriddenNamespaces.contains("chest")) {
                state = 2;
                return;
            }
            Vars vars = ChestTitleVariables(std::string());
            for (const char* screen : kScreens) {
                BuildReport report;
                if (auto tree = BuildTree(library, std::string("chest.") + screen, vars, report, true))
                    trees[screen] = std::move(tree);
            }

            if (!trees.contains("small_chest_screen") || !trees.contains("large_chest_screen")) {
                problem = "chest.small_chest_screen / chest.large_chest_screen could not be built";
                state = 2;
                return;
            }
            state = 2;
        });
    }

    uint64_t ChestUi::ContentGeneration() const {
        return (i18n::Lang::Get().Version() << 32) ^ assets.Generation() ^
               ((uint64_t(McFont::Instance().Version()) + TenFont::Revision() +
                 (uint64_t(TextTokenRevision() + patches::BindingRevision()) << 20))
                << 8);
    }

    const LNode* ChestUi::Evaluate(const InventoryView& view, const std::string& screen, int guiW, int guiH) {
        while (!SelectLayout(screen, view.title))
            pendingTree.wait();
        const Node* tree = contextualTree.get();
        if (!tree && !screen.contains('.')) {
            const auto fallback =
                trees.find(view.chestRows > 3 ? "large_chest_screen" : "small_chest_screen");
            if (fallback == trees.end())
                return nullptr;
            tree = fallback->second.get();
        }
        if (!tree)
            return nullptr;
        ChestData data(view, assets);
        // Reuse unchanged slot controls. Item artwork, cursor and tooltip still read the live view.
        services.contentGeneration = ContentGeneration();
        animations.Sample();
        layout = EvaluateTree(*tree, data, services, evalCache, static_cast<float>(guiW),
                              static_cast<float>(guiH));
        return layout;
    }

    bool ChestUi::Build(const InventoryView& view, const std::string& screen, glm::vec2 pointer, int guiW,
                        int guiH, SceneDoc& doc, float (&panel)[4]) {
        if (!CanBuild(screen))
            return false;
        // The pointer mostly moves from one slot to the next. Then only the tooltip is another.
        const auto generation = ContentGeneration();
        const bool known = layout && drawnMenu && !animations.Active() &&
                           drawnMenu->Matches(view, screen, guiW, guiH, InteractionRevision(), generation) &&
                           !emitter.PointerMoved(pointer.x, pointer.y);
        const LNode* root = known ? layout : Evaluate(view, screen, guiW, guiH);
        if (!root)
            return false;
        if (known) {
            doc = drawnMenu->doc;
        } else {
            current = &view;
            emitter.SetPointer(pointer.x, pointer.y);
            doc = emitter.Emit(*root, static_cast<float>(guiW), static_cast<float>(guiH), EmitLayout::Chest);
            current = nullptr;
        }
        if (!known) {
            const bool empty = std::ranges::all_of(view.chestItems, &HudItem::Empty);
            // A fade-in can hide every slot on its first frame. Validate once controls settle.
            if (!HasContainerControl(doc.scene.nodes) && !SceneHasId(doc, "radio:", true) &&
                !SceneHasTarget(doc, SlotRef{SlotPart::Inventory, 0}) &&
                !(empty && SceneHasId(doc, "close")) &&
                !(animations.Active() && HasAnimatedControl(*root, view, empty))) {
                animations.host.animating = false;
                problem = "the UI files produced no controls";
                if (PERLIN_ENV("PERLIN_UI_DUMP"))
                    file::Write(std::filesystem::path(paths::DataDir()) / "ui_generated" / (screen + ".txt"),
                                DumpScene(doc));
                drawnMenu.reset();
                return false;
            }
            // The layout can open another revision, for example by scrolling to its start.
            drawnMenu.emplace(view, screen, guiW, guiH, InteractionRevision(), generation, doc);
        }
        SceneBuilder cursor(doc.scene.lists["cursor"]);
        AddInventoryCursor(cursor, view.cursor, pointer);
        SceneBuilder tooltip(doc.scene.lists["tooltip"]);
        if (const auto* text = emitter.SlotTooltipOverride(view.hovered)) {
            if (view.cursor.Empty() && !text->empty())
                AddTooltip(tooltip, {{*text}}, static_cast<int>(pointer.x), static_cast<int>(pointer.y), guiW,
                           guiH);
        } else {
            AddInventoryTooltip(tooltip, view, pointer, guiW, guiH);
        }
        ui::kit::TopLayer(doc.scene.nodes, static_cast<float>(guiW), static_cast<float>(guiH), "1000",
                          doc.scene.lists["cursor"], doc.scene.lists["tooltip"]);

        const float fallbackH = static_cast<float>(view.window->Size(view).y);
        panel[0] = static_cast<float>(guiW - kInvPanelW) * 0.5f;
        panel[1] = (static_cast<float>(guiH) - fallbackH) * 0.5f;
        panel[2] = static_cast<float>(kInvPanelW);
        panel[3] = fallbackH;
        const LNode* p = FindNode(*root, "root_panel");
        if (!p)
            p = FindNode(*root, "root_screen_panel");
        if (p && p->w > 0 && p->h > 0) {
            panel[0] = p->ax;
            panel[1] = p->ay;
            panel[2] = p->w;
            panel[3] = p->h;
        }

        if (dumped.insert(screen).second) {
            for (const std::string& u : emitter.UnknownRenderers())
                Log("chest", "custom renderer not implemented: {}", u);
            if (PERLIN_ENV("PERLIN_UI_DUMP"))
                file::Write(std::filesystem::path(paths::DataDir()) / "ui_generated" / (screen + ".txt"),
                            DumpScene(doc));
        }
        return true;
    }
}
