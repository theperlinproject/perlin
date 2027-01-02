#include "client/screen/screens/inventory/ChestScreen.hpp"
#include "client/screen/screens/inventory/InventoryPointer.hpp"
#include "client/screen/screens/inventory/windows/InventoryWindow.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace {
    using namespace perlin;

    const ui::SceneNode* Find(const std::vector<ui::SceneNode>& nodes, auto&& match) {
        for (const auto& node : nodes) {
            if (match(node))
                return &node;
            if (const auto* found = Find(node.children, match))
                return found;
        }
        return nullptr;
    }

    // One pack replacing the player's inventory and the chest, as servers do.
    struct Rig {
        explicit Rig(const std::filesystem::path& pack) : chest(test::G().uiAssets) {
            view.chestRows = 3;
            view.chestItems.resize(27);
            chest.Warm({pack.string()});
            for (int i = 0; i < 400 && !chest.Ready(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        bool Build(const std::string& screen) {
            float panel[4]{};
            return chest.Build(view, screen, {}, 320, 240, scene, panel);
        }
        bool Draws(const std::string& texture) const {
            return Find(scene.scene.nodes, [&](const auto& node) {
                return node.src == texture;
            });
        }
        bool ShowsPlayer(const std::string& cls) const {
            return Find(scene.scene.nodes, [&](const auto& node) {
                return node.cls == cls;
            });
        }
        float Top(const std::string& texture) const {
            float top = 0;
            Find(scene.scene.nodes, [&](const auto& node) {
                top = node.src == texture ? node.y : top;
                return node.src == texture;
            });
            return top;
        }
        std::string WidgetEndingWith(const std::string& name) const {
            const auto* node = Find(scene.scene.nodes, [&](const auto& candidate) {
                return candidate.id.starts_with("widget:") && candidate.id.ends_with(name);
            });
            return node ? node->id : std::string();
        }

        ui::ChestUi chest;
        ui::InventoryView view;
        ui::SceneDoc scene;
    };

    void WritePack(const std::filesystem::path& pack) {
        std::filesystem::create_directories(pack / "ui");
        std::ofstream(pack / "ui" / "_ui_defs.json")
            << R"({"ui_defs":["ui/chest_screen.json","ui/inventory_screen.json"]})";
        std::ofstream(pack / "ui" / "inventory_screen.json") << R"json({
            "namespace": "crafting",
            "inventory_screen": {"type":"panel", "controls":[
                {"slot@crafting.slot":{"$items":"hotbar_items"}},
                {"output@crafting.slot":{"$items":"crafting_output_items","$pressed":"button.try_menu_exit"}},
                {"helmet@crafting.slot":{"$items":"armor_items"}}
            ]},
            "slot": {"type":"input_panel", "size":[18,18], "collection_name":"$items", "collection_index":0,
                "$pressed|default":"button.container_take_all_place_all",
                "controls":[
                {"cell":{"type":"image","texture":"textures/cell","bindings":[
                    {"binding_type":"collection","binding_collection_name":"$items",
                        "binding_name":"#container_item_background","binding_name_override":"#kind"},
                    {"binding_type":"view","source_property_name":"(#kind = 0)","target_property_name":"#visible"}]}},
                {"outline":{"type":"image","texture":"textures/outline","bindings":[
                    {"binding_type":"collection","binding_collection_name":"$items",
                        "binding_name":"#empty_armor_image_visible","binding_name_override":"#visible"}]}},
                {"button":{"type":"button","button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"$pressed","mapping_type":"pressed"}]}}
            ]}
        })json";
        std::ofstream(pack / "ui" / "chest_screen.json") << R"json({
            "namespace": "chest",
            "small_chest_screen": {"type":"panel", "controls":[
                {"close":{"type":"button","size":[20,20],"button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.menu_exit","mapping_type":"pressed"}]}},
                {"rotate":{"type":"toggle","size":[20,20],"toggle_default_state":false,
                    "property_bag":{"#toggle_state":true},
                    "checked_control":"on","unchecked_control":"off","controls":[
                        {"on":{"type":"image","texture":"textures/on"}},
                        {"off":{"type":"image","texture":"textures/off"}}]}},
                {"spinning":{"type":"custom","renderer":"paper_doll_renderer","rotation":"auto","size":[20,20],"bindings":[
                    {"binding_type":"view","source_control_name":"rotate","source_property_name":"(not #toggle_state)",
                        "target_property_name":"#visible"}]}},
                {"dragged":{"type":"custom","renderer":"paper_doll_renderer","rotation":"gesture_x","size":[20,20],"bindings":[
                    {"binding_type":"view","source_control_name":"rotate","source_property_name":"#toggle_state",
                        "target_property_name":"#visible"}]}},
                {"search":{"type":"edit_box","size":[60,12],"text_control":"query","max_length":8,"controls":[
                    {"query":{"type":"label","text":"#item_name","property_bag":{"#item_name":""}}}]}},
                {"found":{"type":"image","texture":"textures/found","size":[8,8],"bindings":[
                    {"binding_type":"view","source_control_name":"query","source_property_name":"(#item_name = 'cape')",
                        "target_property_name":"#visible"}]}},
                {"left@chest.list":{"anchor_from":"top_left","anchor_to":"top_left","$row":"textures/left"}},
                {"right@chest.list":{"anchor_from":"top_right","anchor_to":"top_right","$row":"textures/right"}}
            ]},
            "list": {"type":"scroll_view","size":[100,100],"scroll_speed":10,"scroll_view_port":"port",
                "scroll_content":"rows","controls":[
                {"port":{"type":"panel","controls":[
                    {"rows":{"type":"panel","size":[100,300],"anchor_from":"top_left","anchor_to":"top_left","controls":[
                        {"row":{"type":"image","texture":"$row","size":[90,300]}}]}}]}}
            ]},
            "large_chest_screen@chest.small_chest_screen": {}
        })json";
    }
}

