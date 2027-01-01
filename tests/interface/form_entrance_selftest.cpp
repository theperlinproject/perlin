#include "client/ui/SceneEmit.hpp"
#include "client/ui/UiAnimation.hpp"
#include "client/ui/FormRoutes.hpp"
#include "client/ui/HudData.hpp"
#include "client/systems/text/McFont.hpp"

#include <gtest/gtest.h>

using namespace perlin;
using namespace perlin::ui;
namespace {
    struct Data : UiData {
        bool Global(const std::string&, json::Value&) const override {
            return false;
        }
    };
    json::Value Parse(const char* input) {
        json::Value v;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(input, v, error)) << error;
        return v;
    }
    std::unique_ptr<Node> Make(const char* name, const char* type, const char* props) {
        auto n = std::make_unique<Node>();
        n->name = n->path = name;
        n->ns = "test";
        n->type = type;
        n->props = Parse(props);
        return n;
    }
    std::unique_ptr<Node> Button() {
        auto button = Make(
            "button", "button",
            R"({"size":[80,20],"collection_name":"form_buttons","collection_index":0,"button_mappings":[{"to_button_id":"button.form_button_click","mapping_type":"pressed"}]})");
        button->children.push_back(Make("text", "label", R"({"size":[80,20],"text":"Default Settings"})"));
        return button;
    }
}
class FormEntranceTest : public testing::Test {
protected:
    FormEntranceTest() {
        svc.anim = &anim;
        svc.textWidth = [](const std::string& s, float scale, FontKind) {
            return McFont::Instance().Width(s, scale);
        };
        svc.lineHeight = [](float scale, FontKind) {
            return 9 * scale;
        };
        svc.animDef = [](const std::string& ref, const std::string&) {
            if (ref == "@test.delay")
                return Parse(R"({"anim_type":"alpha","duration":0.05,"from":0,"to":0,"next":"@test.fade"})");
            if (ref == "@test.fade")
                return Parse(R"({"anim_type":"alpha","duration":0.25,"from":0,"to":1})");
            if (ref == "@test.decor")
                return Parse(R"({"anim_type":"flip_book","fps":10,"frame_count":8,"looping":true})");
            if (ref == "@test.enter")
                return Parse(R"({"anim_type":"wait","duration":0.2,"play_event":"screen.entrance_push"})");
            if (ref == "@test.wait")
                return Parse(R"({"anim_type":"wait","duration":0.05,"next":"@test.fade"})");
            if (ref == "@test.fade_then_loop")
                return Parse(R"({"anim_type":"alpha","duration":0.25,"from":0,"to":1,"next":"@test.decor"})");
            return json::Value{};
        };
    }
    Data data;
    AnimHost anim;
    UiServices svc;
    SceneEmitter emitter;
};

