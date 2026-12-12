#include "client/ui/HudData.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/SceneEmit.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace perlin::ui;
namespace json = perlin::json;

static bool PngSize(const std::string& path, int& w, int& h) {
    std::ifstream f(path, std::ios::binary);
    unsigned char b[24];
    if (!f.read(reinterpret_cast<char*>(b), 24))
        return false;
    w = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19];
    h = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23];
    return true;
}

static void Props(const Node& n, const std::string& name) {
    if (n.name == name)
        std::fprintf(stderr, "PROPS %s: %s\n", n.path.c_str(), n.props.Dump().c_str());
    for (auto& k : n.children)
        Props(*k, name);
}

static void Tree(const LNode& n, int depth, bool onlyVisible) {
    if (onlyVisible && !n.visible)
        return;
    std::fprintf(stderr, "%*s%s [%s]%s  abs=(%.1f,%.1f) %.1fx%.1f L%d%s\n", depth * 2, "", n.id.c_str(),
                 n.type.c_str(), n.visible ? "" : " HIDDEN", n.ax, n.ay, n.w, n.h, n.layer,
                 n.text.empty() ? "" : (" text=" + n.text).c_str());
    for (auto& k : n.kids)
        Tree(*k, depth + 1, onlyVisible);
}

static int BackdropSelfTest() {
    const auto check = [](bool ok, const char* message) {
        if (!ok) {
            std::cerr << "HUD backdrop: " << message << '\n';
            std::exit(1);
        }
    };
    HudState state;
    state.guiW = 427;
    state.guiH = 240;
    state.titleAlpha = 0.75f;
    HudData data(state);
    UiServices services;
    SceneEmitter emitter;
    RegisterHudRenderers(emitter, state, services);
    const auto render = [&](const char* renderer) {
        LNode node;
        node.type = "custom";
        node.p.Set("renderer", json::Value(std::string(renderer)));
        return emitter.Emit(node, state.guiW, state.guiH);
    };
    const auto backgrounds = [](const SceneDoc& doc) {
        std::vector<const SceneNode*> result;
        const auto visit = [&](auto&& self, const SceneNode& node) -> void {
            if (node.kind == SceneNode::Image && node.src == "mc:white")
                result.push_back(&node);
            for (const auto& child : node.children)
                self(self, child);
        };
        for (const auto& node : doc.scene.nodes)
            visit(visit, node);
        return result;
    };
    state.chatLines = {{"Hello", 0.5f, 0, {}}};
    state.chatBackgroundAlpha = 0.5f;
    auto scene = render("chat_renderer");
    auto rects = backgrounds(scene);
    check(rects.size() == 1 && std::abs(std::stof(rects.front()->alpha) - 0.25f) < 0.001f,
          "closed chat must retain a fading background");
    state.chatOpen = true;
    scene = render("chat_renderer");
    check(backgrounds(scene).size() >= 2, "open chat must retain the message and input backgrounds");
    state.chatOpen = false;
    state.chatBackgroundAlpha = 0.0f;
    check(backgrounds(render("chat_renderer")).empty(), "zero chat opacity must hide the background");
    state.debug = true;
    state.debugLeft = {"Perlin", "", "FPS"};
    state.debugRight = {"Renderer"};
    scene = render("debug_renderer");
    rects = backgrounds(scene);
    check(rects.size() == 3, "F3 needs one background per non-empty line");
    for (const auto* rect : rects)
        check(std::abs(std::stof(rect->alpha) - 144.0f / 255.0f) < 0.001f, "F3 opacity");
    state.javaSidebar = state.sidebarVisible = true;
    state.sidebarTitle = "Scoreboard";
    state.sidebar = {{"Kills", 2}, {"Deaths", 1}};
    scene = render("java_sidebar_renderer");
    check(backgrounds(scene).size() == 4, "Java scoreboard rows, title and separator need backgrounds");
    state.javaSidebar = false;
    check(backgrounds(render("java_sidebar_renderer")).empty(), "Bedrock must not draw a second sidebar");
    state.subtitles = {{"Footsteps", 0, 1.0f}};
    scene = render("subtitle_renderer");
    rects = backgrounds(scene);
    check(rects.size() == 1 && std::abs(std::stof(rects.front()->alpha) - 0.8f) < 0.001f,
          "sound captions must have a background");

    // Exercise JSON layout and emission as well as the name predicate.
    const auto layout = [&](const char* path, float expectedAlpha, bool show) {
        Node node;
        node.name = "title_background";
        node.path = path;
        node.type = "custom";
        node.props.Set("renderer", json::Value(std::string("gradient_renderer")));
        node.props.Set("alpha", json::Value(std::string("@hud.anim_title_background")));
        auto evaluated = EvaluateTree(node, data, services, state.guiW, state.guiH);
        check(evaluated && std::abs(evaluated->alpha - expectedAlpha) < 0.001f, "JSON HUD animation alpha");
        scene = emitter.Emit(*evaluated, state.guiW, state.guiH);
        check((!scene.scene.nodes.empty()) == show, "JSON HUD background visibility");
    };
    layout("hud/scoreboard/title_background", 1.0f, true);
    layout("hud/hud_title/title_background", 0.0f, false);
    std::cout << "HUD renderer and JSON background checks passed\n";
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--backdrop-selftest")
        return BackdropSelfTest();
    if (argc == 2 && std::string(argv[1]) == "--boss-selftest") {
        HudState state;
        HudData data(state);
        json::Value value;
        const auto initial = HudSignature(state);
        if (data.CollectionSize("boss_bars") != 0 || !data.Global("#boss_grid_dimension", value) ||
            value.array.size() != 2 || value.array[1].number != 0)
            return 1;
        state.bossBars.push_back({"native-title", 0.25f, 1, 0});
        if (data.CollectionSize("boss_bars") != 1 || HudSignature(state) == initial)
            return 1;
        if (!data.CollectionValue("boss_bars", 0, "#bossName", value) || value.string != "native-title")
            return 1;
        if (!data.CollectionValue("boss_bars", 0, "#progress_percentage", value) || value.number != 0.25)
            return 1;
        if (!data.CollectionValue("boss_bars", 1, "#bar_visible", value) || value.boolean)
            return 1;
        const auto beforeProgress = HudSignature(state);
        state.bossBars[0].progress = 0.75f;
        if (HudSignature(state) == beforeProgress)
            return 1;
        state.bossBars.clear();
        return HudSignature(state) == initial && data.CollectionSize("boss_bars") == 0 ? 0 : 1;
    }

    const std::string pack = argc > 1 ? argv[1] : "/tmp/pdata/Perlin/bedrock-samples/repo/resource_pack";
    const float W = argc > 2 ? std::atof(argv[2]) : 427, H = argc > 3 ? std::atof(argv[3]) : 240;
    UiLibrary lib;
    lib.SetRoots({pack + "/ui"});
    if (!lib.Scan()) {
        std::fprintf(stderr, "no ui files\n");
        return 1;
    }
    BuildReport report;
    auto tree = BuildTree(lib, "hud.hud_screen", EngineRootVariables(), report);
    if (!tree) {
        std::fprintf(stderr, "build failed\n");
        return 1;
    }
    std::fprintf(stderr, "nodes=%zu missing=%zu unresolved=%zu\n", report.nodes,
                 report.missingControls.size(), report.unresolvedVariables.size());
    for (auto& m : report.missingControls)
        std::fprintf(stderr, "  missing control: %s\n", m.c_str());
    for (auto& m : report.unresolvedVariables)
        std::fprintf(stderr, "  unresolved var: %s\n", m.c_str());

    if (const char* p = std::getenv("HUD_PROPS"))
        Props(*tree, p);
    HudState state;
    state.health = 20;
    state.food = 20;
    state.armor = 7;
    state.xpProgress = 0.55f;
    state.xpLevel = 12;
    for (int i = 0; i < 9; i++) {
        state.hotbar[i].name = i == 8 ? "" : "minecraft:stone";
        state.hotbar[i].count = i * 7;
    }
    state.selectedSlot = 2;
    if (const char* t = std::getenv("HUD_TITLE")) {
        state.title = t;
        state.subtitle = "sub";
        state.titleAlpha = 1;
        state.actionBar = "bar";
        state.actionBarAlpha = 1;
    }
    if (argc > 4)
        state.itemName = argv[4], state.itemNameAlpha = 1;
    HudData data(state);
    UiServices services;
    services.textWidth = [](const std::string& t, float s, FontKind font) {
        return font != FontKind::Bitmap ? TenFont::Instance(font).Width(t, s)
                                        : McFont::Instance().Width(t, s);
    };
    services.lineHeight = [](float s, FontKind font) {
        return font != FontKind::Bitmap ? TenFont::Instance(font).LineHeight(s) : McFont::kLineHeight * s;
    };
    services.textureSize = [&](const std::string& tex, int& w, int& h) {
        std::string p = pack + "/" + tex;
        if (p.size() < 4 || p.substr(p.size() - 4) != ".png")
            p += ".png";
        return PngSize(p, w, h);
    };
    services.localize = [](const std::string& k) {
        return k;
    };
    auto eval = EvaluateTree(*tree, data, services, W, H);
    if (std::getenv("HUD_TREE"))
        Tree(*eval, 0, std::atoi(std::getenv("HUD_TREE")) == 1);
    SceneEmitter emitter;
    RegisterHudRenderers(emitter, state, services);
    const std::string scene = DumpScene(emitter.Emit(*eval, W, H));
    std::fputs(scene.c_str(), stdout);
    for (auto& u : emitter.UnknownRenderers())
        std::fprintf(stderr, "  unknown renderer: %s\n", u.c_str());
    return 0;
}
