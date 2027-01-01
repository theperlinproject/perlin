#include "client/screen/screens/inventory/InventoryBindings.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/HudData.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/UiAnimation.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/ui/draw/Style.hpp"

#include <gtest/gtest.h>

using namespace perlin;
using namespace perlin::ui;
namespace {
    struct ChestItems : UiData {
        bool Global(const std::string& name, json::Value& out) const override {
            if (ShowSlotHover(name)) {
                out = json::Value(true);
                return true;
            }
            return false;
        }
        int CollectionSize(const std::string& collection) const override {
            return collection == "container_items" ? 2 : 0;
        }
    };
    json::Value Parse(const char* input) {
        json::Value v;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(input, v, error)) << error;
        return v;
    }
    bool HasClassAnywhere(const std::vector<SceneNode>& nodes, const char* cls) {
        for (const SceneNode& n : nodes)
            if (draw::HasClass(n, cls) || HasClassAnywhere(n.children, cls))
                return true;
        return false;
    }
    std::optional<SlotRef> PanelSlot(const LNode& n) {
        return n.type == "input_panel" ? std::optional<SlotRef>({SlotPart::Container, n.index})
                                       : std::nullopt;
    }
    SceneHit Slot(int index) {
        return {{}, SlotRef{SlotPart::Container, index}};
    }
}

TEST(JsonChestParity, ReopenedContainersDrawLikeNewOnes) {
    // Opening a container again on its kept layout draws exactly what a new layout would.
    struct Loot : UiData {
        std::vector<std::string> names;
        bool Global(const std::string&, json::Value&) const override {
            return false;
        }
        int CollectionSize(const std::string& collection) const override {
            return collection == "container_items" ? static_cast<int>(names.size()) : 0;
        }
        bool CollectionValue(const std::string&, int index, const std::string& binding,
                             json::Value& out) const override {
            const auto& name = names[static_cast<size_t>(index)];
            if (binding == "#name")
                out = json::Value(name);
            else if (binding == "#filled")
                out = json::Value(!name.empty());
            else
                return false;
            return true;
        }
    };
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "slot":{"type":"panel","size":[20,20],"controls":[
                {"label":{"type":"label","text":"#name","bindings":[
                    {"binding_name":"#name","binding_type":"collection","binding_collection_name":"container_items",
                     "binding_condition":"once"}]}},
                {"icon":{"type":"image","texture":"textures/icon","size":[16,16],"bindings":[
                    {"binding_name":"#filled","binding_name_override":"#visible","binding_type":"collection",
                     "binding_collection_name":"container_items"}]}}
            ]},
            "screen":{"type":"panel","size":[100,80],"controls":[
                {"fade":{"type":"image","texture":"textures/fade","size":[100,80],"alpha":0,"anims":["@test.fade_in"]}},
                {"slots":{"type":"stack_panel","orientation":"horizontal","size":[60,20],
                    "collection_name":"container_items","controls":[
                        {"a@test.slot":{"collection_index":0}},{"b@test.slot":{"collection_index":1}},
                        {"c@test.slot":{"collection_index":2}}]}}
            ]}
        })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    struct Screen {
        ContainerAnimations animations;
        UiServices services;
        EvaluationCache cache;
        SceneEmitter emitter;
    };
    const auto bind = [](Screen& screen) {
        screen.services.anim = &screen.animations.host;
        screen.services.animDef = [](const std::string&, const std::string&) {
            return Parse(
                R"({"anim_type":"alpha","from":0,"to":1,"duration":0.2,"play_event":"screen.entrance_push"})");
        };
    };
    const auto draw = [&](Screen& screen, const Loot& loot, ContainerAnimations::Clock::time_point now) {
        screen.animations.Sample(now);
        const auto* root = EvaluateTree(*tree, loot, screen.services, screen.cache, 100, 80);
        return screen.emitter.Emit(*root, 100, 80, EmitLayout::Chest);
    };
    const auto at = [](int ms) {
        return ContainerAnimations::Clock::time_point{} + std::chrono::milliseconds(1'000'000 + ms);
    };
    Loot first, second;
    first.names = {"Bread", "", "Bow"};
    second.names = {"Bread", "Sword", ""};
    Screen kept;
    bind(kept);
    for (int ms = 0; ms <= 400; ms += 50)
        draw(kept, first, at(ms));
    for (const Loot* loot : {&second, &second, &first}) {
        static int open = 1000;
        Screen fresh;
        bind(fresh);
        kept.animations.Restart(at(open));
        for (int ms = 0; ms <= 400; ms += 50) {
            const auto again = draw(kept, *loot, at(open + ms));
            EXPECT_EQ(again.scene, draw(fresh, *loot, at(open + ms)).scene);
            EXPECT_TRUE(ms > 0 || kept.cache.reusedControls > 0);
        }
        open += 1000;
    }
}