TEST_F(FormEntranceTest, DisabledRoutesAreDeferred) {
    auto root = Make("root", "panel", "{}");
    auto panel = Make("route", "panel", R"({"visible":false,"enabled":false})");
    panel->bindings.push_back(Parse(R"({"binding_name":"#title_text"})"));
    panel->bindings.push_back(Parse(
        R"json({"binding_type":"view","source_property_name":"(#title_text = 'show')","target_property_name":"#visible"})json"));
    panel->bindings.push_back(Parse(
        R"json({"binding_type":"view","source_property_name":"(#title_text = 'show')","target_property_name":"#enabled"})json"));
    panel->children.push_back(Button());
    root->children.push_back(std::move(panel));
    PrepareFormRoutes(*root);
    EXPECT_TRUE(root->children[0]->deferDisabledPanel);
    // The title can also come straight from the form factory, without a binding of its own.
    root->children[0]->bindings.erase(root->children[0]->bindings.begin());
    PrepareFormRoutes(*root);
    EXPECT_TRUE(root->children[0]->deferDisabledPanel);
    auto observer = Make("observer", "panel", "{}");
    observer->bindings.push_back(Parse(
        R"({"source_control_name":"button","source_property_name":"#enabled","target_property_name":"#visible"})"));
    root->children.push_back(std::move(observer));
    PrepareFormRoutes(*root);
    EXPECT_FALSE(root->children[0]->deferDisabledPanel);
}

TEST_F(FormEntranceTest, RowsWithoutActionsAreInformational) {
    SceneDoc cards;
    const std::vector<FormButton> rows{{.text = "24 party size\n+4 clan capacity"},
                                       {.text = "32 party size\n+5 clan capacity"}};
    for (const FormButton& row : rows) {
        SceneNode label;
        label.kind = SceneNode::Text;
        label.runs = ParseFormatLines(row.text, "");
        cards.scene.nodes.push_back(std::move(label));
    }
    EXPECT_FALSE(FormRowsAreInformational(cards, rows));
    SceneNode close;
    close.id = "close";
    cards.scene.nodes.push_back(std::move(close));
    EXPECT_TRUE(FormRowsAreInformational(cards, rows));
    cards.scene.nodes[1].runs = ParseFormatLines("32 party size", "");
    EXPECT_FALSE(FormRowsAreInformational(cards, rows));
}

TEST_F(FormEntranceTest, OpaqueLoopsDoNotHideTheForm) {
    // A transparent loading overlay must not keep an otherwise idle screen ticking.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"({
            "namespace":"test",
            "screen":{"type":"panel","$use_loading_bars|default":true,"controls":[
                {"loading":{"type":"panel","visible":"$use_loading_bars","alpha":0,
                    "propagate_alpha":true,"controls":[
                        {"bars":{"type":"image","anims":["@test.decor"]}}
                    ]}}
            ]}
        })"));
    auto vars = EngineRootVariables();
    BuildReport report;
    auto idle = BuildTree(*library, "test.screen", vars, report);
    ASSERT_TRUE(idle);
    auto result = perlin::ui::EvaluateTree(*idle, data, svc, 320, 240);
    anim.now = 0.1;
    result = perlin::ui::EvaluateTree(*idle, data, svc, 320, 240);
    EXPECT_TRUE(result);
    EXPECT_FALSE(anim.animating);
    vars["$use_loading_bars"] = json::Value(true);
    auto active = BuildTree(*library, "test.screen", vars, report);
    ASSERT_TRUE(active);
    anim = {};
    result = perlin::ui::EvaluateTree(*active, data, svc, 320, 240);
    anim.now = 0.1;
    result = perlin::ui::EvaluateTree(*active, data, svc, 320, 240);
    EXPECT_TRUE(result);
    EXPECT_TRUE(anim.animating);
    anim = {};
}

TEST_F(FormEntranceTest, DeferredRoutesOpenOnTheirTitle) {
    // The form factory supplies the title. Only the matching selector should expand.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","controls":[{"slot@test.selector":{}}]},
            "selector":{"type":"collection_panel","visible":false,"enabled":false,
                "collection_name":"menus","property_bag":{"#collection_length":["item"],"#title_text":"other"},
                "factory":{"name":"menus","control_ids":{"item":"@test.menu"}},
                "bindings":[
                    {"binding_type":"view","source_property_name":"(#title_text = 'market')","target_property_name":"#visible"},
                    {"binding_type":"view","source_property_name":"(#title_text = 'market')","target_property_name":"#enabled"}
                ]},
            "menu":{"type":"panel","controls":[{"price":{"type":"label","text":"Price"}}]}
        })json"));
    BuildReport report;
    auto screen = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(screen);
    ASSERT_EQ(screen->children.size(), 1);
    auto& slot = *screen->children.front();
    PrepareFormRoutes(*screen);
    EXPECT_TRUE(slot.deferDisabledPanel);
    auto hidden = perlin::ui::EvaluateTree(*screen, data, svc, 320, 240);
    ASSERT_TRUE(hidden);
    ASSERT_EQ(hidden->kids.size(), 1);
    EXPECT_TRUE(hidden->kids.front()->kids.empty());
    slot.props.Set("property_bag", Parse(R"({"#collection_length":["item"],"#title_text":"market"})"));
    auto active = perlin::ui::EvaluateTree(*screen, data, svc, 320, 240);
    ASSERT_TRUE(active);
    ASSERT_EQ(active->kids.size(), 1);
    EXPECT_EQ(active->kids.front()->kids.size(), 1);
    auto observer = Make("observer", "panel", "{}");
    observer->bindings.push_back(Parse(
        R"({"source_control_name":"price","source_property_name":"#text","target_property_name":"#text"})"));
    screen->children.push_back(std::move(observer));
    PrepareFormRoutes(*screen);
    EXPECT_FALSE(slot.deferDisabledPanel);
    auto deferred = BuildTree(*library, "test.screen", EngineRootVariables(), report, true);
    ASSERT_TRUE(deferred);
    ASSERT_EQ(deferred->children.size(), 1);
    PrepareFormRoutes(*deferred);
    EXPECT_TRUE(deferred->children.front()->deferDisabledPanel);
    deferred->children.push_back(std::move(screen->children.back()));
    PrepareFormRoutes(*deferred);
    EXPECT_FALSE(deferred->children.front()->deferDisabledPanel);
    anim = {};
}

TEST_F(FormEntranceTest, FactoryRowsCompileWhenShown) {
    // One panel hosts a selector per kind of form, each reading the title through a sibling.
    // Hidden kinds must stay empty, or every open form evaluates all of them.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "screen":{"type":"panel","controls":[{"forms":{"type":"panel","controls":[
                {"form_title":{"type":"panel","property_bag":{"#t":"grid"}}},
                {"list@test.kind":{"$kind":"(#t = 'list')","$entry":{"form":"@test.list_form"}}},
                {"grid@test.kind":{"$kind":"(#t = 'grid')","$entry":{"form":"@test.grid_form"}}},
                {"tab":{"type":"collection_panel","visible":false,"enabled":false,"collection_name":"tab",
                    "property_bag":{"#collection_length":["form"]},
                    "factory":{"name":"tab","control_ids":{"form":"@test.list_form"}},
                    "bindings":[{"binding_type":"view","source_control_name":"form_title",
                        "source_property_name":"(#t = 'tab')","target_property_name":"#visible"}]}}
            ]}}]},
            "kind":{"type":"collection_panel","visible":false,"enabled":false,"collection_name":"kind",
                "property_bag":{"#collection_length":["form"]},
                "factory":{"name":"kind","control_ids":"$entry"},
                "bindings":[
                    {"binding_type":"view","source_control_name":"form_title","source_property_name":"#t","target_property_name":"#t"},
                    {"binding_type":"view","source_property_name":"$kind","target_property_name":"#visible"},
                    {"binding_type":"view","source_property_name":"$kind","target_property_name":"#enabled"},
                    {"binding_name":"#poll","binding_name_override":"#collection_length"}
                ]},
            "list_form":{"type":"panel","controls":[{"row":{"type":"label","text":"List"}}]},
            "grid_form":{"type":"panel","controls":[{"cell":{"type":"label","text":"Grid"}}]}
        })json"));
    BuildReport report;
    auto screen = BuildTree(*library, "test.screen", EngineRootVariables(), report, true);
    ASSERT_TRUE(screen);
    ASSERT_EQ(screen->children.size(), 1);
    EXPECT_EQ(screen->children.front()->children.size(), 4);
    auto& kinds = screen->children.front()->children;
    PrepareFormRoutes(*screen);
    EXPECT_FALSE(kinds[0]->deferDisabledPanel);
    EXPECT_TRUE(kinds[1]->deferDisabledPanel);
    EXPECT_TRUE(kinds[2]->deferDisabledPanel);
    EXPECT_FALSE(kinds[3]->deferDisabledPanel); // nothing says when the game fills this one
    int compiled = 0;
    auto services = svc;
    services.factoryTemplate = [&](DeferredFactory& factory) {
        ++compiled;
        return CompileFactory(*library, factory, report);
    };
    EvaluationCache cache;
    const auto sizes = [&] {
        const auto* layout = EvaluateTree(*screen, data, services, cache, 320, 240);
        std::vector<size_t> out;
        for (const auto& kind : layout->kids.front()->kids)
            out.push_back(kind->kids.size());
        return out;
    };
    EXPECT_EQ(sizes(), (std::vector<size_t>{0, 0, 1, 1}));
    EXPECT_EQ(compiled, 2);
    EXPECT_EQ(sizes(), (std::vector<size_t>{0, 0, 1, 1})); // the hidden kind is reused empty
    kinds[0]->props.Set("property_bag", Parse(R"({"#t":"list"})"));
    cache.Reset();
    EXPECT_EQ(sizes(), (std::vector<size_t>{0, 1, 0, 1}));
    // A control outside reads a name that only an entry can hold.
    auto observer = Make("observer", "panel", "{}");
    observer->bindings.push_back(Parse(
        R"({"source_control_name":"row","source_property_name":"#text","target_property_name":"#text"})"));
    screen->children.push_back(std::move(observer));
    auto again = BuildTree(*library, "test.screen", EngineRootVariables(), report, true);
    again->children.push_back(std::move(screen->children.back()));
    PrepareFormRoutes(*again);
    EXPECT_FALSE(again->children.front()->children[1]->deferDisabledPanel);
    anim = {};
}

TEST_F(FormEntranceTest, RadioButtonsReportTheirSelection) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"({
            "namespace":"test",
            "cards":{"type":"panel","size":[160,80],"controls":[
                {"kit":{"type":"toggle","size":[60,40],"toggle_name":"kits","radio_toggle_group":true,
                    "toggle_group_forced_index":3,"toggle_group_default_selected":0}},
                {"pane":{"type":"button","size":[80,20],"collection_name":"form_buttons","collection_index":0,
                    "button_mappings":[{"to_button_id":"button.form_button_click","mapping_type":"pressed"}],
                    "bindings":[{"binding_type":"view","source_control_name":"kit",
                        "source_property_name":"#toggle_state","target_property_name":"#visible"}]}}
            ]}
        })"));
    auto vars = EngineRootVariables();
    BuildReport report;
    auto root = BuildTree(*library, "test.cards", vars, report);
    ASSERT_TRUE(root);
    std::unordered_map<std::string, int> selection;
    auto services = svc;
    services.radioSelection = &selection;
    EvaluationCache cache;
    const auto build = [&] {
        auto* layout = EvaluateTree(*root, data, services, cache, 160, 80);
        return emitter.Emit(*layout, 160, 80, EmitLayout::Screen);
    };
    const auto initial = build();
    EXPECT_TRUE(SceneHasId(initial, "radio:3:kits"));
    EXPECT_FALSE(SceneHasId(initial, "fb:0"));
    EXPECT_FALSE(SelectRadio("fb:0", selection));
    EXPECT_FALSE(SelectRadio("radio:-1:kits", selection));
    EXPECT_TRUE(SelectRadio("radio:3:kits", selection));
    EXPECT_TRUE(SceneHasId(build(), "fb:0"));
    selection.clear();
    EXPECT_FALSE(SceneHasId(build(), "fb:0"));
}

TEST_F(FormEntranceTest, ClippedTextStaysInsideItsLine) {
    for (const int row : {0, 1}) {
        auto window = Make("window", "panel", R"({"size":[100,9],"clips_children":true})");
        const auto props =
            std::string(
                R"({"font_type":"smooth","text":"First\nSecond","size":[90,38],"line_padding":10,"anchor_from":"top_left","anchor_to":"top_left","offset":[0,)") +
            std::to_string(-5 - 20 * row) + "]}";
        window->children.push_back(Make("caption", "label", props.c_str()));
        auto layout = EvaluateTree(*window, data, svc, 100, 9);
        ASSERT_TRUE(layout);
        auto doc = emitter.Emit(*layout, 100, 9, EmitLayout::Screen);
        ASSERT_EQ(doc.scene.nodes.size(), 1);
        ASSERT_EQ(doc.scene.nodes.front().children.size(), 1);
        const auto& text = doc.scene.nodes.front().children.front();
        const float y = text.y + row * text.lineHeight;
        EXPECT_GE(y, 0);
        EXPECT_LE(y + 8, 9);
    }
}

TEST_F(FormEntranceTest, LinePaddingIsOnBothSidesOfALine) {
    const auto top = [&](const char* props) {
        auto screen = Make("screen", "panel", R"({"size":[100,100]})");
        screen->children.push_back(Make("text", "label", props));
        auto layout = EvaluateTree(*screen, data, svc, 100, 100);
        const auto nodes = emitter.Emit(*layout, 100, 100, EmitLayout::Screen).scene.nodes;
        return nodes.empty() ? -1.f : nodes.front().y;
    };
    const auto plain = top(R"({"text":"Icon","anchor_from":"center","anchor_to":"center"})");
    const auto squeezed =
        top(R"({"text":"Icon","line_padding":-7,"anchor_from":"center","anchor_to":"center"})");
    EXPECT_GT(plain, 0);
    EXPECT_FLOAT_EQ(squeezed, plain) << "the text stays centered in a box of one pixel";
}

TEST_F(FormEntranceTest, WindowsShowWholeLines) {
    const auto emit = [&](float height, const char* label) {
        auto window = Make("window", "panel", R"({"clips_children":true})");
        window->children.push_back(Make("caption", "label", label));
        auto layout = EvaluateTree(*window, data, svc, 100, height);
        return emitter.Emit(*layout, 100, height, EmitLayout::Screen).scene.nodes.front();
    };
    const auto description = emit(
        19,
        R"({"text":"Duels\nRanked","size":["100%",30],"anchor_from":"center","anchor_to":"center","offset":[0,4]})");
    ASSERT_EQ(description.children.size(), 1);
    EXPECT_EQ(description.children.front().y, 0) << "the first line is not cut";
    const auto name = emit(
        22,
        R"({"text":"Duels\nRanked","font_scale_factor":2,"anchor_from":"top_left","anchor_to":"top_left"})");
    ASSERT_EQ(name.children.size(), 1);
    EXPECT_TRUE(std::ranges::none_of(name.children.front().runs, [](const SceneRun& run) {
        return run.text == "\n";
    })) << "no sliver of the next line shows";
}

TEST_F(FormEntranceTest, HoverArtworkKeepsTheLayerOfItsList) {
    auto offer =
        Make("offer", "button", R"({"size":[40,40],"default_control":"plain","hover_control":"glow"})");
    offer->children.push_back(Make("plain", "image", R"({"layer":4,"texture":"textures/a"})"));
    offer->children.push_back(Make("glow", "image", R"({"layer":300,"texture":"textures/b"})"));
    auto list = Make("list", "scroll_view", R"({"size":[100,100],"scroll_content":"rows"})");
    list->children.push_back(Make("rows", "stack_panel", R"({"size":[100,400]})"));
    list->children.front()->children.push_back(std::move(offer));
    auto layout = EvaluateTree(*list, data, svc, 100, 100);
    EXPECT_EQ(emitter.Emit(*layout, 100, 100, EmitLayout::Screen).scene.nodes.front().z, "4");
}

TEST_F(FormEntranceTest, ScrollingProjectsTheIndexedRows) {
    auto view = Make("view", "scroll_view", R"({"size":[120,100],"scroll_content":"paper"})");
    auto stack = Make(
        "paper", "stack_panel",
        R"({"anchor_from":"top_left","anchor_to":"top_left","size":[100,2000],"orientation":"vertical"})");
    for (int i = 0; i < 100; i++) {
        auto button = Button();
        button->path = button->name = "row" + std::to_string(i);
        button->props.Set("collection_index", json::Value(i));
        stack->children.push_back(std::move(button));
    }
    view->children.push_back(std::move(stack));
    view->children.push_back(Make("scrollbar_track", "scroll_track", R"({"size":[6,100]})"));
    view->children.push_back(
        Make("scrollbar_box", "scrollbar_box", R"({"size":[6,20],"draggable":"vertical"})"));
    UiServices scrolling;
    scrolling.textWidth = svc.textWidth;
    scrolling.lineHeight = svc.lineHeight;
    auto frozen = EvaluateTree(*view, data, scrolling, 120, 100);
    ASSERT_TRUE(frozen);
    EXPECT_EQ(frozen->scrollRange, 1900);
    SceneEmitter fast, reference;
    fast.IndexScroll(*frozen);
    const auto visible = [](const SceneDoc& doc) {
        std::vector<std::pair<std::string, float>> buttons;
        const auto walk = [&](auto& self, const auto& nodes, float y) -> void {
            for (const auto& n : nodes) {
                const float top = y + n.y;
                if (n.id.starts_with("fb:") && top < 100 && top + n.h > 0)
                    buttons.emplace_back(n.id, top);
                self(self, n.children, top);
            }
        };
        walk(walk, doc.scene.nodes, 0.f);
        return buttons;
    };
    for (float offset : {0.f, 40.26f, 300.f, 1680.7f, 1910.f, 35.5f, -10.f}) {
        EXPECT_TRUE(fast.ProjectScroll(offset));
        auto actual = fast.Emit(*frozen, 120, 100, EmitLayout::Screen);
        scrolling.scrollOffset = offset;
        auto fresh = EvaluateTree(*view, data, scrolling, 120, 100);
        auto expected = reference.Emit(*fresh, 120, 100, EmitLayout::Screen);
        EXPECT_GE(visible(actual).size(), 5);
        EXPECT_EQ(visible(actual), visible(expected));
        EXPECT_NEAR(fast.Thumb().top, reference.Thumb().top, 0.001f);
        EXPECT_FALSE(SceneHasId(actual, offset > 1500 ? "fb:0" : "fb:99"));
    }
    fast.ClearScrollIndex();
    EXPECT_FALSE(fast.ProjectScroll(5));
}

TEST_F(FormEntranceTest, ZeroScaleLabelsDrawNothing) {
    auto label =
        Make("zero_scale", "label", R"({"size":[80,20],"text":"Invisible label","font_scale_factor":0})");
    auto layout = EvaluateTree(*label, data, svc, 320, 180);
    ASSERT_TRUE(layout);
    EXPECT_FALSE(SceneHasText(emitter.Emit(*layout, 320, 180, EmitLayout::Screen), "Invisible label"));
}

TEST_F(FormEntranceTest, EditBoxesShowTheirPlaceholder) {
    auto edit = Make("edit", "edit_box", R"({"size":[80,20],"place_holder_control":"example"})");
    edit->children.push_back(Make("display_text", "label", R"({"size":[80,20],"text":""})"));
    auto wrapper = Make("visibility_panel", "panel", R"({"size":[80,20]})");
    wrapper->children.push_back(Make("example", "label", R"({"size":[80,20],"text":"000000"})"));
    edit->children.push_back(std::move(wrapper));
    auto layout = EvaluateTree(*edit, data, svc, 320, 180);
    ASSERT_TRUE(layout);
    std::string entered;
    bool focused = false;
    emitter.SetEditText([&](const LNode&, std::string& text, std::string& placeholder, bool& isFocused) {
        text = entered;
        placeholder = "Fallback example";
        isFocused = focused;
        return true;
    });
    const auto emit = [&] {
        return emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    };
    auto idle = emit();
    EXPECT_TRUE(SceneHasText(idle, "000000"));
    EXPECT_FALSE(SceneHasText(idle, "Fallback example"));
    focused = true;
    EXPECT_FALSE(SceneHasText(emit(), "000000"));
    entered = "47";
    auto editing = emit();
    EXPECT_TRUE(SceneHasText(editing, "47_"));
    EXPECT_FALSE(SceneHasText(editing, "000000"));
    focused = false;
    auto filled = emit();
    EXPECT_TRUE(SceneHasText(filled, "47"));
    EXPECT_FALSE(SceneHasText(filled, "000000"));
    entered.clear();
    EXPECT_TRUE(SceneHasText(emit(), "000000"));
    edit->children.pop_back();
    layout = EvaluateTree(*edit, data, svc, 320, 180);
    EXPECT_TRUE(layout);
    EXPECT_TRUE(SceneHasText(emit(), "Fallback example"));
    emitter.SetEditText({});
}

TEST_F(FormEntranceTest, ButtonsAppearAfterTheirAnimation) {
    auto root = Make("root", "panel", "{}");
    auto ancestor =
        Make("ancestor", "panel", R"({"size":[120,60],"propagate_alpha":true,"anims":["@test.delay"]})");
    auto intermediate = Make("middle", "panel", R"({"size":["100%","100%"]})");
    intermediate->children.push_back(Button());
    ancestor->children.push_back(std::move(intermediate));
    root->children.push_back(std::move(ancestor));
    FormContentGate buttonGate, textGate;
    for (double t : {0.0, 0.03, 0.15, 0.35, 0.8}) {
        anim.now = t;
        auto layout = EvaluateTree(*root, data, svc, 320, 180);
        ASSERT_TRUE(layout);
        auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        const auto buttons = CheckFormButtons(*layout, scene, anim);
        const auto text = CheckFormText(*layout, scene, anim, "Default");
        EXPECT_TRUE(buttonGate.Accept(buttons));
        EXPECT_TRUE(textGate.Accept(text));
        if (t < 0.05) {
            EXPECT_EQ(buttons, FormContentState::Pending);
            EXPECT_EQ(text, FormContentState::Pending);
            EXPECT_FALSE(SceneHasId(scene, "fb:", true));
            EXPECT_FALSE(SceneHasText(scene, "Default"));
            EXPECT_FALSE(buttonGate.validated);
            EXPECT_FALSE(textGate.validated);
            EXPECT_TRUE(anim.animating);
        } else {
            EXPECT_EQ(buttons, FormContentState::Present);
            EXPECT_EQ(text, FormContentState::Present);
            EXPECT_TRUE(buttonGate.validated);
            EXPECT_TRUE(textGate.validated);
        }
    }
    // A subsequent authored visibility change must not replace a validated form.
    EXPECT_TRUE(buttonGate.Accept(FormContentState::Missing));
    EXPECT_TRUE(textGate.Accept(FormContentState::Missing));
}

TEST_F(FormEntranceTest, MissingButtonsNeedTime) {
    FormContentGate buttonGate, textGate;
    buttonGate = {};
    textGate = {};
    EXPECT_FALSE(buttonGate.Accept(FormContentState::Missing));
    EXPECT_FALSE(textGate.Accept(FormContentState::Missing));
}

TEST_F(FormEntranceTest, NewsCyclesThroughItsPages) {
    // Unrelated animated art must not conceal a genuinely broken form forever.
    // A news banner beside the buttons: arrows with pack events turn both cyclers, number keys
    // press their button from anywhere, and a button without an action still reacts to the pointer.
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
            "namespace":"test",
            "news":{"type":"panel","size":[200,100],"controls":[
                {"banner":{"type":"image_cycler","size":[100,40],"next_sub_page_button_name":"button.news_next",
                    "prev_sub_page_button_name":"button.news_prev",
                    "images":[{"texture_path":"textures/one"},{"texture_path":"textures/two"}]}},
                {"caption":{"type":"label_cycler","size":[100,10],"next_sub_page_button_name":"button.news_next",
                    "prev_sub_page_button_name":"button.news_prev","text_labels":["First","Second"]}},
                {"next":{"type":"button","size":[10,40],"button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.news_next","mapping_type":"pressed"}]}},
                {"row":{"type":"button","size":[80,20],"collection_name":"form_buttons","collection_index":0,
                    "default_control":"rest","hover_control":"hot","pressed_control":"held","button_mappings":[
                    {"from_button_id":"button.menu_select","to_button_id":"button.form_button_click","mapping_type":"pressed"},
                    {"from_button_id":"button.slot1","to_button_id":"button.form_button_click","mapping_type":"global"}],
                    "controls":[{"rest":{"type":"image","texture":"textures/rest"}},
                        {"hot":{"type":"image","texture":"textures/hot"}},
                        {"held":{"type":"image","texture":"textures/held"}}]}},
                {"stage":{"type":"button","size":[50,50],"default_control":"rest","hover_control":"hot",
                    "button_mappings":[],"controls":[{"rest":{"type":"image","texture":"textures/still"}},
                        {"hot":{"type":"image","texture":"textures/lively"}}]}}
            ]}
        })json"));
    BuildReport report;
    auto news = BuildTree(*library, "test.news", EngineRootVariables(), report);
    ASSERT_TRUE(news);
    EXPECT_TRUE(report.invalidControls.empty());
    CyclerPages pages;
    auto services = svc;
    services.cyclerPages = &pages;
    EvaluationCache cache;
    const LNode* layout = nullptr;
    const auto build = [&] {
        layout = EvaluateTree(*news, data, services, cache, 200, 100);
        return emitter.Emit(*layout, 200, 100, EmitLayout::Screen);
    };
    const auto shows = [](const SceneDoc& doc, std::string_view texture) -> const SceneNode* {
        const auto find = [&](auto& self, const std::vector<SceneNode>& nodes,
                              const SceneNode* owner) -> const SceneNode* {
            for (const auto& n : nodes) {
                if (n.src == texture)
                    return owner ? owner : &n;
                if (const auto* found = self(self, n.children, &n))
                    return found;
            }
            return nullptr;
        };
        return find(find, doc.scene.nodes, nullptr);
    };
    auto doc = build();
    EXPECT_TRUE(shows(doc, "textures/one"));
    EXPECT_FALSE(shows(doc, "textures/two"));
    EXPECT_TRUE(SceneHasText(doc, "First"));
    EXPECT_TRUE(SceneHasId(doc, "jb:button.news_next"));
    EXPECT_TRUE(SceneHasId(doc, "fb:0"));
    EXPECT_EQ(shows(doc, "textures/rest")->cls, "df");
    EXPECT_EQ(shows(doc, "textures/hot")->cls, "hv up");
    EXPECT_EQ(shows(doc, "textures/held")->cls, "pr");
    EXPECT_EQ(shows(doc, "textures/still")->cls, "df");
    EXPECT_EQ(shows(doc, "textures/lively")->cls, "hv");
    EXPECT_FALSE(TurnCyclerPages(*layout, "button.other", pages));
    EXPECT_FALSE(TurnCyclerPages(*layout, "", pages));
    EXPECT_TRUE(TurnCyclerPages(*layout, PackButtonEvent("jb:button.news_next"), pages));
    doc = build();
    EXPECT_TRUE(shows(doc, "textures/two"));
    EXPECT_FALSE(shows(doc, "textures/one"));
    EXPECT_TRUE(SceneHasText(doc, "Second"));
    EXPECT_TRUE(TurnCyclerPages(*layout, "button.news_next", pages)); // wraps to the first page
    EXPECT_TRUE(shows(build(), "textures/one"));
    EXPECT_TRUE(TurnCyclerPages(*layout, "button.news_prev", pages)); // and back to the last one
    EXPECT_TRUE(shows(build(), "textures/two"));
    EXPECT_EQ(ShortcutCommand(*layout, "button.slot1"), "fb:0");
    EXPECT_TRUE(ShortcutCommand(*layout, "button.slot2").empty());
}

