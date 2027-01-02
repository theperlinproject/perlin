#include "client/ui/draw/PlaceDraw.hpp"
#include "TestEnvironment.hpp"
#include "ScreenFixture.hpp"
#include "client/ui/HudData.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/UiBackend.hpp"
#include "util/FileIo.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <filesystem>

namespace {
    using namespace perlin;

    constexpr const char* definitions = R"UI({
        "namespace": "hud",
        "hud_screen": {"type": "screen", "controls": [
            {"objective@hud.channel": {"$id": "goal"}}, {"note@hud.channel": {"$id": "note"}},
            {"mode": {"type": "panel", "size": [0, 0], "bindings": [{"binding_name": "#hud_title_text_string"},
                {"binding_name": "#hud_title_text_string", "binding_name_override": "#kept",
                 "binding_condition": "visibility_changed"},
                {"binding_type": "view", "target_property_name": "#visible", "source_property_name":
                 "((not (#hud_title_text_string = #kept)) and ('%.5s' * #hud_title_text_string = 'mode;'))"}]}},
            {"mode_text@hud.kept": {"$source": "mode"}},
            {"notices": {"type": "stack_panel", "size": [100, "100%c"], "factory": {"name": "chat_item_factory",
                "control_ids": {"chat_item": "@hud.notice"}}}},
            {"feed": {"type": "stack_panel", "size": [100, "100%c"], "factory": {"name": "chat_item_factory",
                "max_children_size": 2, "control_ids": {"chat_item": "@hud.line"}}}},
            {"bar": {"type": "panel", "size": [0, 0], "factory": {"name": "hud_actionbar_text_factory",
                "control_ids": {"hud_actionbar_text": "hud_actionbar_text@hud.bar"}}}}]},
        "bar": {"type": "panel", "$actionbar_text": "$actionbar_text", "$alert|default": false,
            "variables": [{"requires": "(('%.6s' * $actionbar_text) = 'alert:')", "$alert": true}], "controls": [
                {"plain@hud.bar_text": {"ignored": "$alert"}},
                {"alert@hud.bar_text": {"ignored": "(not $alert)",
                    "$text": "($actionbar_text - ('%.6s' * $actionbar_text))"}}]},
        "bar_text": {"type": "label", "$text|default": "$actionbar_text", "text": "$text", "localize": false},
        "line": {"type": "label", "text": "#text", "localize": false, "bindings": [{"binding_type": "collection",
            "binding_collection_name": "chat_text_grid", "binding_name": "#chat_text",
            "binding_name_override": "#text"}]},
        "notice": {"type": "panel", "size": ["100%", 10], "$flag": "§m§a", "bindings": [
                {"binding_name": "#jukebox_text", "binding_condition": "once"},
                {"binding_type": "collection", "binding_collection_name": "chat_text_grid",
                 "binding_name": "#chat_text", "binding_name_override": "#text", "binding_condition": "once"},
                {"binding_type": "view", "target_property_name": "#visible", "binding_condition": "once",
                 "source_property_name":
"((not ((#text - $flag) = #text)) and (not ((#jukebox_text - '\t') = #jukebox_text)))"}],
            "controls": [{"body": {"type": "label", "text": "#body", "localize": false, "bindings": [
                {"binding_name": "#jukebox_text", "binding_condition": "once"},
                {"binding_type": "view", "target_property_name": "#body", "binding_condition": "once",
                 "source_property_name": "(#jukebox_text - ('%.5s' * #jukebox_text))"}]}}]},
        "kept": {"type": "label", "text": "#text", "localize": false, "bindings": [{"binding_type": "view",
            "source_control_name": "$source", "source_property_name": "#kept", "target_property_name": "#text"}]},
        "channel": {"type": "panel", "$id|default": "", "$marker": "('%' + $id + '%')", "$zone": "('box_' + $id)",
            "controls": [{"$zone": {"type": "panel", "size": [0, 0], "bindings": [
                {"binding_name": "#hud_title_text_string"},
                {"binding_name": "#hud_title_text_string", "binding_name_override": "#kept",
                 "binding_condition": "visibility_changed"},
                {"binding_type": "view", "target_property_name": "#visible", "source_property_name":
"(not (#hud_title_text_string = #kept) and not ((#hud_title_text_string - $marker) = #hud_title_text_string))"}]}},
                {"text@hud.kept": {"$source": "$zone"}}]}
    })UI";

    class PackHud : public testing::Test {
    protected:
        void SetUp() override {
            const auto pack = data.Path() / "pack";
            std::filesystem::create_directories(pack / "ui");
            ASSERT_TRUE(file::Write(pack / "ui" / "hud_screen.json", definitions));
            library.SetRoots({(pack / "ui").string()});
            ASSERT_TRUE(library.Scan());
            ui::BuildReport report;
            tree = ui::BuildTree(library, "hud.hud_screen", ui::EngineRootVariables(), report, true);
            ASSERT_TRUE(tree);
            ui::PrepareHudBindings(*tree);
            services.anim = &animations;
            services.factoryTemplate = [this](ui::DeferredFactory& factory) {
                ui::BuildReport rows;
                return ui::CompileFactory(library, factory, rows);
            };
            templates.Bind(services, [this]() -> ui::UiLibrary& {
                return library;
            });
        }

        void Show(std::vector<std::string> titles) {
            state.title = titles.back();
            state.recentTitles = std::make_shared<const std::vector<std::string>>(std::move(titles));
        }
        std::vector<std::string> Texts() {
            const ui::HudData source(state);
            texts.clear();
            Collect(*EvaluateTree(*tree, source, services, cache, 320, 180));
            return texts;
        }

        ui::HudState state;

    private:
        void Collect(const ui::LNode& node) {
            if (!node.visible)
                return;
            if (node.type == "label")
                texts.push_back(node.text);
            for (const auto& kid : node.kids)
                Collect(*kid);
        }

        test::TempDataDir data;
        ui::UiLibrary library;
        std::unique_ptr<ui::Node> tree;
        ui::AnimHost animations;
        ui::UiServices services;
        ui::FactoryTemplates templates;
        ui::EvaluationCache cache;
        std::vector<std::string> texts;
    };
}