TEST(JsonChestParity, RingFollowsItsPointerAction) {
    // A slot action starts a cursor effect without changing the retained layout.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","size":[100,80],"collection_name":"container_items","controls":[
                {"slot":{"type":"input_panel","collection_index":0,"size":[20,20],"controls":[
                    {"button":{"type":"button","button_mappings":[
                        {"from_button_id":"button.menu_select","to_button_id":"button.container_take_all_place_all","mapping_type":"pressed"},
                        {"from_button_id":"button.menu_secondary_select","to_button_id":"button.container_take_half_place_one","mapping_type":"pressed"}
                    ]}}
                ]}},
                {"ring":{"type":"image","texture":"textures/ring","size":[14,14],"follows_cursor":true,
                    "alpha":0,"anims":["@test.delay"],"animation_reset_name":"button.ring_end"}}
            ]}
        })json"));
    BuildReport report;
    auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    AnimHost anim;
    UiServices svc;
    svc.anim = &anim;
    svc.animDef = [](const std::string& ref, const std::string&) {
        if (ref == "@test.delay")
            return Parse(
                R"({"anim_type":"alpha","from":0,"to":0,"duration":0.001,"play_event":"button.container_take_all_place_all","next":"@test.show"})");
        if (ref == "@test.show")
            return Parse(R"({"anim_type":"alpha","from":1,"to":1,"duration":0.04,"next":"@test.hide"})");
        return Parse(
            R"({"anim_type":"alpha","from":0,"to":0,"duration":0.001,"end_event":"button.ring_end"})");
    };
    EvaluationCache cache;
    SceneEmitter emitter;
    emitter.SetSlotFinder(PanelSlot);
    auto frame = [&](double time, float x, float y) {
        anim.now = time;
        const auto* root = EvaluateTree(*tree, data, svc, cache, 100, 80);
        emitter.SetPointer(x, y);
        return emitter.Emit(*root, 100, 80, EmitLayout::Chest);
    };
    auto ring = [](const SceneDoc& doc) -> const SceneNode* {
        for (const auto& node : doc.scene.nodes)
            if (node.src == "textures/ring")
                return &node;
        return nullptr;
    };
    EXPECT_FALSE(ring(frame(1, 50, 40)));
    EXPECT_FALSE(emitter.PointerMoved(10, 10));
    EXPECT_TRUE(anim.observedEvents.contains("button.container_take_all_place_all"));
    EXPECT_TRUE(emitter.FirePointerAction(&anim, Slot(1), false).empty());
    EXPECT_EQ(emitter.FirePointerAction(&anim, Slot(0), true), "button.container_take_half_place_one");
    EXPECT_TRUE(anim.events.contains("button.container_take_half_place_one"));
    EXPECT_FALSE(ring(frame(2, 50, 40)));
    for (double t : {3., 4.}) {
        anim.now = t;
        EXPECT_EQ(emitter.FirePointerAction(&anim, Slot(0), false), "button.container_take_all_place_all");
        auto doc = frame(t + .02, 30, 25);
        EXPECT_TRUE(ring(doc));
        EXPECT_EQ(ring(doc)->x, 23);
        EXPECT_EQ(ring(doc)->y, 18);
        EXPECT_FALSE(draw::ResolveStyle(Theme::Chest, *ring(doc), draw::Style{}, {}, {}).pointer);
        EXPECT_TRUE(emitter.PointerMoved(60, 40));
        doc = frame(t + .03, 60, 40);
        EXPECT_TRUE(ring(doc));
        EXPECT_EQ(ring(doc)->x, 53);
        EXPECT_EQ(ring(doc)->y, 33);
        EXPECT_FALSE(ring(frame(t + .1, 60, 40)));
    }
}

TEST(JsonChestParity, FollowersStayInsideTheScreen) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","size":[100,80],"controls":[
                {"bounds":{"type":"panel","size":[40,30],"controls":[
                    {"follower":{"type":"panel","size":[10,10],"follows_cursor_inside_parent":true,
                        "controls":[{"child":{"type":"image","texture":"textures/probe","size":[6,6]}}]}},
                    {"sibling":{"type":"image","texture":"textures/static","size":[4,4]}}
                ]}}
            ]}
        })json"));
    BuildReport report;
    auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    auto root = EvaluateTree(*tree, ChestItems{}, UiServices{}, 100, 80);
    ASSERT_TRUE(root);
    SceneEmitter emitter;
    emitter.SetPointer(-10, 90);
    const auto doc = emitter.Emit(*root, 100, 80, EmitLayout::Chest);
    const auto& nodes = doc.scene.nodes;
    ASSERT_GE(nodes.size(), 2);
    const auto& child = nodes[nodes.size() - 2];
    EXPECT_EQ(child.src, "textures/probe");
    EXPECT_EQ(child.x, 32);
    EXPECT_EQ(child.y, 47);
    EXPECT_EQ(nodes.back().src, "textures/static");
    EXPECT_EQ(nodes.back().x, 48);
    EXPECT_EQ(nodes.back().y, 38);
}