TEST_F(FormEntranceTest, CustomSettingsNeedASubmitAction) {
    auto panel = Make("settings", "panel", "{}");
    panel->children.push_back(Button());
    auto layout = EvaluateTree(*panel, data, svc, 320, 180);
    auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    EXPECT_EQ(CheckFormButtons(*layout, scene, anim, true), FormContentState::Missing);
    panel->children.push_back(Make(
        "save", "button",
        R"({"size":[80,20],"button_mappings":[{"to_button_id":"button.submit_custom_form","mapping_type":"pressed"}]})"));
    layout = EvaluateTree(*panel, data, svc, 320, 180);
    scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    EXPECT_EQ(CheckFormButtons(*layout, scene, anim, true), FormContentState::Present);
}

TEST_F(FormEntranceTest, TransparentPanelsWithoutAnEntranceHaveNoButtons) {
    anim = {};
    auto broken = Make("broken", "panel", "{}");
    auto transparent = Make("transparent", "panel", R"({"size":[120,60],"alpha":0,"propagate_alpha":true})");
    transparent->children.push_back(Button());
    broken->children.push_back(std::move(transparent));
    broken->children.push_back(Make("art", "image", R"({"size":[10,10],"anims":["@test.decor"]})"));
    auto layout = EvaluateTree(*broken, data, svc, 320, 180);
    auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    EXPECT_TRUE(anim.animating);
    EXPECT_EQ(CheckFormButtons(*layout, scene, anim), FormContentState::Missing);
    EXPECT_EQ(CheckFormText(*layout, scene, anim, "Default"), FormContentState::Missing);
}

