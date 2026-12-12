#include "client/ui/UiLayout.hpp"
#include "client/ui/UiExpr.hpp"
#include "client/ui/TenFont.hpp"
#include <cmath>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <chrono>
using namespace perlin;
using namespace perlin::ui;
// Layout-only test: simulate availability and font metrics without loading game assets.
namespace perlin::ui {
    bool IsTenFontType(const std::string&) {
        return false;
    }
    TenFont& TenFont::Instance(FontKind) {
        static TenFont font;
        return font;
    }
    void TenFont::EnsureLoaded() {}
    static bool mockFontsAvailable = false;
    FontKind TenFont::Resolve(FontKind kind) {
        return mockFontsAvailable ? kind : FontKind::Bitmap;
    }
    uint32_t TenFont::Revision() {
        return 0;
    }
}
class Data : public UiData {
public:
    double live = 10;
    bool shown = true;
    std::string title;
    bool Global(const std::string& name, json::Value& out) const override {
        if (name == "#live") {
            out = json::Value(live);
            return true;
        }
        if (name == "#shown") {
            out = json::Value(shown);
            return true;
        }
        return false;
    }
    int CollectionSize(const std::string& name) const override {
        return name == "rows" ? 3 : 0;
    }
    bool CollectionValue(const std::string& name, int row, const std::string& binding,
                         json::Value& out) const override {
        if (name != "rows" || row < 0 || row >= 3 || binding != "#image")
            return false;
        out = json::Value("texture_" + std::to_string(row));
        return true;
    }
    std::vector<FactoryItem> Factory(const std::string& name) const override {
        if (name == "titles")
            return {{"title", {{"$title_text", json::Value(title)}}}};
        if (name != "rows")
            return {};
        return {{"button", {}, "rows", 0}, {"button", {}, "rows", 1}, {"button", {}, "rows", 2}};
    }
};
static std::unique_ptr<Node> Make(const char* id, const char* type, const char* props) {
    auto n = std::make_unique<Node>();
    n->name = id;
    n->path = id;
    n->type = type;
    std::string error;
    if (!json::Value::Parse(props, n->props, error))
        std::abort();
    return n;
}
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            std::cerr << "failed at line " << __LINE__ << ": " #expr "\n";                                   \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
static bool eq(float a, float b) {
    return std::abs(a - b) < 0.001f;
}
int main() {
    Data data;
    UiServices svc;
    {
        UiServices fontServices;
        fontServices.textWidth = [](const std::string& text, float scale, FontKind font) {
            return static_cast<float>(text.size()) * (5 + static_cast<int>(font)) * scale;
        };
        fontServices.lineHeight = [](float scale, FontKind font) {
            return (9 + static_cast<int>(font)) * scale;
        };
        auto root = Make("font_test", "screen", R"({"size":[200,100]})");
        root->children.push_back(Make("ten", "label", R"({"text":"same","font_type":"MinecraftTen"})"));
        root->children.push_back(Make("seven", "label", R"({"text":"same","font_type":"minecraft_seven"})"));
        root->children.push_back(
            Make("five", "label", R"({"text":"same","font_type":"MinecraftFive-Regular"})"));
        mockFontsAvailable = true;
        auto withFonts = EvaluateTree(*root, data, fontServices, 200, 100);
        CHECK(withFonts->kids.size() == 3);
        for (int i = 0; i < 3; ++i) {
            CHECK(eq(withFonts->kids[i]->textWidth, 24 + 4 * i));
            CHECK(eq(withFonts->kids[i]->h, 10 + i));
        }
        mockFontsAvailable = false;
        auto withoutFonts = EvaluateTree(*root, data, fontServices, 200, 100);
        for (const auto& kid : withoutFonts->kids) {
            CHECK(eq(kid->textWidth, 20));
            CHECK(eq(kid->h, 9));
        }
    }
    auto cards = Make("cards", "stack_panel", R"({"size":["100%c","100%c"],"orientation":"horizontal"})");
    cards->children.push_back(Make("one", "panel", R"({"size":[31,14]})"));
    cards->children.push_back(Make("two", "panel", R"({"size":[25,12]})"));
    cards->children.push_back(Make("three", "panel", R"({"size":[18,16]})"));
    auto outer = Make("outer", "screen", R"({"size":[200,100]})");
    outer->children.push_back(std::move(cards));
    const auto layout = EvaluateTree(*outer, data, svc, 200, 100);
    CHECK(layout->kids.size() == 1 && eq(layout->kids[0]->w, 74) && eq(layout->kids[0]->h, 16));
    auto root = Make("root", "screen", R"({"size":[50,50]})");
    root->children.push_back(Make(
        "cross", "panel",
        R"({"size":["200%y + 5px",40],"anchor_from":"top_left","anchor_to":"top_left","offset":["50%x","-25%y"]})"));
    root->children.push_back(
        Make("other", "panel",
             R"({"size":["25%","50%x"],"anchor_from":"bottom_right","anchor_to":"bottom_right"})"));
    root->children.push_back(Make("default", "panel", R"({"size":["default","default"]})"));
    auto stack =
        Make("stack", "stack_panel", R"({"size":[100,100],"anchor_from":"top_left","anchor_to":"top_left"})");
    stack->children.push_back(Make("fixed", "panel", R"({"size":[20,20],"offset":[3,4]})"));
    stack->children.push_back(Make("fill1", "panel", R"({"size":[20,"fill"]})"));
    stack->children.push_back(Make("fill2", "panel", R"({"size":[20,"fill"]})"));
    root->children.push_back(std::move(stack));
    auto grid = Make(
        "grid", "grid",
        R"({"size":["100%c","100%c"],"grid_dimensions":[3,2],"anchor_from":"top_left","anchor_to":"top_left"})");
    grid->children.push_back(Make("cell", "panel", R"({"size":[10,20],"grid_position":[1,2]})"));
    root->children.push_back(std::move(grid));
    auto vertical = Make(
        "vertical", "grid",
        R"({"size":["100%c","100%c"],"grid_dimensions":[2,2],"grid_fill_direction":"vertical","anchor_from":"top_left","anchor_to":"top_left"})");
    for (int i = 0; i < 4; ++i)
        vertical->children.push_back(Make("cell", "panel", R"({"size":[10,20]})"));
    root->children.push_back(std::move(vertical));
    auto n = EvaluateTree(*root, data, svc, 320, 180);
    CHECK(n && n->kids.size() == 6);
    const auto& cross = *n->kids[0];
    CHECK(eq(cross.w, 85) && eq(cross.h, 40) && eq(cross.x, 42.5f) && eq(cross.y, -10));
    const auto& other = *n->kids[1];
    CHECK(eq(other.w, 80) && eq(other.h, 40) && eq(other.x, 240) && eq(other.y, 140));
    CHECK(eq(n->kids[2]->w, 320) && eq(n->kids[2]->h, 180));
    const auto& s = *n->kids[3];
    CHECK(eq(s.kids[0]->x, 3) && eq(s.kids[0]->y, 4));
    CHECK(eq(s.kids[1]->h, 40) && eq(s.kids[1]->y, 20));
    CHECK(eq(s.kids[2]->h, 40) && eq(s.kids[2]->y, 60));
    const auto& g = *n->kids[4];
    CHECK(eq(g.w, 30) && eq(g.h, 40) && eq(g.kids[0]->x, 20) && eq(g.kids[0]->y, 20));
    const auto& v = *n->kids[5];
    CHECK(eq(v.kids[1]->x, 0) && eq(v.kids[1]->y, 20) && eq(v.kids[2]->x, 10) && eq(v.kids[2]->y, 0));
    auto constraint = Make("constraint", "panel", R"({"size":[80,50],"max_size":[0,20]})");
    auto constraints = Make("constraints", "screen", "{}");
    constraints->children.push_back(std::move(constraint));
    auto sized = EvaluateTree(*constraints, data, svc, 320, 180);
    CHECK(eq(sized->kids[0]->w, 80) && eq(sized->kids[0]->h, 20));
    auto dependent = Make("dependent", "screen", "{}");
    dependent->children.push_back(Make("square", "panel", R"({"size":["100%","100%x"],"max_size":[100,0]})"));
    dependent->children.push_back(Make("inverse", "panel", R"({"size":["200%y",80],"max_size":[0,30]})"));
    auto dependentTree = EvaluateTree(*dependent, data, svc, 320, 180);
    CHECK(eq(dependentTree->kids[0]->w, 100) && eq(dependentTree->kids[0]->h, 100));
    CHECK(eq(dependentTree->kids[1]->w, 60) && eq(dependentTree->kids[1]->h, 30));
    auto remaining = Make("remaining", "screen", "{}");
    auto siblings = Make("siblings", "stack_panel", R"({"size":[100,100],"orientation":"vertical"})");
    siblings->children.push_back(Make("fixed", "panel", R"({"size":[20,20]})"));
    siblings->children.push_back(Make("same", "panel", R"({"size":[20,"100%sm"]})"));
    siblings->children.push_back(Make("fill", "panel", R"({"size":[20,"fill"]})"));
    remaining->children.push_back(std::move(siblings));
    auto priority = Make("priority", "stack_panel", R"({"size":[100,40],"use_priority":true})");
    priority->children.push_back(Make("first", "panel", R"({"size":[20,30],"priority":1})"));
    priority->children.push_back(Make("second", "panel", R"({"size":[20,30],"priority":2})"));
    remaining->children.push_back(std::move(priority));
    auto rem = EvaluateTree(*remaining, data, svc, 320, 180);
    CHECK(eq(rem->kids[0]->kids[1]->h, 20) && eq(rem->kids[0]->kids[2]->h, 60));
    CHECK(rem->kids[1]->kids[0]->visible && !rem->kids[1]->kids[1]->visible);
    auto ignored = Make("ignored", "panel", "{}");
    json::Value ignoredBinding;
    std::string ignoredError;
    CHECK(json::Value::Parse(
        R"UI({"ignored":"(not #shown)","binding_name":"#live","binding_name_override":"#number"})UI",
        ignoredBinding, ignoredError));
    ignored->bindings.push_back(ignoredBinding);
    auto ignoredTree = EvaluateTree(*ignored, data, svc, 320, 180);
    CHECK(ignoredTree->bag.Find("#number") && ignoredTree->bag.Find("#number")->NumberOr(0) == 10);
    data.shown = false;
    ignoredTree = EvaluateTree(*ignored, data, svc, 320, 180);
    CHECK(!ignoredTree->bag.Find("#number"));
    data.shown = true;
    // Title payload is not available when a deferred template is compiled.
    // A single cached template must instantiate only the active native title route,
    // including conditional properties and nested ignored controls.
    {
        namespace fs = std::filesystem;
        const auto dir = fs::temp_directory_path() /
                         ("perlin-ui-title-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        std::ofstream(dir / "routes.json") << R"UI({"namespace":"routes",
            "root":{"type":"panel","factory":{"name":"titles","control_ids":{"title":"routes.content"}}},
            "content":{"type":"panel","controls":[
                {"queue":{"type":"label","ignored":"(($title_text - 'show_top') = $title_text)",
                    "variables":[{"requires":"(($title_text - 'show_top') != $title_text)","$caption":"queue"}],"text":"$caption"}},
                {"boxing":{"type":"label","ignored":"(($title_text - '&boxing') = $title_text)","text":"boxing"}},
                {"normal":{"type":"label","ignored":"(($title_text - 'show_top') != $title_text or ($title_text - '&boxing') != $title_text)","text":"$title_text"}}
            ]}})UI";
        UiLibrary lib;
        lib.SetRoots({dir.string()});
        CHECK(lib.Scan());
        BuildReport report;
        auto screen = BuildTree(lib, "routes.root", {}, report, true);
        CHECK(screen);
        UiServices runtime = svc;
        runtime.factoryTemplate = [&](DeferredFactory& f) {
            return CompileFactory(lib, f, report);
        };
        for (const auto& [payload, expected] : std::vector<std::pair<std::string, std::string>>{
                 {"Searching for SkyWars show_top", "queue"},
                 {"&boxingw~d", "boxing"},
                 {"Normal title with an apostrophe's text", "normal"},
                 {"Game found!show_top", "queue"}}) {
            data.title = payload;
            auto frame = EvaluateTree(*screen, data, runtime, 320, 180);
            CHECK(frame && frame->kids.size() == 1 && frame->kids[0]->kids.size() == 1);
            const auto& route = *frame->kids[0]->kids[0];
            CHECK(route.id == expected);
            CHECK(route.text == (expected == "normal" ? payload : expected));
        }
        fs::remove_all(dir);
    }
    // A single lazy factory wrapper contains explicitly indexed children. All
    // three must read different rows, with source-control names scoped to each card.
    auto lazy = Make("lazy", "panel", R"({"factory":{"name":"rows","max_children_size":1}})");
    auto wrapper = Make("wrapper", "panel", "{}");
    for (int i = 0; i < 3; ++i) {
        const auto props =
            std::string("{\"collection_name\":\"rows\",\"collection_index\":") + std::to_string(i) + "}";
        auto card = Make("card", "panel", props.c_str());
        auto source = Make("source", "panel", "{}");
        json::Value bind;
        std::string error;
        CHECK(json::Value::Parse(
            R"({"binding_type":"collection","binding_collection_name":"rows","binding_name":"#image"})", bind,
            error));
        source->bindings.push_back(bind);
        card->children.push_back(std::move(source));
        auto image = Make("icon", "image", R"({"size":[10,10]})");
        CHECK(json::Value::Parse(
            R"({"binding_type":"view","source_control_name":"source","resolve_sibling_scope":true,"source_property_name":"#image","target_property_name":"#texture"})",
            bind, error));
        image->bindings.push_back(bind);
        card->children.push_back(std::move(image));
        wrapper->children.push_back(std::move(card));
    }
    lazy->factoryControls.emplace_back("button", std::move(wrapper));
    auto evaluated = EvaluateTree(*lazy, data, svc, 320, 180);
    CHECK(evaluated && evaluated->kids.size() == 1 && evaluated->kids[0]->kids.size() == 3);
    for (int i = 0; i < 3; ++i) {
        const auto& icon = *evaluated->kids[0]->kids[i]->kids[1];
        CHECK(icon.index == i && icon.Str("texture") == "texture_" + std::to_string(i));
    }
    // Native scroll_view field names and thumb extent follow the visible/content ratio.
    auto scrollRoot = Make(
        "scroll", "scroll_view",
        R"({"scroll_view_port":"vp","scroll_content":"rows","scrollbar_track":"rail","scrollbar_box":"thumb"})");
    auto vp = Make("vp", "panel", R"({"size":[80,100],"anchor_from":"top_left","anchor_to":"top_left"})");
    vp->children.push_back(
        Make("rows", "panel", R"({"size":[80,250],"anchor_from":"top_left","anchor_to":"top_left"})"));
    scrollRoot->children.push_back(std::move(vp));
    scrollRoot->children.push_back(
        Make("rail", "scroll_track",
             R"({"size":[10,100],"anchor_from":"top_left","anchor_to":"top_left","offset":[90,0]})"));
    auto thumbNode =
        Make("thumb", "scrollbar_box",
             R"({"size":[10,100],"anchor_from":"top_left","anchor_to":"top_left","offset":[90,0]})");
    thumbNode->children.push_back(Make("art", "image", R"({"size":["100%","100% - 2px"]})"));
    scrollRoot->children.push_back(std::move(thumbNode));
    svc.scrollOffset = 75;
    auto scrolled = EvaluateTree(*scrollRoot, data, svc, 100, 100);
    CHECK(eq(scrolled->kids[2]->h, 40) && eq(scrolled->kids[2]->ay, 30) &&
          eq(scrolled->kids[2]->scrollMax, 150));
    CHECK(eq(scrolled->kids[2]->kids[0]->h, 38));
    svc.scrollOffset = 999;
    scrolled = EvaluateTree(*scrollRoot, data, svc, 100, 100);
    CHECK(eq(scrolled->kids[2]->ay, 60));
    svc.scrollOffset = 0;
    // Real Aseprite metadata uses nonuniform durations and nonzero atlas offsets.
    json::Value sheet;
    std::string error;
    CHECK(json::Value::Parse(
        R"({"frames":[{"frame":{"x":0,"y":32,"w":16,"h":16},"duration":300},{"frame":{"x":16,"y":32,"w":16,"h":16},"duration":70},{"frame":{"x":32,"y":32,"w":16,"h":16},"duration":130}]})",
        sheet, error));
    auto meta = ParseTextureSidecar(sheet);
    CHECK(meta.animation && meta.animation->frames.size() == 3);
    CHECK(meta.animation->Sample(0.0)->y == 32 && meta.animation->Sample(0.31)->x == 16);
    CHECK(meta.animation->Sample(0.38)->x == 32 && meta.animation->Sample(0.51)->x == 0);
    CHECK(meta.animation->Sample(1.0, false)->x == 32);
    auto animImage = Make("image", "image", R"({"texture":"atlas","uv":"@frames","uv_size":[16,16]})");
    AnimHost host;
    svc.anim = &host;
    svc.textureAnimation = [&](const std::string&) {
        return meta.animation;
    };
    svc.animDef = [](const std::string&, const std::string&) {
        json::Value v;
        std::string e;
        json::Value::Parse(R"({"anim_type":"aseprite_flip_book"})", v, e);
        return v;
    };
    auto frame0 = EvaluateTree(*animImage, data, svc, 320, 180);
    CHECK(frame0->Get("uv") && frame0->Get("uv")->IsArray() && frame0->Get("uv")->array[1].NumberOr(0) == 32);
    host.now = .31;
    auto frame1 = EvaluateTree(*animImage, data, svc, 320, 180);
    CHECK(frame1->Get("uv")->array[0].NumberOr(0) == 16 && host.animating);
    host = AnimHost{};
    svc.animDef = [](const std::string&, const std::string&) {
        json::Value v;
        std::string e;
        json::Value::Parse(
            R"({"anim_type":"flip_book","initial_uv":[0,0],"frame_step":16,"frame_count":4,"fps":10,"looping":false})",
            v, e);
        return v;
    };
    frame0 = EvaluateTree(*animImage, data, svc, 320, 180);
    host.now = .21;
    frame1 = EvaluateTree(*animImage, data, svc, 320, 180);
    CHECK(frame1->Get("uv")->array[0].NumberOr(0) == 32 && host.animating);
    host.now = 1;
    frame1 = EvaluateTree(*animImage, data, svc, 320, 180);
    CHECK(frame1->Get("uv")->array[0].NumberOr(0) == 48);
    // Forward references must resolve without changing draw order.
    auto forward = Make("forward", "screen", "{}");
    auto consumer = Make("consumer", "panel", "{}");
    json::Value binding;
    CHECK(json::Value::Parse(
        R"({"binding_type":"view","source_control_name":"producer","resolve_sibling_scope":true,"source_property_name":"#foo","target_property_name":"#value"})",
        binding, error));
    consumer->bindings.push_back(binding);
    forward->children.push_back(std::move(consumer));
    forward->children.push_back(Make("producer", "panel", R"({"property_bag":{"#foo":42}})"));
    auto result = EvaluateTree(*forward, data, svc, 320, 180);
    CHECK(result->kids[0]->id == "consumer" && result->kids[0]->bag.Find("#value") &&
          result->kids[0]->bag.Find("#value")->NumberOr(0) == 42);
    // A missing source must not expose raw server title-routing labels.
    auto hiddenRoute = Make("route_root", "screen", "{}");
    auto raw = Make("raw_title", "label", R"({"text":"Dku2V9T1KHXdR"})");
    json::Value routeVisible;
    CHECK(json::Value::Parse(
        R"({"binding_type":"view","source_control_name":"route_gate","resolve_sibling_scope":true,"source_property_name":"#allow","target_property_name":"#visible"})",
        routeVisible, error));
    raw->bindings.push_back(routeVisible);
    hiddenRoute->children.push_back(std::move(raw));
    auto hiddenFrame = EvaluateTree(*hiddenRoute, data, svc, 320, 180);
    CHECK(hiddenFrame->kids.size() == 1 && !hiddenFrame->kids[0]->visible);
    hiddenRoute->children.push_back(Make("route_gate", "panel", R"({"property_bag":{"#allow":true}})"));
    hiddenFrame = EvaluateTree(*hiddenRoute, data, svc, 320, 180);
    CHECK(hiddenFrame->kids[0]->visible);
    // Sibling scope may reach a nested source in a neighboring container.
    auto scoped = Make("scoped", "screen", "{}");
    auto counts = Make("counts", "panel", "{}");
    counts->children.push_back(Make("producer", "panel", R"({"property_bag":{"#foo":43}})"));
    scoped->children.push_back(std::move(counts));
    auto nestedConsumer = Make("consumer", "panel", "{}");
    nestedConsumer->bindings.push_back(binding);
    scoped->children.push_back(std::move(nestedConsumer));
    result = EvaluateTree(*scoped, data, svc, 320, 180);
    CHECK(result->kids[1]->bag.Find("#value") && result->kids[1]->bag.Find("#value")->NumberOr(0) == 43);
    // Conditional bindings maintain state per control instance.
    auto conditions = Make("conditions", "screen", R"({"enabled":false})");
    auto cond = Make("cond", "panel", R"({"visible":"#visible"})");
    for (
        const char* spec :
        {R"({"binding_name":"#shown","binding_name_override":"#visible"})",
         R"({"binding_name":"#live","binding_name_override":"#once","binding_condition":"once"})",
         R"({"binding_name":"#live","binding_name_override":"#active","binding_condition":"always_when_visible"})",
         R"({"binding_name":"#live","binding_name_override":"#enter","binding_condition":"visible"})",
         R"({"binding_name":"#live","binding_name_override":"#change","binding_condition":"visibility_changed"})",
         R"({"binding_name":"#live","binding_name_override":"#never","binding_condition":"none"})"}) {
        CHECK(json::Value::Parse(spec, binding, error));
        cond->bindings.push_back(binding);
    }
    conditions->children.push_back(std::move(cond));
    host = AnimHost{};
    auto read = [&](const char* key) {
        return result->kids[0]->bag.Find(key)->NumberOr(-1);
    };
    result = EvaluateTree(*conditions, data, svc, 320, 180);
    CHECK(!result->kids[0]->enabled && read("#once") == 10 && read("#active") == 10 && read("#enter") == 10 &&
          !result->kids[0]->bag.Find("#never"));
    data.live = 20;
    result = EvaluateTree(*conditions, data, svc, 320, 180);
    CHECK(read("#once") == 10 && read("#active") == 20 && read("#enter") == 10 && read("#change") == 10);
    data.shown = false;
    data.live = 30;
    result = EvaluateTree(*conditions, data, svc, 320, 180);
    CHECK(!result->kids[0]->visible && read("#active") == 20 && read("#change") == 30);
    data.shown = true;
    data.live = 40;
    result = EvaluateTree(*conditions, data, svc, 320, 180);
    CHECK(read("#enter") == 40 && read("#once") == 10 && read("#change") == 40);
    // Entry event and explicit play/reset are independent of frame rate.
    auto gated = Make(
        "gated", "screen",
        R"({"anims":[{"anim_type":"alpha","from":0,"to":1,"duration":1,"play_event":"screen.entrance_push","end_event":"entered","reset_event":"again"}]})");
    host = AnimHost{};
    result = EvaluateTree(*gated, data, svc, 320, 180);
    CHECK(eq(result->alpha, 0));
    host.now = .5;
    result = EvaluateTree(*gated, data, svc, 320, 180);
    CHECK(eq(result->alpha, .5));
    host.now = 1;
    result = EvaluateTree(*gated, data, svc, 320, 180);
    CHECK(eq(result->alpha, 1) && host.events.contains("entered"));
    host.Fire("again");
    host.Fire("screen.entrance_push");
    result = EvaluateTree(*gated, data, svc, 320, 180);
    CHECK(eq(result->alpha, 0));
    // Exit must supersede the completed entrance even when declared first.
    auto transition = Make(
        "transition", "screen",
        R"({"anims":[{"anim_type":"alpha","from":1,"to":0,"duration":0.2,"play_event":"screen.exit_pop"},{"anim_type":"alpha","from":0,"to":1,"duration":0.2,"play_event":"screen.entrance_push"}]})");
    host = AnimHost{};
    result = EvaluateTree(*transition, data, svc, 320, 180);
    CHECK(eq(result->alpha, 0));
    host.now = .3;
    result = EvaluateTree(*transition, data, svc, 320, 180);
    CHECK(eq(result->alpha, 1));
    host.Fire("screen.exit_pop");
    result = EvaluateTree(*transition, data, svc, 320, 180);
    CHECK(host.TransitionActive("screen.exit_pop"));
    host.now = .4;
    result = EvaluateTree(*transition, data, svc, 320, 180);
    CHECK(eq(result->alpha, .5));
    host.now = .6;
    result = EvaluateTree(*transition, data, svc, 320, 180);
    CHECK(eq(result->alpha, 0) && !host.TransitionActive("screen.exit_pop"));
    // A propagated window fade survives intermediate layout-only panels.
    auto fadeRoot = Make("fade", "screen", R"({"alpha":0.5,"propagate_alpha":true})");
    auto branch = Make("branch", "panel", R"({"alpha":0.4})");
    auto branchChild = Make("child", "panel", R"({"alpha":0.5,"propagate_alpha":true})");
    branchChild->children.push_back(Make("ink", "label", R"({"text":"test"})"));
    branch->children.push_back(std::move(branchChild));
    fadeRoot->children.push_back(std::move(branch));
    host = AnimHost{};
    result = EvaluateTree(*fadeRoot, data, svc, 320, 180);
    CHECK(eq(result->kids[0]->alpha, .2f));
    CHECK(eq(result->kids[0]->kids[0]->alpha, .25f));
    CHECK(eq(result->kids[0]->kids[0]->kids[0]->alpha, .25f));
    // Match the authored hold (180ms) + tail (50ms), not a two-second timeout.
    auto hold = Make(
        "hold", "screen",
        R"({"anims":[{"anim_type":"alpha","from":1,"to":1,"duration":0.18,"play_event":"screen.exit_pop","next":{"anim_type":"alpha","from":1,"to":0,"duration":0.05,"end_event":"screen.exit_end"}}],"propagate_alpha":true})");
    auto content = Make(
        "content", "panel",
        R"({"anims":[{"anim_type":"alpha","from":1,"to":0,"duration":0.18,"play_event":"screen.exit_pop"}],"propagate_alpha":true})");
    auto nesting = Make("nested", "panel", "{}");
    nesting->children.push_back(Make("card", "image", R"({"texture":"card"})"));
    content->children.push_back(std::move(nesting));
    hold->children.push_back(std::move(content));
    host = AnimHost{};
    result = EvaluateTree(*hold, data, svc, 320, 180);
    host.now = 1;
    host.Fire("screen.exit_pop");
    result = EvaluateTree(*hold, data, svc, 320, 180);
    CHECK(eq(host.TransitionRemaining("screen.exit_pop"), .23));
    host.now = 1.09;
    result = EvaluateTree(*hold, data, svc, 320, 180);
    CHECK(eq(result->kids[0]->kids[0]->kids[0]->alpha, .5));
    host.now = 1.181;
    result = EvaluateTree(*hold, data, svc, 320, 180);
    CHECK(eq(result->kids[0]->kids[0]->kids[0]->alpha, 0));
    CHECK(host.TransitionActive("screen.exit_pop"));
    host.now = 1.231;
    result = EvaluateTree(*hold, data, svc, 320, 180);
    CHECK(!host.TransitionActive("screen.exit_pop") && host.events.contains("screen.exit_end"));
    // Unanimated and invisible forms cannot create a ghost layer.
    auto quiet = Make("quiet", "screen", "{}");
    quiet->children.push_back(Make(
        "invisible", "panel",
        R"({"visible":false,"anims":[{"anim_type":"alpha","from":1,"to":0,"duration":10,"play_event":"screen.exit_pop"}]})"));
    host = AnimHost{};
    result = EvaluateTree(*quiet, data, svc, 320, 180);
    host.Fire("screen.exit_pop");
    result = EvaluateTree(*quiet, data, svc, 320, 180);
    CHECK(!host.TransitionActive("screen.exit_pop"));
    std::vector<json::Value> chatRules;
    CHECK(json::Value::Parse(
        R"json({"binding_type":"view","source_property_name":"(('%.6s' * #text) = 'swhud.')","target_property_name":"#is_card"})json",
        binding, error));
    chatRules.push_back(binding);
    CHECK(json::Value::Parse(
        R"json({"binding_type":"view","source_property_name":"(not #is_card)","target_property_name":"#visible"})json",
        binding, error));
    chatRules.push_back(binding);
    auto rules = ChatVisibilityRules(chatRules);
    CHECK(!ChatMessageVisible(rules, "swhud.f.example") && ChatMessageVisible(rules, "ordinary chat"));
    std::cout << "Entrance/exit transition and chat routing regressions passed\n";
    std::cout
        << "Forward references, binding conditions, inherited enabled state and animation events passed\n";
    std::cout
        << "Factory cap, explicit index, sibling bindings, Aseprite frames and flipbook duration passed\n";
    std::cout << "JSON UI viewport, own-axis sizing, anchors, offsets, fill and grid regressions passed\n";
}