namespace {
    bool Shows(const ui::InventoryView& view, const ui::SceneTarget& target) {
        return ui::SceneHasTarget(ui::BuildInventoryScreen(view, {}, 640, 480), target);
    }

    TEST(ContainerScreen, WindowKinds) {
        using ui::ControlKind, ui::ControlRef, ui::SlotPart, ui::SlotRef;
        struct Kind {
            const char* name;
            const ui::InventoryWindow& window;
            int slots; // in the container
            bool book = false;
        };
        const Kind kinds[] = {{"player", ui::playerWindow, 0, true},
                              {"workbench", ui::workbenchWindow, 0, true},
                              {"chest", ui::chestWindow, 27},
                              {"furnace", ui::furnaceWindow, 3},
                              {"horse", ui::horseWindow, 0},
                              {"hopper", ui::hopperWindow, 5},
                              {"dispenser", ui::dispenserWindow, 9},
                              {"brewing", ui::brewingWindow, 5},
                              {"brewing without fuel", ui::brewingWindowWithoutFuel, 4},
                              {"enchanting", ui::enchantingWindow, 2},
                              {"anvil", ui::anvilWindow, 3},
                              {"beacon", ui::beaconWindow, 1},
                              {"villager", ui::villagerWindow, 3},
                              {"smithing", ui::smithingWindow, 3},
                              {"java smithing", *ui::WorkstationWindow(java::WindowKind::Smithing), 4},
                              {"loom", *ui::WorkstationWindow(java::WindowKind::Loom), 4}};
        for (const auto& kind : kinds) {
            ui::InventoryView view;
            view.window = &kind.window;
            view.chestRows = 3;
            view.chestItems.resize(27);
            const std::string name = std::string(kind.name) + " window ";
            EXPECT_TRUE(Shows(view, SlotRef{SlotPart::Inventory, 0}))
                << (name + "shows the player's items").c_str();
            EXPECT_TRUE(Shows(view, SlotRef{SlotPart::Inventory, 35}))
                << (name + "shows the player's items").c_str();
            EXPECT_TRUE(kind.slots == 0 || Shows(view, SlotRef{SlotPart::Container, kind.slots - 1}))
                << (name + "shows exactly its own slots").c_str();
            EXPECT_FALSE(Shows(view, SlotRef{SlotPart::Container, kind.slots}))
                << (name + "shows exactly its own slots").c_str();
            EXPECT_EQ(Shows(view, ControlRef{ControlKind::RecipeBook}), kind.book)
                << (name + "offers the recipe book only next to a crafting grid").c_str();
        }
        ui::InventoryView player;
        EXPECT_TRUE(Shows(player, SlotRef{SlotPart::Offhand})) << "the player's window has an offhand slot";
        player.window = &ui::playerWindowWithoutOffhand;
        EXPECT_FALSE(Shows(player, SlotRef{SlotPart::Offhand})) << "1.8.9 has no offhand slot";
        ui::InventoryView lectern;
        lectern.window = ui::WorkstationWindow(java::WindowKind::Lectern);
        EXPECT_FALSE(Shows(lectern, SlotRef{SlotPart::Inventory, 0})) << "a lectern only shows its book";

        EXPECT_EQ(ui::horseWindow.PackSlot("container_items", 0), (SlotRef{SlotPart::Horse, 2}))
            << "each window maps a pack's collections to its own slots";
        EXPECT_EQ(ui::workbenchWindow.PackSlot("crafting_input_items", 8), (SlotRef{SlotPart::Workbench, 8}));
        EXPECT_EQ(ui::smokerWindow.PackSlot("smoker_fuel_items", 0), (SlotRef{SlotPart::Container, 1}));
        EXPECT_FALSE(ui::chestWindow.PackSlot("smoker_fuel_items", 0));
    }