TEST_F(FormEntranceTest, WaitingPanelsArePendingThenMissing) {
    // A known screen entrance can create its controls later. The exception
    // expires at the authored duration even when no action was ever created.
    anim = {};
    auto wait = Make("wait", "panel", R"({"anims":["@test.enter"]})");
    auto layout = EvaluateTree(*wait, data, svc, 320, 180);
    auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    EXPECT_EQ(CheckFormButtons(*layout, scene, anim), FormContentState::Pending);
    anim.now = 0.21;
    layout = EvaluateTree(*wait, data, svc, 320, 180);
    scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    EXPECT_EQ(CheckFormButtons(*layout, scene, anim), FormContentState::Missing);
}

TEST_F(FormEntranceTest, WaitsAndFadesAreEntrances) {
    // An explicit wait and a finite fade leading into a decorative loop are
    // both valid entrances, unlike an unrelated looping animation.
    for (const char* props : {R"({"alpha":0,"propagate_alpha":true,"anims":["@test.wait"]})",
                              R"({"alpha":0,"propagate_alpha":true,"anims":["@test.fade_then_loop"]})"}) {
        anim = {};
        auto start = Make("start", "panel", props);
        start->children.push_back(Button());
        auto layout = EvaluateTree(*start, data, svc, 320, 180);
        auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        EXPECT_EQ(CheckFormButtons(*layout, scene, anim), FormContentState::Pending);
        anim.now = 0.20;
        layout = EvaluateTree(*start, data, svc, 320, 180);
        scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        EXPECT_EQ(CheckFormButtons(*layout, scene, anim), FormContentState::Present);
    }
}

