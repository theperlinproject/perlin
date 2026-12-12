#include "client/ui/SceneEmit.hpp"
#include "client/systems/text/McFont.hpp"
#include <iostream>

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
        if (!json::Value::Parse(input, v, error)) {
            std::cerr << error << '\n';
            std::abort();
        }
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
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "FAIL line " << __LINE__ << ": " #x "\n";                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
}
int main() {
    McFont::Instance().UseBuiltin();
    {
        SceneDoc cards;
        const std::vector<FormButton> rows{{.text = "24 party size\n+4 clan capacity"},
                                           {.text = "32 party size\n+5 clan capacity"}};
        for (const FormButton& row : rows) {
            SceneNode label;
            label.kind = SceneNode::Text;
            label.runs = ParseFormatLines(row.text, "");
            cards.scene.nodes.push_back(std::move(label));
        }
        CHECK(!FormRowsAreInformational(cards, rows));
        SceneNode close;
        close.id = "close";
        cards.scene.nodes.push_back(std::move(close));
        CHECK(FormRowsAreInformational(cards, rows));
        cards.scene.nodes[1].runs = ParseFormatLines("32 party size", "");
        CHECK(!FormRowsAreInformational(cards, rows));
    }
    Data data;
    AnimHost anim;
    UiServices svc;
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
    SceneEmitter emitter;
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
        CHECK(layout);
        auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        const auto buttons = CheckFormButtons(*layout, scene, anim);
        const auto text = CheckFormText(*layout, scene, anim, "Default");
        CHECK(buttonGate.Accept(buttons) && textGate.Accept(text));
        if (t < 0.05) {
            CHECK(buttons == FormContentState::Pending && text == FormContentState::Pending);
            CHECK(!SceneHasId(scene, "fb:", true) && !SceneHasText(scene, "Default"));
            CHECK(!buttonGate.validated && !textGate.validated && anim.animating);
        } else {
            CHECK(buttons == FormContentState::Present && text == FormContentState::Present);
            CHECK(buttonGate.validated && textGate.validated);
        }
    }
    // A subsequent authored visibility change must not replace a validated form.
    CHECK(buttonGate.Accept(FormContentState::Missing) && textGate.Accept(FormContentState::Missing));
    buttonGate = {};
    textGate = {};
    CHECK(!buttonGate.Accept(FormContentState::Missing) && !textGate.Accept(FormContentState::Missing));

    // Unrelated animated art must not conceal a genuinely broken form forever.
    anim = {};
    auto broken = Make("broken", "panel", "{}");
    auto transparent = Make("transparent", "panel", R"({"size":[120,60],"alpha":0,"propagate_alpha":true})");
    transparent->children.push_back(Button());
    broken->children.push_back(std::move(transparent));
    broken->children.push_back(Make("art", "image", R"({"size":[10,10],"anims":["@test.decor"]})"));
    auto layout = EvaluateTree(*broken, data, svc, 320, 180);
    auto scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    CHECK(anim.animating && CheckFormButtons(*layout, scene, anim) == FormContentState::Missing);
    CHECK(CheckFormText(*layout, scene, anim, "Default") == FormContentState::Missing);

    // A known screen entrance can create its controls later. The exception
    // expires at the authored duration even when no action was ever created.
    anim = {};
    auto wait = Make("wait", "panel", R"({"anims":["@test.enter"]})");
    layout = EvaluateTree(*wait, data, svc, 320, 180);
    scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    CHECK(CheckFormButtons(*layout, scene, anim) == FormContentState::Pending);
    anim.now = 0.21;
    layout = EvaluateTree(*wait, data, svc, 320, 180);
    scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
    CHECK(CheckFormButtons(*layout, scene, anim) == FormContentState::Missing);

    // An explicit wait and a finite fade leading into a decorative loop are
    // both valid entrances, unlike an unrelated looping animation.
    for (const char* props : {R"({"alpha":0,"propagate_alpha":true,"anims":["@test.wait"]})",
                              R"({"alpha":0,"propagate_alpha":true,"anims":["@test.fade_then_loop"]})"}) {
        anim = {};
        auto start = Make("start", "panel", props);
        start->children.push_back(Button());
        layout = EvaluateTree(*start, data, svc, 320, 180);
        scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        CHECK(CheckFormButtons(*layout, scene, anim) == FormContentState::Pending);
        anim.now = 0.20;
        layout = EvaluateTree(*start, data, svc, 320, 180);
        scene = emitter.Emit(*layout, 320, 180, EmitLayout::Screen);
        CHECK(CheckFormButtons(*layout, scene, anim) == FormContentState::Present);
    }
    std::cout << "form entrance, retained validation, missing forms and decorative-loop regressions passed\n";
}