TEST_F(PackHud, KeepsEveryTitleOfABurst) {
    Show({"%goal%Reach the hill", "mode;duel", "%note%Good luck", "Fight!"});
    const std::vector<std::string> kept{"%goal%Reach the hill", "%note%Good luck", "mode;duel"};
    EXPECT_EQ(Texts(), kept);
    Show({"Fight!"});
    EXPECT_EQ(Texts(), kept) << "a title for nobody changes nothing";
}

TEST_F(PackHud, ChoosesControlsByTheActionBar) {
    state.actionBarAlpha = 1;
    const auto shown = [&](const char* text) {
        state.actionBar = text;
        ++state.actionBarSerial;
        auto texts = Texts();
        std::erase(texts, "");
        return texts;
    };
    EXPECT_EQ(shown("alert:Duel request"), std::vector<std::string>{"Duel request"});
    EXPECT_EQ(shown("Hello"), std::vector<std::string>{"Hello"});
    EXPECT_EQ(shown("(1 + 1)"), std::vector<std::string>{"(1 + 1)"}) << "a text is not an expression";
    EXPECT_EQ(shown("alert:Duel request"), std::vector<std::string>{"Duel request"});
}

// The Hive marks a chat line and sends its text beside it, as a jukebox popup.
TEST_F(PackHud, ShowsNoticesFromTheJukeboxPopup) {
    const auto chat = [&](const char* text) {
        auto& message = *state.rawChat.emplace(state.rawChat.begin());
        message.text = text;
        message.id = state.rawChat.size();
    };
    const auto shows = [&](const char* text) {
        return std::ranges::contains(Texts(), text);
    };
    state.jukeboxText = "icon\tQuest done";
    chat("hello");
    EXPECT_FALSE(shows("Quest done")) << "an ordinary line is no notice";
    chat("§m§a");
    EXPECT_TRUE(shows("Quest done"));
    state.jukeboxText = "icon\tLevel up";
    chat("§m§a");
    EXPECT_TRUE(shows("Quest done")) << "a notice keeps its text when the next one arrives";
    EXPECT_TRUE(shows("Level up"));
}

TEST_F(PackHud, ListsMessagesFromOldToNew) {
    for (const auto* text : {"third", "second", "first"}) {
        auto& message = state.rawChat.emplace_back();
        message.text = text;
        message.id = 4 - state.rawChat.size();
    }
    const auto texts = Texts();
    ASSERT_GE(texts.size(), 2);
    EXPECT_EQ(texts[texts.size() - 2], "second");
    EXPECT_EQ(texts.back(), "third") << "a full list drops its oldest message";
}

TEST(HudBindings, ExperienceBarClipsTheUnfilledFraction) {
    ui::HudState state;
    const ui::HudData source(state);
    json::Value clipped;
    for (const float filled : {0.0f, 0.25f, 1.0f}) {
        state.xpProgress = filled;
        ASSERT_TRUE(source.Global("#exp_progress", clipped));
        EXPECT_DOUBLE_EQ(clipped.NumberOr(), 1.0 - filled);
    }
}

