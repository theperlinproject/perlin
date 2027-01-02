#include "../support/TempDirectory.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/UiAnimation.hpp"
#include "util/ResourcePaths.hpp"
#include "util/Resources.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace perlin::ui;
namespace fs = std::filesystem;

namespace {
    class HudOverlaysTest : public testing::Test {
    protected:
        HudOverlaysTest() {
            write("defaults/_perlin_java.json",
                  perlin::resources::ReadRequiredText(perlin::resources::path::kJavaHudOverrides));
            write("base/hud_screen.json", R"({"namespace":"hud",
                "hud_screen":{"type":"screen","size":["100%","100%"],
                    "controls":[{"content@hud.hud_content":{"layer":2}}]},
                "hud_content":{"type":"panel","size":["100%","100%"],"controls":[]}})");
        }

        void write(const char* file, const std::string& text) const {
            fs::create_directories((sandbox.Path() / file).parent_path());
            std::ofstream(sandbox.Path() / file) << text;
        }

        // The renderers that a frame reaches, with their layers.
        std::vector<std::string> drawn() {
            UiLibrary library;
            library.SetRoots({(sandbox.Path() / "pack").string(), (sandbox.Path() / "defaults").string(),
                              (sandbox.Path() / "base").string()});
            EXPECT_TRUE(library.Scan());
            BuildReport report;
            auto tree = BuildTree(library, "hud.hud_screen", EngineRootVariables(), report, true);
            EXPECT_TRUE(tree);
            restored = RestoreOverlays(library, *tree);
            EXPECT_FALSE(RestoreOverlays(library, *tree)) << "the overlays are added once";
            HudState state;
            HudData data(state);
            const auto frame = EvaluateTree(*tree, data, UiServices{}, 320, 180);
            std::vector<std::string> found;
            const auto collect = [&](const auto& self, const LNode& node) -> void {
                if (const auto renderer = node.Str("renderer"); !renderer.empty())
                    found.push_back(renderer + " " + std::to_string(node.layer));
                for (const auto& kid : node.kids)
                    self(self, *kid);
            };
            collect(collect, *frame);
            std::ranges::sort(found);
            return found;
        }

        const perlin::test::TempDirectory sandbox;
        bool restored = false;
    };

    const std::vector<std::string> kOverlays{"debug_renderer 42", "fire_renderer 2",
                                             "java_sidebar_renderer 32", "subtitle_renderer 32"};
}

TEST_F(HudOverlaysTest, StayInTheContentOfTheHud) {
    EXPECT_EQ(drawn(), kOverlays);
    EXPECT_FALSE(restored);
}

TEST_F(HudOverlaysTest, SurviveAPackThatReplacesTheContent) {
    write("pack/hud_screen.json", R"({"namespace":"hud","hud_content":{"type":"panel","controls":[]}})");
    EXPECT_EQ(drawn(), kOverlays);
    EXPECT_TRUE(restored);
}

TEST_F(HudOverlaysTest, SurviveAnOrderOfTheRoot) {
    // The first control reads the second one, so the root builds its children in another order.
    write("pack/hud_screen.json", R"({"namespace":"hud","hud_screen":{"type":"screen","controls":[
        {"reader":{"type":"label","text":"#text","bindings":[{"binding_type":"view",
            "source_control_name":"source","source_property_name":"#text","target_property_name":"#text"}]}},
        {"source":{"type":"label","text":"source"}}]}})");
    EXPECT_EQ(drawn(), kOverlays);
    EXPECT_TRUE(restored);
}