TEST(JsonChestParity, FormNotesMoveWithThePointer) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "screen":{"type":"panel","size":[200,100],"controls":[
            {"list":{"type":"panel","size":[60,40],"anchor_from":"top_left","anchor_to":"top_left",
                "clips_children":true,"controls":[
                {"button":{"type":"button","size":[40,20],"anchor_from":"top_left","anchor_to":"top_left",
                    "button_mappings":[{"from_button_id":"button.menu_select",
                        "to_button_id":"button.menu_exit","mapping_type":"pressed"}],
                    "controls":[{"note":{"type":"input_panel","size":[0,0],"layer":100,"follows_cursor":true,
                        "allow_clipping":false,"controls":[
                        {"paper":{"type":"image","texture":"textures/note","size":[12,12],"offset":[10,-10],
                                  "anchor_from":"top_left","anchor_to":"top_left"}}]}}]}}]}},
            {"room":{"type":"panel","size":[50,50],"anchor_from":"top_left","anchor_to":"top_left",
                "controls":[{"ring":{"type":"image","texture":"textures/ring","size":[10,10],
                    "follows_cursor_inside_parent":true}}]}}
        ]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices services;
    EvaluationCache cache;
    auto* layout = EvaluateTree(*tree, data, services, cache, 200, 100);
    ASSERT_TRUE(layout);
    struct Textures : draw::TextureSource {
        draw::TexInfo Get(const std::string& key) override {
            return {key == "textures/note" ? 7u : key == "textures/ring" ? 8u : 9u, 16, 16};
        }
        int Device() const override {
            return 1;
        }
    } textures;
    for (const auto kind : {EmitLayout::Screen, EmitLayout::Hud}) {
        SceneEmitter emitter;
        const auto doc = emitter.Emit(*layout, 200, 100, kind);
        draw::Rendered painted;
        draw::RenderScene(doc.scene, {}, textures, 200, 100, painted);
        const auto batch = [&](uint32_t texture) {
            return std::ranges::find(painted.batches, texture, &draw::Batch::texture);
        };
        const auto note = batch(7), ring = batch(8);
        ASSERT_NE(note, painted.batches.end());
        ASSERT_GE(note->shift, 0);
        const auto& anchor = painted.shifts[static_cast<size_t>(note->shift)];
        EXPECT_EQ(anchor.id, "pointer");
        EXPECT_FLOAT_EQ(anchor.x, 20) << "the pointer takes the place of the anchor in the button";
        EXPECT_FLOAT_EQ(anchor.y, 10);
        EXPECT_FLOAT_EQ(note->vertices.front().x, 30);
        EXPECT_FLOAT_EQ(note->vertices.front().y, 0);
        EXPECT_FALSE(note->scissor) << "the list does not cut the note";
        EXPECT_FALSE(anchor.limits);
        ASSERT_NE(ring, painted.batches.end());
        const auto& limits = painted.shifts[static_cast<size_t>(ring->shift)].limits;
        ASSERT_TRUE(limits);
        EXPECT_EQ(*limits, (std::array<float, 4>{-20, -20, 20, 20}));
        for (const auto& hit : painted.hits)
            EXPECT_NE(hit.node->src, "textures/note") << "a note under the pointer takes no input";
    }
}

