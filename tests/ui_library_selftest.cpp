#include "client/ui/JsonUi.hpp"
#include <chrono>
#include <future>
#include <cstdlib>
#include "client/systems/text/FormatColors.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include "client/systems/resources/OverlayStack.hpp"
#include "client/systems/sprites/UiImagePath.hpp"

using namespace perlin::ui;
namespace fs = std::filesystem;
int main() {
    const auto dir =
        fs::temp_directory_path() /
        ("perlin-ui-library-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir / "base");
    fs::create_directories(dir / "pack");
    // Background building must not publish global color overrides before commit.
    std::ofstream(dir / "base/_global_variables.json") << R"({"$a_color_format":[1,0,0]})";
    SetFormatColorOverrides({{'a', 0x112233u}});
    auto candidate = std::async(std::launch::async, [dir] {
        auto lib = std::make_unique<UiLibrary>();
        lib->DeferFormatColors();
        lib->SetRoots({(dir / "base").string()});
        lib->Scan();
        lib->GlobalVariables();
        return lib;
    });
    auto prepared = candidate.get();
    uint32_t rgb = 0;
    if (!FormatColorOverride('a', rgb) || rgb != 0x112233u)
        std::abort();
    prepared->PublishFormatColors();
    if (!FormatColorOverride('a', rgb) || rgb != 0xff0000u)
        std::abort();
    std::ofstream(dir / "base/hud_screen.json")
        << R"({"namespace":"hud","hud_screen":{"type":"panel","size":[100,100],"controls":[{"sidebar":{"type":"label","text":"original"}}]}})";

    std::ofstream(dir / "pack/hud_screen.json")
        << R"({"root_panel/sidebar":{"ignored":true},"hud_screen":{"marker":"pack-loaded"}})";
    std::ofstream(dir / "pack/late.json")
        << "{\"padding\":\"" << std::string(5000, 'x')
        << R"(","namespace":"late","screen":{"type":"label","text":"late-loaded"}})";
    UiLibrary library;
    library.SetRoots({(dir / "pack").string(), (dir / "base").string()});
    BuildReport report;
    const bool scanned = library.Scan();
    auto tree = BuildTree(library, "hud.hud_screen", {}, report);
    const perlin::json::Value* marker = tree ? tree->props.Find("marker") : nullptr;
    const auto* nested = library.Nested("hud");
    const bool ok = scanned && tree && marker && marker->StringOr("") == "pack-loaded" &&
                    tree->type == "panel" && tree->children.size() == 1 && nested &&
                    nested->count("root_panel") && library.Has("late") && library.DefinedBefore("hud", 1) &&
                    report.missingControls.empty();
    fs::create_directories(dir / "defaults");
    std::ofstream(dir / "base/title.json")
        << R"({"namespace":"hud","hud_title_text":{"type":"panel","marker":"native"}})";
    std::ofstream(dir / "defaults/_perlin_java.json")
        << R"({"namespace":"hud","hud_title_text":{"marker":"java"}})";
    UiLibrary packHud;
    packHud.SetRoots({(dir / "pack").string(), (dir / "defaults").string(), (dir / "base").string()});
    if (!packHud.Scan())
        std::abort();
    packHud.PreservePackHud(true);
    const auto* native = packHud.Find("hud", "hud_title_text");
    if (!native || native->json->Find("marker")->StringOr("") != "native")
        std::abort();
    UiLibrary javaHud;
    javaHud.SetRoots({(dir / "defaults").string(), (dir / "base").string()});
    if (!javaHud.Scan())
        std::abort();
    const auto* java = javaHud.Find("hud", "hud_title_text");
    if (!java || java->json->Find("marker")->StringOr("") != "java")
        std::abort();
    std::ofstream(dir / "pack/factory.json")
        << R"({"namespace":"factory","screen":{"type":"panel","$local":"scoped","factory":{"name":"rows","control_ids":{"a":"cell@factory.cell","b":"cell@factory.cell","unused":"factory.unused"}}},"cell":{"type":"label","text":"$local"},"unused":{"type":"panel","controls":[{"missing@factory.missing":{}}]}})";
    UiLibrary lib2;
    lib2.SetRoots({(dir / "pack").string()});
    lib2.Scan();
    BuildReport lazyReport;
    auto lazy = BuildTree(lib2, "factory.screen", {}, lazyReport, true);
    bool deferredOk = lazy && lazyReport.nodes == 1 && lazy->factoryControls.size() == 3;
    if (deferredOk) {
        auto& a = lazy->factoryControls[0];
        auto& b = lazy->factoryControls[1];
        auto& unused = lazy->factoryControls[2];
        deferredOk = a.deferred && a.deferred == b.deferred && unused.deferred && !unused.deferred->attempted;
        if (deferredOk) {
            auto first = CompileFactory(lib2, *a.deferred, lazyReport);
            auto again = CompileFactory(lib2, *b.deferred, lazyReport);
            deferredOk = first && first == again && first->props.Find("text") &&
                         first->props.Find("text")->StringOr("") == "scoped" && lazyReport.nodes == 2 &&
                         lazyReport.missingControls.empty() && !unused.deferred->attempted;
        }
    }
    const bool stackOk = perlin::CanAppendOverlayStack({}, {"a", "b"}) &&
                         perlin::CanAppendOverlayStack({"a", "b"}, {"a", "b", "c"}) &&
                         !perlin::CanAppendOverlayStack({"a", "b"}, {"x", "y"}) &&
                         !perlin::CanAppendOverlayStack({"a", "b"}, {"b", "a"}) &&
                         !perlin::CanAppendOverlayStack({"a", "b"}, {"a"});
    const auto images = UiImageCandidates("textures/ui/icon");
    const auto flatTexture = [](std::string_view name) {
        const char* path = FlatBlockItemTexture(name);
        return std::string_view(path ? path : "");
    };
    const bool imageOk =
        images == std::vector<std::string>{"textures/ui/icon.png", "textures/ui/icon.tga",
                                           "textures/ui/icon.jpg", "textures/ui/icon.jpeg"} &&
        UiImageCandidates("textures/ui/Icon.JPG") ==
            std::vector<std::string>{"textures/ui/Icon.JPG", "textures/ui/icon.jpg"} &&
        UiImageCandidates("../outside").empty() &&
        SpawnEggTextureKey("zombie_pigman_spawn_egg") == "spawn_egg_zombified_piglin" &&
        SpawnEggTextureKey("zombified_piglin_spawn_egg") == "spawn_egg_zombified_piglin" &&
        SpawnEggTextureKey("tropical_fish_spawn_egg") == "spawn_egg_tropicalfish" &&
        SpawnEggTextureKey("zombie_spawn_egg") == "spawn_egg_zombie" &&
        SpawnEggTextureKey("spyglass").empty();
    std::ofstream(dir / "pack/dynamic.json")
        << R"({"namespace":"dynamic","screen":{"type":"panel","$control":"button@dynamic.template","controls":[{"$control":{"size":[21,22]}}]},"template":{"type":"button","marker":"inherited","controls":[{"label":{"type":"label","text":"Play"}}]}})";
    UiLibrary lib3;
    lib3.SetRoots({(dir / "pack").string()});
    lib3.Scan();
    BuildReport dynamicReport;
    auto dynamic = BuildTree(lib3, "dynamic.screen", {}, dynamicReport, true);
    const bool dynamicOk =
        dynamic && dynamic->children.size() == 1 && dynamic->children[0]->name == "button" &&
        dynamic->children[0]->type == "button" && dynamic->children[0]->props.Find("marker") &&
        dynamic->children[0]->props.Find("marker")->StringOr("") == "inherited" &&
        dynamic->children[0]->children.size() == 1 && dynamicReport.missingControls.empty();
    std::ofstream(dir / "pack/bindings.json")
        << R"({"namespace":"binding_override","base":{"type":"label","bindings":[{"binding_name":"#old"}]},"clear@binding_override.base":{"bindings":[]},"replace@binding_override.base":{"bindings":[{"binding_name":"#new"}]},"keep@binding_override.base":{}})";
    UiLibrary lib4;
    lib4.SetRoots({(dir / "pack").string()});
    lib4.Scan();
    BuildReport bindingReport;
    auto clear = BuildTree(lib4, "binding_override.clear", {}, bindingReport);
    auto replace = BuildTree(lib4, "binding_override.replace", {}, bindingReport);
    auto keep = BuildTree(lib4, "binding_override.keep", {}, bindingReport);
    const bool bindingOk = clear && clear->bindings.empty() && replace && replace->bindings.size() == 1 &&
                           replace->bindings[0].Find("binding_name")->StringOr("") == "#new" && keep &&
                           keep->bindings.size() == 1;
    if (!bindingOk)
        std::cerr << "whole-property binding inheritance regression\n";
    if (!dynamicOk)
        std::cerr << "dynamic control inheritance regression\n";
    fs::remove_all(dir);
    if (!deferredOk || !stackOk || !imageOk)
        std::cerr << "deferred factory / overlay stack / image candidate regression: " << deferredOk << " "
                  << stackOk << " " << imageOk << "\n";
    if (!ok)
        std::cerr << "namespace overlay/late namespace regression\n";
    return ok && deferredOk && stackOk && imageOk && dynamicOk && bindingOk ? 0 : 1;
}