    TEST(ContainerScreen, SmithingTableShowsWhatIsMissing) {
        using ui::ControlKind, ui::ControlRef, ui::SlotPart, ui::SlotRef;
        const ui::SceneTarget error{ControlRef{ControlKind::SmithingError}};
        ui::InventoryView view;
        view.window = &ui::smithingWindow;
        view.chestItems.resize(3);
        const auto hint = [&](int slot) {
            return !view.window->EmptySlotHint({SlotPart::Container, slot}, view).empty();
        };
        const auto flag = [&](const char* name) {
            const auto value = view.window->PackBinding(name, view);
            return value && value->BoolOr();
        };
        EXPECT_TRUE(Shows(view, SlotRef{SlotPart::Output}));
        EXPECT_TRUE(hint(0));
        EXPECT_FALSE(hint(1)) << "without a template nobody knows what fits";
        EXPECT_TRUE(flag("#show_input_overlay_templates"));

        view.chestItems[0] = {.name = "minecraft:coast_armor_trim_smithing_template", .count = 1};
        EXPECT_TRUE(hint(1));
        EXPECT_TRUE(flag("#show_input_overlay_armors"));
        EXPECT_FALSE(flag("#show_input_overlay_armors_and_tools"));
        EXPECT_TRUE(flag("#show_material_overlay_all"));
        view.chestItems[0].name = "minecraft:netherite_upgrade_smithing_template";
        EXPECT_TRUE(flag("#show_input_overlay_armors_and_tools"));
        EXPECT_TRUE(flag("#show_material_overlay_ingot"));

        view.chestItems[1] = {.name = "minecraft:iron_sword", .count = 1};
        EXPECT_FALSE(Shows(view, error)) << "a slot is still free";
        view.chestItems[2] = {.name = "minecraft:netherite_ingot", .count = 1};
        EXPECT_TRUE(Shows(view, error));
        EXPECT_TRUE(flag("#cross_out_icon"));
        view.output = {.name = "minecraft:netherite_sword", .count = 1};
        EXPECT_FALSE(Shows(view, error));
        EXPECT_EQ(view.window->StandItem(view)->name, "minecraft:netherite_sword");

        EXPECT_EQ(ui::smithingWindow.PackSlot("smithing_table_result_items", 0), (SlotRef{SlotPart::Output}));
        EXPECT_EQ(ui::smithingWindow.PackSlot("smithing_table_input_items", 0),
                  (SlotRef{SlotPart::Container, 1}));
        EXPECT_FALSE(ui::smithingWindow.PackSlot("smithing_table_input_items", 1));
    }