TEST(JsonChestParity, ThePackSizesItsPlayerModel) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "enter":{"anim_type":"size","duration":0.1,"from":[0,0],"to":["100%","100%"],
                 "play_event":"screen.entrance_push"},
        "grow":{"anim_type":"size","duration":0.1,"from":[0,0],"to":["50%","50%"]},
        "screen":{"type":"panel","size":[100,200],"controls":[
            {"profile":{"type":"custom","renderer":"live_horse_renderer","size":["40%y","100%"],
                        "anims":["@test.enter"]}},
            {"growing":{"type":"custom","renderer":"live_horse_renderer","size":[8,8],"anims":["@test.grow"]}},
            {"gradient":{"type":"custom","renderer":"gradient_renderer","size":[8,8],"anims":["@test.enter"]}},
            {"vanilla":{"type":"custom","renderer":"live_horse_renderer","anims":["@test.enter"]}}
        ]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ContainerAnimations animations;
    KeepModelSizes(*library, animations.definitions, *tree);
    ChestItems data;
    UiServices services;
    animations.Bind(services, *library);
    EvaluationCache cache;
    const LNode* layout = nullptr;
    for (const double now : {0.0, 0.05, 1.0}) {
        animations.host.now = now;
        layout = EvaluateTree(*tree, data, services, cache, 100, 200);
    }
    ASSERT_TRUE(layout);
    ASSERT_EQ(layout->kids.size(), 4u);
    EXPECT_FLOAT_EQ(layout->kids[0]->w, 80);
    EXPECT_FLOAT_EQ(layout->kids[0]->h, 200);
    EXPECT_FLOAT_EQ(layout->kids[1]->w, 50);
    EXPECT_FLOAT_EQ(layout->kids[2]->w, 100);
    EXPECT_FLOAT_EQ(layout->kids[3]->w, 100);
}

TEST(JsonChestParity, BackdropComesFromTheScreen) {
    // The screen's own backdrop is the only one, as dark as the game draws it.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","size":[100,80],"controls":[
                {"bg_no_safezone_screen_panel":{"type":"image","texture":"textures/ui/screen_background","alpha":0.4}}
            ]}
        })json"));
    BuildReport report;
    auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    auto root = EvaluateTree(*tree, ChestItems{}, UiServices{}, 100, 80);
    const auto doc = SceneEmitter{}.Emit(*root, 100, 80, EmitLayout::Chest);
    ASSERT_EQ(doc.scene.nodes.size(), 1);
    EXPECT_EQ(doc.scene.nodes.front().src, "textures/ui/screen_background");
    EXPECT_FALSE(SceneHasId(doc, "dim"));
}

TEST(JsonChestParity, TitlesChooseTheLayout) {
    // $container_title is the raw container name, so packs can switch layouts on it.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"chest",
            "screen":{"type":"panel","controls":[
                {"shop":{"type":"panel","ignored":"(not ($container_title = 'solaris:shop'))"}},
                {"vanilla":{"type":"panel","ignored":"($container_title = 'solaris:shop')"}}
            ]}
        })json"));
    BuildReport report;
    auto shop = BuildTree(*library, "chest.screen", ChestTitleVariables("solaris:shop"), report);
    ASSERT_TRUE(shop);
    ASSERT_EQ(shop->children.size(), 1);
    EXPECT_EQ(shop->children.front()->name, "shop");
    auto vanilla = BuildTree(*library, "chest.screen", ChestTitleVariables("Large Chest"), report);
    ASSERT_TRUE(vanilla);
    ASSERT_EQ(vanilla->children.size(), 1);
    EXPECT_EQ(vanilla->children.front()->name, "vanilla");
}

TEST(JsonChestParity, HoverTextNeedsAVisibleLabel) {
    // Hover feedback comes from the pack: the hover control, and a tooltip only where it has hover_text.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","size":[60,20],"collection_name":"container_items","controls":[
                {"with_tip@test.slot":{"collection_index":0,"$hover_content":"test.tip"}},
                {"without_tip@test.slot":{"collection_index":1,"offset":[30,0],"$hover_content":"test.border"}},
                {"plain_tip@test.plain_slot":{"collection_index":2,"$hover_content":"test.tip"}},
                {"plain@test.plain_slot":{"collection_index":3,"$hover_content":"test.border"}}
            ]},
            "plain_slot":{"type":"panel","size":[20,20],"controls":[
                {"button":{"type":"button","size":[20,20],"hover_control":"hover","button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.container_take_all_place_all","mapping_type":"pressed"}
                ],"controls":[
                    {"hover@$hover_content":{}}
                ]}}
            ]},
            "slot":{"type":"input_panel","size":[20,20],"anchor_from":"top_left","anchor_to":"top_left","controls":[
                {"button":{"type":"button","size":[20,20],"hover_control":"hover","controls":[
                    {"hover@$hover_content":{}}
                ]}}
            ]},
            "tip":{"type":"panel","bindings":[
                {"binding_name":"#show_persistent_bundle_hover_text","binding_name_override":"#visible"}
            ],"controls":[{"text":{"type":"custom","renderer":"hover_text_renderer"}}]},
            "border":{"type":"panel","controls":[{"frame":{"type":"image","size":[20,20]}}]}
        })json"));
    BuildReport report;
    auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    AnimHost anim;
    UiServices svc;
    svc.anim = &anim;
    svc.textWidth = [](const std::string& s, float scale, FontKind) {
        return McFont::Instance().Width(s, scale);
    };
    svc.lineHeight = [](float scale, FontKind) {
        return 9 * scale;
    };
    auto layout = EvaluateTree(*tree, data, svc, 60, 20);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    emitter.SetSlotFinder(PanelSlot);
    const SceneDoc doc = emitter.Emit(*layout, 60, 20, EmitLayout::Chest);
    EXPECT_EQ(emitter.SlotTooltipOverride(Slot(0)), nullptr);
    EXPECT_EQ(emitter.SlotTooltipOverride(Slot(2)), nullptr);
    for (const int index : {1, 3}) {
        const auto* label = emitter.SlotTooltipOverride(Slot(index));
        ASSERT_NE(label, nullptr);
        EXPECT_TRUE(label->empty());
    }
    EXPECT_EQ(emitter.SlotTooltipOverride({"close", {}}), nullptr);
    EXPECT_TRUE(HasClassAnywhere(doc.scene.nodes, "hv"));
    EXPECT_FALSE(HasClassAnywhere(doc.scene.nodes, "hl"));
}