namespace {
    class HiddenPanelsTest : public testing::Test {
    protected:
        std::unique_ptr<Node> build(const std::string& reader = {}) {
            const auto layout = [](const std::string& name, const std::string& shown) {
                return "{\"" + name + R"(":{"type":"panel","bindings":[{"binding_name":")" + shown +
                       R"(","binding_name_override":"#visible"}],"controls":[
                           {"slot":{"type":"label","text":"#level_number","bindings":[
                               {"binding_name":"#level_number"}]}}]}})";
            };
            std::ofstream(sandbox.Path() / "hud_screen.json")
                << R"({"namespace":"hud","hud_screen":{"type":"screen","controls":[)" + reader +
                       layout("survival", "#hotbar_with_xp_bar") + "," +
                       layout("creative", "#hotbar_no_xp_bar") + "," +
                       layout("touch", "#hud_visible_centered_touch") + "]}}";
            library.SetRoots({sandbox.Path().string()});
            EXPECT_TRUE(library.Scan());
            BuildReport report;
            return BuildTree(library, "hud.hud_screen", EngineRootVariables(), report, true);
        }

        // The controls in each panel, and the names of the panels that show.
        std::string built(const Node& tree) {
            const auto* frame = EvaluateTree(tree, data, services, cache, 320, 180);
            std::string text;
            for (const auto& panel : frame->kids)
                text += panel->id + (panel->visible ? "+" : "-") + std::to_string(panel->kids.size()) + " ";
            return text;
        }

        const perlin::test::TempDirectory sandbox;
        UiLibrary library;
        HudState state;
        HudData data{state};
        UiServices services;
        EvaluationCache cache;
    };
}

TEST_F(HiddenPanelsTest, KeepTheirPlaceButNotTheirContent) {
    auto tree = build();
    ASSERT_TRUE(tree);
    EXPECT_EQ(built(*tree), "survival+1 creative-1 touch-1 ");
    cache.Reset();
    EXPECT_EQ(DeferHiddenPanels(*tree), 3u);
    EXPECT_EQ(built(*tree), "survival+1 creative-0 touch-0 ");
    state.mode = GameMode::Creative;
    EXPECT_EQ(built(*tree), "survival-0 creative+1 touch-0 ");
    state.xpLevel = 7;
    state.mode = GameMode::Survival;
    EXPECT_EQ(built(*tree), "survival+1 creative-0 touch-0 ");
    EXPECT_EQ(cache.Tree()->kids.front()->kids.front()->text, "7") << "it shows what changed meanwhile";
}

TEST_F(HiddenPanelsTest, StayWholeWhenAnotherControlReadsThem) {
    auto tree = build(R"({"reader":{"type":"panel","bindings":[{"binding_type":"view",
        "source_control_name":"slot","source_property_name":"#level_number",
        "target_property_name":"#kept"}]}},)");
    ASSERT_TRUE(tree);
    EXPECT_EQ(DeferHiddenPanels(*tree), 0u);
}

TEST(HudAnimations, WaitingTracksNameTheirNextChange) {
    perlin::json::Value document;
    std::string error;
    ASSERT_TRUE(perlin::json::Value::Parse(R"({"namespace":"hud",
        "stay":{"anim_type":"wait","duration":2,"next":"@hud.fade"},
        "fade":{"anim_type":"alpha","from":1,"to":0,"duration":1},
        "text":{"type":"panel","anims":["@hud.stay"]}})",
                                           document, error));
    auto library = jsonui::engine::UiLibrary::WithDocument({}, std::move(document));
    BuildReport report;
    auto tree = BuildTree(*library, "hud.text", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    HudState state;
    HudData data(state);
    AnimHost host;
    AnimationCache definitions;
    UiServices services;
    services.anim = &host;
    services.animDef = [&](const std::string& ref, const std::string& ns) {
        return ResolveAnimation(*library, definitions, ref, ns);
    };
    EvaluationCache cache;
    const auto next = [&](double now) {
        host.now = now;
        const auto events = host.nextEventSerial;
        EvaluateTree(*tree, data, services, cache, 320, 180);
        return NextMotion(host, events);
    };
    EXPECT_EQ(next(10), 10.0) << "the first evaluation opens the screen";
    EXPECT_EQ(next(10.1), 12.0);
    EXPECT_TRUE(host.animating);
    EXPECT_EQ(next(12.5), 12.5) << "a fade changes at every tick";
}