    TEST(ContainerScreen, HoveredChestItemWrapsItsNameInsideTheScreen) {
        using namespace ui;
        using namespace ui::draw;

        struct TestTextures final : TextureSource {
            TexInfo Get(const std::string&) override {
                return {1, 256, 256};
            }
            int Device() const override {
                return 1;
            }
        } textures;

        constexpr int width = 320, height = 240;
        const SlotRef slot{SlotPart::Container, 20};
        const std::string name(240, '!');
        InventoryView view;
        view.window = &chestWindow;
        view.chestRows = 6;
        view.chestItems.resize(54);
        view.chestItems[slot.index] = {.name = "minecraft:paper", .count = 1, .customName = "§a§o" + name};

        const InventoryPanel panel(view, width, height);
        const glm::vec2 pointer = glm::ivec2(panel.x + 9, panel.y + 9) + view.window->SlotAt(slot);
        const auto unhovered = BuildInventoryScreen(view, pointer, width, height);
        EXPECT_FALSE(SceneHasId(unhovered, "tip"));
        Rendered rendered;
        RenderScene(unhovered.scene, {}, textures, width, height, rendered);
        for (int hit = HitTest(rendered, pointer.x, pointer.y); hit >= 0; hit = rendered.hits[hit].parent) {
            const auto* node = rendered.hits[hit].node;
            if (node->target != SceneTarget{}) {
                view.hovered = {node->id, node->target};
                break;
            }
        }
        ASSERT_EQ(view.hovered.target, SceneTarget(slot));

        const auto hovered = BuildInventoryScreen(view, pointer, width, height);
        const auto* tooltip = Find(hovered.scene.nodes, [](const auto& node) {
            return node.id == "tip";
        });
        ASSERT_NE(tooltip, nullptr);
        EXPECT_GE(tooltip->x, 0);
        EXPECT_LE(tooltip->x + tooltip->w, width);
        EXPECT_GE(tooltip->y, 0);
        EXPECT_LE(tooltip->y + tooltip->h, height);
        ASSERT_EQ(tooltip->children.size(), 2u);
        const auto& rows = tooltip->children[1].children;
        ASSERT_GT(rows.size(), 1u);

        std::string shown;
        for (const auto& row : rows)
            for (const auto& run : row.runs) {
                EXPECT_EQ(run.color, "#55ff55ff");
                EXPECT_EQ(run.style, "italic");
                EXPECT_LE(McFont::Instance().Width(run.text), row.w);
                shown += run.text;
            }
        EXPECT_EQ(shown, name);
    }

    TEST(ContainerScreen, RedrawsOnlyOnChanges) {
        ui::InventoryView drawn;
        drawn.slots[4] = {.name = "minecraft:stone", .count = 3};
        drawn.furnace = {.cook = 0.50f, .burn = 0.50f};
        auto next = drawn;
        EXPECT_EQ(next, drawn) << "an unchanged window is not drawn again";
        next.furnace.cook = 0.51f;
        EXPECT_EQ(next, drawn) << "progress of less than one pixel is not drawn";
        next.furnace.cook = 0.60f;
        EXPECT_NE(next, drawn) << "visible progress is drawn";
        next = drawn;
        next.slots[4].lore = {"new"};
        EXPECT_NE(next, drawn) << "a changed description is drawn";
        next = drawn;
        next.java.anvilCost = 5;
        EXPECT_NE(next, drawn) << "a changed anvil cost is drawn";
    }

    TEST(ContainerScreen, Dragging) {
        screen::SlotDrag drag;
        const ui::SlotRef first{ui::SlotPart::Inventory, 4}, second{ui::SlotPart::Container, 4};
        drag.Start(true, first);
        drag.Visit(first);
        EXPECT_TRUE(drag.Active()) << "a drag visits a slot once";
        EXPECT_EQ(drag.slots.size(), 1);
        drag.Visit(second);
        EXPECT_EQ(drag.slots.size(), 2) << "the same index in another part is another slot";
        drag.Cancel();
        EXPECT_FALSE(drag.Active()) << "a cancelled drag forgets its slots";
        EXPECT_TRUE(drag.slots.empty());
    }
}