TEST(JsonChestParity, MenusReadTheirPageFromAMarker) {
    // A menu can read its page from a marker stack and nest interactive slots under that row.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","collection_name":"container_items","collection_index":46,"controls":[
                {"root":{"type":"input_panel","controls":[
                    {"tile":{"type":"input_panel","collection_index":1,"size":[48,48],"controls":[
                        {"button":{"type":"button","button_mappings":[
                            {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"pressed"},
                            {"from_button_id":"button.menu_secondary_select","to_button_id":"button.drop_all","mapping_type":"pressed"}
                        ]}}
                    ]}},
                    {"normal":{"type":"input_panel","collection_index":0,"size":[18,18],"controls":[
                        {"button":{"type":"button","button_mappings":[
                            {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"released"},
                            {"from_button_id":"button.menu_inventory_drop_all","to_button_id":"button.drop_all","mapping_type":"pressed"},
                            {"from_button_id":"button.menu_select","to_button_id":"button.container_take_all_place_all","mapping_type":"pressed"}
                        ]}}
                    ]}}
                ]}}
            ]}
        })json"));
    BuildReport report;
    auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices svc;
    auto layout = EvaluateTree(*tree, data, svc, 120, 80);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    emitter.SetSlotFinder(PanelSlot);
    const auto doc = emitter.Emit(*layout, 120, 80, EmitLayout::Chest);
    EXPECT_FALSE(SceneHasTarget(doc, Slot(46).target));
    EXPECT_TRUE(SceneHasTarget(doc, Slot(1).target));
    EXPECT_TRUE(SceneHasTarget(doc, Slot(0).target));
    ASSERT_NE(emitter.SlotTooltipOverride(Slot(1)), nullptr);
    EXPECT_TRUE(emitter.SlotTooltipOverride(Slot(1))->empty());
    AnimHost anim;
    EXPECT_EQ(emitter.FirePointerAction(&anim, Slot(1), false), "button.drop_all");
    EXPECT_TRUE(anim.events.contains("button.drop_all"));
    EXPECT_EQ(emitter.FirePointerAction(nullptr, Slot(1), false), "button.drop_all");
    EXPECT_EQ(emitter.FirePointerAction(&anim, Slot(1), true), "button.drop_all");
    EXPECT_EQ(emitter.FirePointerAction(&anim, Slot(0), false), "button.container_take_all_place_all");
    EXPECT_TRUE(anim.events.contains("button.container_take_all_place_all"));
}

TEST(JsonChestParity, MenusTakeClicksOnThePlayersStacks) {
    // A trade lists the stacks of the player below the offers and answers a click on one with a drop.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "cell":{"type":"input_panel","size":[18,18],"controls":[
                {"button":{"type":"button","size":[18,18],"button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"pressed"}
                ]}}
            ]},
            "screen":{"type":"panel","controls":[
                {"bag":{"type":"panel","collection_name":"inventory_items","controls":[
                    {"cell@test.cell":{"collection_index":2}}]}},
                {"hotbar":{"type":"panel","collection_name":"hotbar_items","controls":[
                    {"cell@test.cell":{"collection_index":1}}]}}
            ]}
        })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices svc;
    const auto layout = EvaluateTree(*tree, data, svc, 120, 80);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    emitter.SetSlotFinder([](const LNode& n) -> std::optional<SlotRef> {
        if (n.type != "input_panel")
            return std::nullopt;
        return SlotRef{SlotPart::Inventory, n.collection == "inventory_items" ? 9 + n.index : n.index};
    });
    const auto doc = emitter.Emit(*layout, 120, 80, EmitLayout::Chest);
    for (const int index : {11, 1}) {
        const SceneHit stack{{}, SlotRef{SlotPart::Inventory, index}};
        EXPECT_TRUE(SceneHasTarget(doc, stack.target)) << index;
        EXPECT_EQ(emitter.FirePointerAction(nullptr, stack, false), "button.drop_all") << index;
    }
}