TEST(HudElementRects, CoverWhatAnElementDraws) {
    HudState state;
    state.guiW = 427;
    state.guiH = 240;
    state.health = state.displayHealth = state.maxHealth = 20;
    UiServices services;
    SceneEmitter emitter;
    RegisterHudRenderers(emitter, state, services);
    // The game gives this control a size of one pixel.
    LNode hearts;
    hearts.type = "custom";
    hearts.ax = hearts.x = 122;
    hearts.ay = hearts.y = 200;
    hearts.w = hearts.h = 1;
    hearts.p.Set("renderer", perlin::json::Value(std::string("heart_renderer")));

    ClearHudElementRects();
    EXPECT_FALSE(HudElementRect("heart_renderer").valid) << "nothing is drawn yet";
    emitter.Emit(hearts, state.guiW, state.guiH);
    const auto rect = HudElementRect("heart_renderer");
    EXPECT_TRUE(rect.valid);
    EXPECT_EQ(rect.x, 122);
    EXPECT_EQ(rect.w, 81) << "ten hearts of nine pixels, eight pixels apart";
    EXPECT_GE(rect.h, 9);
    ClearHudElementRects();
    EXPECT_FALSE(HudElementRect("heart_renderer").valid) << "a hidden element does not keep its place";
}

TEST(HotbarSize, LiftsWhatStandsAboveTheHotbar) {
    const auto top = [](const char* id, float hotbarScale) {
        HudState state;
        state.guiW = 640;
        state.guiH = 240;
        state.hotbarScale = hotbarScale;
        state.health = state.displayHealth = state.maxHealth = 20;
        UiServices services;
        SceneEmitter emitter;
        RegisterHudRenderers(emitter, state, services);
        LNode node;
        node.type = "custom";
        node.id = id;
        node.ax = node.x = 229;
        node.ay = node.y = 190;
        node.w = node.h = 1;
        node.p.Set("renderer", perlin::json::Value(std::string("heart_renderer")));
        const SceneDoc doc = emitter.Emit(node, state.guiW, state.guiH);
        return doc.scene.nodes.empty() ? 0.f : doc.scene.nodes.front().y;
    };
    for (const char* id : {"heart_rend", "hud_actionbar_text"}) {
        EXPECT_FLOAT_EQ(top(id, 1.5f), top(id, 1) - 15.5f) << id;
        EXPECT_FLOAT_EQ(top(id, .5f), top(id, 1)) << id;
    }
    EXPECT_FLOAT_EQ(top("boss_bar", 1.5f), top("boss_bar", 1));
}

TEST(HudSlotButtons, FollowTheButtonsOfThePack) {
    perlin::json::Value document;
    std::string error;
    ASSERT_TRUE(perlin::json::Value::Parse(R"({"namespace":"hud",
        "key":{"type":"button","size":[50,40],"$event":"button.hotbar_select","button_mappings":[
            {"from_button_id":"button.menu_select","to_button_id":"$event","mapping_type":"pressed"},
            {"to_button_id":"button.slot_pressed","mapping_type":"pressed"}]},
        "content":{"type":"panel","size":["100%","100%"],"controls":[
            {"fourth@hud.key":{"$event":"button.slot_4","offset":[10,60],
                "anchor_from":"top_left","anchor_to":"top_left"}},
            {"hotbar@hud.key":{}},
            {"hidden@hud.key":{"$event":"button.slot_5","visible":false}}]}})",
                                           document, error))
        << error;
    auto library = jsonui::engine::UiLibrary::WithDocument({}, std::move(document));
    BuildReport report;
    auto tree = BuildTree(*library, "hud.content", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    HudState state;
    HudData data(state);
    const auto frame = EvaluateTree(*tree, data, UiServices{}, 320, 180);
    const std::vector<perlin::TouchSlotButton> expected{{10, 60, 50, 40, 3}};
    EXPECT_EQ(HudSlotButtons(*frame), expected);
}

TEST(HotbarSelection, ComesUnderTheItemsInAJavaPack) {
    const auto layer = [](bool belowItems) {
        HudState state;
        state.guiW = 640;
        state.guiH = 240;
        state.selectionBelowItems = belowItems;
        UiServices services;
        SceneEmitter emitter;
        RegisterHudRenderers(emitter, state, services);
        LNode node;
        node.type = "image";
        node.id = "hotbar_slot_selected_image";
        node.layer = 20;
        node.w = node.h = 24;
        node.p.Set("texture", perlin::json::Value(std::string("textures/ui/selected_hotbar_slot")));
        const SceneDoc doc = emitter.Emit(node, state.guiW, state.guiH);
        return doc.scene.nodes.empty() ? -1 : std::stoi(doc.scene.nodes.front().z);
    };
    // The slot is 7 layers below the selection and the item 5.
    EXPECT_EQ(layer(false) - layer(true), 6);
}