TEST(HudModels, ActorPreviewUsesTheHudDocumentAndItsClip) {
    test::UiRenderer renderer;
    ui::UiBackend backend;
    ASSERT_TRUE(backend.Initialize(renderer));
    backend.Resize(320, 180, 1);
    ui::SceneWriter writer;
    writer.BeginBox(180, 10, 12, 12, 0, "", "", true);
    writer.BeginBox(177, 6, 18, 18, 1, "actor-preview", "", false).key = "42";
    writer.EndBox();
    writer.EndBox();
    ui::Scene scene;
    scene.theme = ui::Theme::Hud;
    scene.nodes = std::move(writer.Nodes());

    std::string error;
    ASSERT_TRUE(backend.SetDocument(scene, error)) << error;
    ASSERT_TRUE(backend.OverlayModels().empty());
    const auto models = backend.HudModels();
    ASSERT_EQ(models.size(), 1);
    EXPECT_EQ(models[0].actorId, 42);
    EXPECT_FLOAT_EQ(models[0].x, 177);
    EXPECT_FLOAT_EQ(models[0].clipLeft, 180);
    EXPECT_FLOAT_EQ(models[0].clipRight, 192);
    scene.nodes.clear();
    ASSERT_TRUE(backend.SetDocument(scene, error)) << error;
    EXPECT_TRUE(backend.HudModels().empty());
}

TEST(HudModels, AnExactScaleCoversTheWholeScreen) {
    struct Renderer : test::UiRenderer {
        std::vector<UiDraw> drawn;
        void UiSubmit(UiLayer, const UiDraw& draw) override {
            drawn.push_back(draw);
        }
    } renderer;
    ui::UiBackend backend;
    ASSERT_TRUE(backend.Initialize(renderer));
    backend.Resize(512, 288, 3, 2.5f);
    EXPECT_FLOAT_EQ(backend.Unit(), 2.5f);
    ui::Scene scene;
    scene.theme = ui::Theme::Hud;
    ui::SceneBuilder nodes(scene.nodes);
    ui::kit::Rect(nodes, 0, 0, 512, 288, "#ff0000ff");
    std::string error;
    ASSERT_TRUE(backend.SetDocument(scene, error)) << error;
    backend.Render();
    ASSERT_FALSE(renderer.drawn.empty());
    EXPECT_FLOAT_EQ(renderer.drawn[0].model[0], 2.5f);
    EXPECT_FLOAT_EQ(renderer.drawn[0].model[5], 2.5f);

    UiDraw clipped;
    clipped.scissor = true;
    const int atThree[4] = {300, 120, 600, 300}; // 100, 40, 200 and 100 units at the whole scale
    std::ranges::copy(atThree, clipped.scissorRect);
    const float placed = 2.5f / 3.0f;
    ui::draw::PlaceScissor(clipped, ui::draw::Affine::Scale(placed, placed));
    EXPECT_NEAR(clipped.scissorRect[0], 250, 1);
    EXPECT_NEAR(clipped.scissorRect[1], 100, 1);
    EXPECT_NEAR(clipped.scissorRect[2], 500, 2);
    EXPECT_NEAR(clipped.scissorRect[3], 250, 2);
}

TEST(HudTextures, RecoversTextAndImagesAfterAFailedUpload) {
    struct Renderer : test::UiRenderer {
        bool ready = false;
        uint32_t font = 0, image = 0;
        std::vector<uint32_t> drawn;

        uint32_t UiCreateTexture(int width, int, const uint8_t*, bool, bool) override {
            if (!ready)
                return 0;
            return (width == 1 ? image : font) = next++;
        }

        void UiSubmit(UiLayer, const UiDraw& draw) override {
            drawn.push_back(draw.texture);
        }
    } renderer;
    ui::UiBackend backend;
    ASSERT_TRUE(backend.Initialize(renderer));
    backend.Resize(320, 180, 1);
    ui::Scene scene;
    scene.theme = ui::Theme::Hud;
    ui::SceneBuilder nodes(scene.nodes);
    ui::kit::Label(nodes, 15, 20, 200, "", ui::kit::Plain("The visible label"));
    ui::kit::Image(nodes, 20, 50, 16, 16, "mc:white");
    std::string error;
    ASSERT_TRUE(backend.SetDocument(scene, error)) << error;
    backend.Render();
    EXPECT_TRUE(renderer.drawn.empty());
    renderer.ready = true;
    for (int frame = 0; frame < 4; ++frame) {
        renderer.drawn.clear();
        backend.Render();
    }
    EXPECT_NE(renderer.font, 0u);
    EXPECT_NE(renderer.image, 0u);
    EXPECT_TRUE(std::ranges::contains(renderer.drawn, renderer.font));
    EXPECT_TRUE(std::ranges::contains(renderer.drawn, renderer.image));
    backend.Shutdown();
}