TEST(JsonChestParity, AnIconLiesOnItsButtonAndLetsClicksThrough) {
    // The empty panel of the button is higher than the coin, but only what is painted counts.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","collection_name":"container_items","controls":[
                {"price":{"type":"input_panel","collection_index":3,"size":[40,16],"layer":4,"controls":[
                    {"face":{"type":"image","texture":"textures/face","size":[40,16],"layer":2}},
                    {"empty":{"type":"panel","size":[40,16],"layer":10}},
                    {"button":{"type":"button","size":[40,16],"layer":5,"button_mappings":[
                        {"from_button_id":"button.menu_select","to_button_id":"button.drop_all","mapping_type":"pressed"}
                    ]}}
                ]}},
                {"coin":{"type":"image","texture":"textures/coin","size":[8,8],"layer":9}}
            ]}
        })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices svc;
    const auto layout = EvaluateTree(*tree, data, svc, 120, 80);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    emitter.SetSlotFinder(PanelSlot);
    const auto doc = emitter.Emit(*layout, 120, 80, EmitLayout::Chest);
    const auto find = [&](const auto& match) {
        const auto it = std::ranges::find_if(doc.scene.nodes, match);
        return it == doc.scene.nodes.end() ? nullptr : &*it;
    };
    const auto* price = find([](const SceneNode& n) {
        return n.cls == "slot";
    });
    const auto* coin = find([](const SceneNode& n) {
        return n.src == "textures/coin";
    });
    ASSERT_NE(price, nullptr);
    ASSERT_NE(coin, nullptr);
    EXPECT_LT(std::stoi(price->z), std::stoi(coin->z));
    EXPECT_FALSE(draw::ResolveStyle(Theme::Chest, *coin, {}, {}, {}).pointer);
    EXPECT_TRUE(draw::ResolveStyle(Theme::Chest, *price, {}, {}, {}).pointer);
}

TEST(JsonChestParity, HighlightsFollowTheirSlot) {
    // Built-in chests also outline empty cells without intercepting clicks.
    SceneNode slot, highlight;
    slot.cls = "slot";
    highlight.cls = "hl";
    const draw::Style parent;
    const std::vector<const SceneNode*> ancestors{&slot};
    EXPECT_TRUE(draw::ResolveStyle(Theme::Chest, highlight, parent, ancestors, {}).hidden);
    const auto hot = draw::ResolveStyle(Theme::Chest, highlight, parent, ancestors, {&slot});
    EXPECT_FALSE(hot.hidden);
    EXPECT_FALSE(hot.pointer);
    EXPECT_EQ(hot.border, 1);
    EXPECT_TRUE(hot.hasBg);
    EXPECT_EQ(draw::ResolveStyle(Theme::Inventory, highlight, parent, ancestors, {&slot}).border, 0);
}

TEST(JsonChestParity, ButtonsOverSlotsShowWithTheItem) {
    // A hit on an item or its count includes the slot, but not its sibling button.
    SceneNode slot, button, hover, rest, item;
    slot.cls = "slot";
    button.cls = "bt";
    slot.w = slot.h = button.w = button.h = 18;
    hover.cls = "hv";
    rest.cls = "df";
    const draw::Style parent;
    const std::vector<const SceneNode*> ancestors{&slot, &button};
    const draw::HoverSet overItem{&slot, &item};
    const auto artwork = draw::ResolveStyle(Theme::Chest, hover, parent, ancestors, overItem);
    EXPECT_FALSE(artwork.hidden);
    EXPECT_FALSE(artwork.pointer);
    EXPECT_TRUE(draw::ResolveStyle(Theme::Chest, rest, parent, ancestors, overItem).hidden);
    EXPECT_FALSE(draw::ResolveStyle(Theme::Chest, hover, parent, ancestors, {&slot}).hidden);
    EXPECT_TRUE(draw::ResolveStyle(Theme::Chest, hover, parent, ancestors, {}).hidden);
    button.w = 9;
    EXPECT_TRUE(draw::ResolveStyle(Theme::Chest, hover, parent, ancestors, overItem).hidden);
    EXPECT_FALSE(draw::ResolveStyle(Theme::Chest, rest, parent, ancestors, overItem).hidden);
}