TEST(FormTransition, OnlyStockScreenAnimationsGiveWayToTheFade) {
    EXPECT_TRUE(IsStockTransition("common.screen_entrance_animation_push_offset"));
    EXPECT_TRUE(IsStockTransition("common.screen_exit_animation_pop_fade"));
    EXPECT_TRUE(IsStockTransition("common.container_screen_entrance_animation_push"));
    EXPECT_FALSE(IsStockTransition("server_form.exit_wait"));
    EXPECT_FALSE(IsStockTransition("shop.screen_entrance_animation_push"));
    EXPECT_FALSE(IsStockTransition("common.flying_item_renderer"));
    EXPECT_EQ(AnimationName("@fade", "shop"), "shop.fade");
    EXPECT_EQ(AnimationName("@common.fade", "shop"), "common.fade");
}

TEST(FormRouteWarmup, CompilesOnlyTheOwningGameSelector) {
    auto root = Make("server_form_factory", "factory", "{}");
    auto menu = std::shared_ptr<Node>(Make("choices", "panel", "{}"));
    root->factoryControls.push_back({"long_form", menu, {}});
    auto library =
        jsonui::engine::UiLibrary::WithDocument(std::make_shared<jsonui::engine::UiLibrary>(),
                                                Parse(R"({"namespace":"test","picker":{"type":"panel"}})"));
    for (auto ids : {R"({"property_bag":{"#if_true":["shop"]}})",
                     R"({"property_bag":{"#if_true":["game_selector"]}})"}) {
        auto slot = Make("route", "collection_panel", ids);
        auto deferred = std::make_shared<DeferredFactory>();
        deferred->key = "picker@test.picker";
        deferred->ns = "test";
        slot->factoryControls.push_back({"game_selector", {}, deferred});
        menu->children.push_back(std::move(slot));
    }
    BuildReport report;
    WarmFormFactories(*library, *root, report);
    EXPECT_FALSE(menu->children.front()->factoryControls.front().deferred->attempted);
    EXPECT_TRUE(menu->children.back()->factoryControls.front().deferred->compiled);
}