namespace perlin::test {
    TEST(ContainerScreen, VirtualMenuHonorsSlotBindingsAndPlayerIds) {
        TempDataDir data;
        const auto pack = data.Path() / "menu";
        std::filesystem::create_directories(pack / "ui");
        std::ofstream(pack / "ui" / "virtual_container_screen.json") << R"json({
            "namespace":"virtual_container",
            "portrait":{"type":"custom","renderer":"live_horse_renderer","size":[16,16],
                "property_bag":{"#title":"$container_title"},
                "bindings":[{"binding_type":"view","source_property_name":"$id","target_property_name":"#entity_id"}]},
            "virtual_container_screen":{"type":"panel","collection_name":"virtual_container_items","controls":[
                {"first@virtual_container.portrait":{"$id":"(('%.24s' * #title) - '_' - 'p')"}},
                {"second@virtual_container.portrait":{"$id":"(('%.48s' * #title) - ('%.24s' * #title) - '_' - 'q')"}},
                {"action":{"type":"input_panel","collection_index":32,"controls":[
                    {"button":{"type":"button","hover_control":"hover","button_mappings":[
                        {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"pressed"},
                        {"from_button_id":"button.menu_secondary_select","to_button_id":"button.drop_all","mapping_type":"pressed"},
                        {"to_button_id":"button.container_slot_hovered","mapping_type":"pressed"}
                    ],"controls":[
                        {"hover":{"type":"custom","renderer":"hover_text_renderer","bindings":[
                            {"binding_type":"collection","binding_collection_name":"virtual_container_items",
                                "binding_name":"#hover_text","binding_name_override":"#raw"},
                            {"binding_type":"view","source_property_name":"(#raw - ('%.28s' * #raw))",
                                "target_property_name":"#hover_text"}]}}
                    ]}}
                ]}},
                {"display":{"type":"input_panel","collection_index":16,"controls":[
                    {"button":{"type":"button","button_mappings":[
                        {"to_button_id":"button.container_slot_hovered","mapping_type":"pressed"}]}}
                ]}},
                {"player":{"type":"input_panel","collection_name":"hotbar_items","collection_index":1,"controls":[
                    {"button":{"type":"button","collection_name":"virtual_container_items","collection_index":33,
                        "button_mappings":[
                        {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"pressed"}]}}
                ]}},
                {"offer":{"type":"input_panel","collection_index":0,"controls":[
                    {"button":{"type":"button","button_mappings":[
                        {"from_button_id":"button.menu_select","to_button_id":"button.container_take_all_place_all",
                            "mapping_type":"pressed"},{"to_button_id":"button.container_slot_hovered","mapping_type":"pressed"}]}}
                ]}}
            ]}
        })json";
        Rig r(pack);
        r.view.window = &ui::chestWindow;
        r.view.virtualContainer = true;
        r.view.advancedTooltips = true;
        r.view.chestRows = 6;
        r.view.chestItems.resize(52);
        r.view.title = R"(p"-5000000000")";
        r.view.title.resize(24, '_');
        r.view.title += R"(q"9007199254740993")";
        r.view.title.resize(48, '_');
        r.view.title += "§rFirst player";
        const auto slot = [](int index) {
            return ui::SceneHit{{}, ui::SlotRef{ui::SlotPart::Container, index}};
        };
        auto& button = r.view.chestItems[32];
        button = {.name = "minecraft:paper", .count = 1, .customName = "§a§b§c§d§e§f"};
        button.lore = {R"({"rawtext":[{"text":"§r"},{"text":"§eAdd coins"}]})"};
        r.view.hovered = slot(32);
        constexpr auto screen = "virtual_container.virtual_container_screen";
        ASSERT_TRUE(r.Build(screen)) << r.chest.Problem();
        EXPECT_TRUE(ui::SceneHasText(r.scene, "Add coins"));
        EXPECT_FALSE(ui::SceneHasText(r.scene, "rawtext"));
        EXPECT_FALSE(ui::SceneHasText(r.scene, "minecraft:paper"));
        for (const auto* id : {"-5000000000", "9007199254740993"})
            EXPECT_NE(Find(r.scene.scene.nodes,
                           [id](const auto& node) {
                               return node.cls == "actor-preview" && node.key == id;
                           }),
                      nullptr);
        EXPECT_EQ(r.chest.PointerAction(slot(32), false), "button.drop_all");
        EXPECT_EQ(r.chest.PointerAction(slot(32), true), "button.drop_all");
        EXPECT_FALSE(r.chest.AllowsSlotTransfer(slot(32)));
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, slot(16).target));
        EXPECT_TRUE(r.chest.PointerAction(slot(16), false).empty());
        EXPECT_FALSE(r.chest.AllowsSlotTransfer(slot(16)));
        EXPECT_FALSE(ui::SceneHasTarget(r.scene, slot(33).target));
        EXPECT_TRUE(r.chest.PointerAction({{}, ui::SlotRef{ui::SlotPart::Inventory, 1}}, false).empty());
        EXPECT_TRUE(r.chest.AllowsSlotTransfer(slot(0)));
        EXPECT_EQ(r.chest.PointerAction(slot(0), false), "button.container_take_all_place_all");

        r.view.cursor = button;
        ASSERT_TRUE(r.Build(screen));
        EXPECT_FALSE(ui::SceneHasId(r.scene, "tip"));
        r.view.cursor = {};
        button.lore.clear();
        ASSERT_TRUE(r.Build(screen));
        EXPECT_FALSE(ui::SceneHasId(r.scene, "tip")) << "an empty computed caption hides the tooltip";
    }

    TEST(ContainerScreen, APackButtonTakesItsStackTheWayItIsMapped) {
        TempDataDir data;
        const auto pack = data.Path() / "menu";
        std::filesystem::create_directories(pack / "ui");
        std::ofstream(pack / "ui" / "chest_screen.json") << R"json({
            "namespace":"chest",
            "small_chest_screen":{"type":"panel","collection_name":"container_items","controls":[
                {"tab":{"type":"button","size":[20,20],"collection_index":1,"button_mappings":[
                    {"ignored":"$touch","from_button_id":"button.menu_select",
                        "to_button_id":"button.container_take_half_place_one","mapping_type":"pressed"},
                    {"ignored":"(not $touch)","from_button_id":"button.menu_select",
                        "to_button_id":"button.container_auto_place","mapping_type":"pressed"}]}},
                {"quick":{"type":"button","size":[20,20],"collection_index":2,"button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.container_auto_place",
                        "mapping_type":"pressed"}]}},
                {"other":{"type":"button","size":[20,20],"collection_index":3,"button_mappings":[
                    {"from_button_id":"button.menu_auto_place","to_button_id":"button.container_auto_place",
                        "mapping_type":"pressed"}]}}
            ]},
            "large_chest_screen@chest.small_chest_screen":{}
        })json";
        Rig r(pack);
        r.view.window = &ui::chestWindow;
        r.view.chestRows = 3;
        r.view.chestItems.resize(27);
        ASSERT_TRUE(r.Build("small_chest_screen")) << r.chest.Problem();
        const auto slot = [](int index) {
            return ui::SceneHit{{}, ui::SlotRef{ui::SlotPart::Container, index}};
        };
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, slot(1).target));
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, slot(2).target));
        EXPECT_FALSE(ui::SceneHasTarget(r.scene, slot(3).target)) << "only a quick move presses this one";
        EXPECT_TRUE(r.chest.AllowsSlotTransfer(slot(1)));

        const auto tab = screen::SlotPress::Of(r.chest.PointerAction(slot(1), false), false, false);
        EXPECT_TRUE(tab.half);
        EXPECT_FALSE(tab.quickMove);
        EXPECT_TRUE(screen::SlotPress::Of(r.chest.PointerAction(slot(2), false), false, false).quickMove);
    }

    TEST(ContainerScreen, AnOrdinaryPressFollowsTheMouseButton) {
        constexpr auto all = "button.container_take_all_place_all";
        EXPECT_FALSE(screen::SlotPress::Of(all, false, false).half);
        EXPECT_TRUE(screen::SlotPress::Of({}, true, false).half);
        EXPECT_TRUE(screen::SlotPress::Of(all, false, true).quickMove);
    }

    TEST(ContainerScreen, PackInventoryBuilds) {
        TempDataDir data;
        const auto pack = data.Path() / "container_pack";
        WritePack(pack);
        Rig r(pack);

        EXPECT_TRUE(r.chest.Ready()) << "a pack's inventory builds";
        EXPECT_TRUE(r.Build("crafting.inventory_screen"));
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, ui::SlotRef{ui::SlotPart::Inventory}))
            << "every slot keeps its own click target";
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, ui::SlotRef{ui::SlotPart::Output}));
        EXPECT_TRUE(ui::SceneHasTarget(r.scene, ui::SlotRef{ui::SlotPart::Armor}));
        EXPECT_FALSE(ui::SceneHasId(r.scene, "jb:", true)) << "a slot's button acts on that slot";
        EXPECT_TRUE(r.Draws("textures/cell")) << "plain slots draw their background";
        EXPECT_TRUE(r.Draws("textures/outline")) << "an empty armor slot draws its outline";
    }

    TEST(ContainerScreen, OpeningResetsTheMenu) {
        TempDataDir data;
        const auto pack = data.Path() / "container_pack";
        WritePack(pack);
        Rig r(pack);

        EXPECT_TRUE(r.Build("small_chest_screen")) << "a menu without items stays open on the pack's layout";
        EXPECT_TRUE(r.Draws("textures/off")) << "a toggle starts from its default state";
        EXPECT_FALSE(r.Draws("textures/on"));
        for (int opening = 0; opening < 2; ++opening) {
            r.chest.ResetInteraction();
            r.Build("small_chest_screen");
            EXPECT_TRUE(r.Draws("textures/off")) << "opening resets the menu";
            EXPECT_FALSE(r.Draws("textures/found"));
            EXPECT_TRUE(r.ShowsPlayer("player doll")) << "the player preview spins at first";
            EXPECT_TRUE(r.chest.PressWidget(r.WidgetEndingWith("/rotate"))) << "one click turns a toggle on";
            EXPECT_TRUE(r.Build("small_chest_screen"));
            EXPECT_TRUE(r.Draws("textures/on"));
            EXPECT_TRUE(r.ShowsPlayer("player drag")) << "the toggle hands the preview over to the pointer";
            EXPECT_FALSE(r.ShowsPlayer("player doll"));
            EXPECT_TRUE(r.chest.PressWidget(r.WidgetEndingWith("/search")))
                << "clicking a text box starts typing";
            EXPECT_TRUE(r.chest.Editing());
            r.chest.EditedText() = "cape";
            r.chest.ApplyEdit();
            r.Build("small_chest_screen");
            EXPECT_TRUE(r.Draws("textures/found")) << "typed text reaches the pack's filter";
            EXPECT_FALSE(r.chest.PressWidget({})) << "clicking elsewhere stops typing";
            EXPECT_FALSE(r.chest.Editing());
        }
    }

    TEST(ContainerScreen, ScrollsOnlyTheListUnderThePointer) {
        TempDataDir data;
        const auto pack = data.Path() / "container_pack";
        WritePack(pack);
        Rig r(pack);

        ASSERT_TRUE(r.Build("small_chest_screen"));
        const float top = r.Top("textures/left");
        r.chest.Scroll(-2, 20, 20);
        r.Build("small_chest_screen");
        EXPECT_EQ(r.Top("textures/left"), top - 20) << "the wheel scrolls only the list under the pointer";
        EXPECT_EQ(r.Top("textures/right"), top);
        r.chest.Scroll(-1, 300, 20);
        r.Build("small_chest_screen");
        EXPECT_EQ(r.Top("textures/left"), top - 20) << "each list keeps its own position";
        EXPECT_EQ(r.Top("textures/right"), top - 10);
    }
}