TEST(JsonChestParity, HoverClassesPickOneState) {
    // Button states follow the pointer in every theme a JSON UI button can be emitted into.
    SceneNode button, hover, rest;
    button.cls = "bt";
    hover.cls = "hv";
    rest.cls = "df";
    const draw::Style parent;
    const std::vector<const SceneNode*> ancestors{&button};
    const draw::HoverSet away, over{&button};
    for (const Theme theme : {Theme::Chest, Theme::Creative, Theme::Inventory, Theme::Hud}) {
        EXPECT_TRUE(draw::ResolveStyle(theme, hover, parent, ancestors, away).hidden);
        EXPECT_FALSE(draw::ResolveStyle(theme, hover, parent, ancestors, over).hidden);
        EXPECT_FALSE(draw::ResolveStyle(theme, rest, parent, ancestors, away).hidden);
        EXPECT_TRUE(draw::ResolveStyle(theme, rest, parent, ancestors, over).hidden);
    }
    // Holding the button swaps the hover artwork for the pressed one.
    SceneNode pressed;
    pressed.cls = "pr";
    hover.cls = "hv up";
    for (const bool held : {false, true}) {
        EXPECT_EQ(draw::ResolveStyle(Theme::Hud, hover, parent, ancestors, over, held).hidden, held);
        EXPECT_NE(draw::ResolveStyle(Theme::Hud, pressed, parent, ancestors, over, held).hidden, held);
        EXPECT_TRUE(draw::ResolveStyle(Theme::Hud, pressed, parent, ancestors, away, held).hidden);
    }
}

TEST(JsonChestParity, LiveActorPreviewKeepsThePackEntityId) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "screen":{"type":"panel","controls":[
            {"portrait":{"type":"custom","renderer":"live_horse_renderer","size":[34,42],
                         "property_bag":{"#entity_id":"-5000000000","#look_at_cursor":true}}},
            {"still":{"type":"custom","renderer":"live_horse_renderer","size":[34,42],
                      "property_bag":{"#entity_id":"7","#look_at_cursor":false}}},
            {"default":{"type":"custom","renderer":"live_horse_renderer","size":[34,42],
                        "property_bag":{"#entity_id":"8"}}},
            {"number":{"type":"custom","renderer":"live_horse_renderer","size":[34,42],
                       "property_bag":{"#entity_id":"9","#look_at_cursor":1}}},
            {"empty":{"type":"custom","renderer":"live_horse_renderer","size":[34,42]}}
        ]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices services;
    EvaluationCache cache;
    auto* layout = EvaluateTree(*tree, data, services, cache, 100, 100);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    RegisterPlayerPreviews(emitter);
    const auto doc = emitter.Emit(*layout, 100, 100, EmitLayout::Chest);
    ASSERT_EQ(doc.scene.nodes.size(), 4u);
    EXPECT_TRUE(draw::HasClass(doc.scene.nodes.front(), "actor-preview"));
    EXPECT_TRUE(draw::HasClass(doc.scene.nodes.front(), "look"));
    for (size_t i = 1; i < doc.scene.nodes.size(); ++i)
        EXPECT_FALSE(draw::HasClass(doc.scene.nodes[i], "look")) << doc.scene.nodes[i].key;
    EXPECT_EQ(doc.scene.nodes.front().key, "-5000000000");
    EXPECT_FLOAT_EQ(doc.scene.nodes.front().h, 42.f);
}

TEST(JsonChestParity, VisibleSlotSuppliesItsButtonCaption) {
    struct SlotLabels : ChestItems {
        bool CollectionValue(const std::string& collection, int index, const std::string& binding,
                             json::Value& out) const override {
            if (collection != "container_items" || index != 1 || binding != "#hover_text")
                return false;
            out = json::Value(std::string("action:Play again"));
            return true;
        }
    };
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "screen":{"type":"panel","collection_name":"container_items","size":[120,80],"controls":[
            {"row":{"type":"panel","collection_index":1,"controls":[
                {"caption":{"type":"label","text":"#caption","bindings":[
                    {"binding_type":"collection","binding_collection_name":"container_items",
                     "binding_condition":"always_when_visible","binding_name":"#hover_text"},
                    {"binding_type":"view","source_property_name":"(#hover_text - 'action:')",
                     "target_property_name":"#caption"}
                ]}}
            ]}}
        ]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    const auto layout = EvaluateTree(*tree, SlotLabels{}, UiServices{}, 120, 80);
    ASSERT_TRUE(layout);
    ASSERT_EQ(layout->kids.size(), 1u);
    ASSERT_EQ(layout->kids[0]->kids.size(), 1u);
    const auto* label = layout->kids[0]->kids[0]->bag.Find("#caption");
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->StringOrEmpty(), "Play again");
}

TEST(JsonChestParity, FormHoverTextKeepsTheAuthoredFormattedCaption) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "screen":{"type":"panel","controls":[
            {"button":{"type":"button","size":[40,20],"hover_control":"hover",
                "button_mappings":[{"from_button_id":"button.menu_select",
                    "to_button_id":"button.menu_exit","mapping_type":"pressed"}],
                "controls":[{"hover":{"type":"panel","controls":[
                    {"caption":{"type":"custom","renderer":"hover_text_renderer",
                                "property_bag":{"#hover_text":"\u00a7eAbout this page"}}}
                ]}}]}}
        ]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices services;
    EvaluationCache cache;
    auto* layout = EvaluateTree(*tree, data, services, cache, 100, 100);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    const auto form = emitter.Emit(*layout, 100, 100, EmitLayout::Screen);
    EXPECT_TRUE(HasClassAnywhere(form.scene.nodes, "pack-tooltip"));
    EXPECT_NE(DumpScene(form).find("key=\u00a7eAbout this page"), std::string::npos);
    const auto chest = emitter.Emit(*layout, 100, 100, EmitLayout::Chest);
    EXPECT_FALSE(HasClassAnywhere(chest.scene.nodes, "pack-tooltip"));
}

TEST(JsonChestParity, FormActionsKeepTheRowOfTheirOuterCollection) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "button":{"type":"button","size":[30,12],"button_mappings":[
            {"from_button_id":"button.menu_select","to_button_id":"button.form_button_click",
                "mapping_type":"pressed"}]},
        "row":{"type":"collection_panel","collection_name":"button_artwork","size":[30,12],
            "property_bag":{"#collection_length":["article"]},
            "factory":{"name":"artwork","control_ids":{"article":"article@test.button"}}},
        "screen":{"type":"stack_panel","size":[100,100],"collection_name":"form_buttons",
            "property_bag":{"#collection_length":2},
            "factory":{"name":"rows","control_name":"test.row"}}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    ChestItems data;
    UiServices services;
    EvaluationCache cache;
    const auto* layout = EvaluateTree(*tree, data, services, cache, 100, 100);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    const auto scene = DumpScene(emitter.Emit(*layout, 100, 100, EmitLayout::Screen));
    const auto first = scene.find("id=fb:0 ");
    ASSERT_NE(first, std::string::npos);
    EXPECT_EQ(scene.find("id=fb:0 ", first + 1), std::string::npos);
    EXPECT_NE(scene.find("id=fb:1 "), std::string::npos);
}

TEST(JsonChestParity, FullScreenBackdropDoesNotSharePanelMotion) {
    struct Textures final : draw::TextureSource {
        draw::TexInfo Get(const std::string&) override {
            return {7, 16, 16};
        }
        int Device() const override {
            return 2;
        }
    } textures;
    Scene scene;
    scene.theme = Theme::Chest;
    scene.packOverlay = true;
    SceneNode background;
    background.kind = SceneNode::Image;
    background.src = "textures/test";
    background.w = 400;
    background.h = 240;
    SceneNode panel = background;
    panel.x = 112;
    panel.y = 10;
    panel.w = 176;
    panel.h = 220;
    scene.nodes = {background, panel};
    draw::Rendered result;
    draw::RenderScene(scene, {}, textures, 400, 240, result);
    ASSERT_EQ(result.batches.size(), 2u);
    EXPECT_EQ(result.batches[0].shift, draw::kFixedBackdrop);
    EXPECT_EQ(result.batches[1].shift, -1);

    // An oversized gradient covers the viewport, except inside a smaller scroll clip.
    background.kind = SceneNode::Gradient;
    background.decorator = "vertical-gradient(#000000ca #330036ca)";
    background.x = -200;
    background.y = -120;
    background.w = 800;
    background.h = 480;
    scene.nodes = {background};
    draw::RenderScene(scene, {}, textures, 400, 240, result);
    ASSERT_EQ(result.batches.size(), 1u);
    EXPECT_EQ(result.batches[0].shift, draw::kFixedBackdrop);
    SceneNode list;
    list.cls = "clip";
    list.w = 160;
    list.h = 80;
    list.children = {background};
    scene.nodes = {list};
    draw::RenderScene(scene, {}, textures, 400, 240, result);
    ASSERT_EQ(result.batches.size(), 1u);
    EXPECT_EQ(result.batches[0].shift, -1);

    scene.packOverlay = false;
    scene.nodes = {background};
    draw::RenderScene(scene, {}, textures, 400, 240, result);
    ASSERT_EQ(result.batches.size(), 1u);
    EXPECT_EQ(result.batches[0].shift, -1);
}
