#include "client/ui/SceneKit.hpp"
#include "client/ui/GuiScale.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::ui;
int main() {
    int checks = 0;
    const auto check = [&](bool ok) {
        ++checks;
        if (!ok) {
            std::cerr << "backdrop check " << checks << " failed\n";
            std::exit(1);
        }
    };
    for (auto theme : {Theme::Inventory, Theme::Chest, Theme::Creative}) {
        for (float w : {240.f, 426.f, 1280.f})
            for (float h : {200.f, 360.f, 720.f}) {
                SceneDoc doc;
                doc.scene.theme = theme;
                SceneBuilder builder(doc.scene.nodes);
                kit::ContainerBackdrop(builder, w, h);
                kit::Rect(builder, 20, 20, 176, 166, "#c6c6c6ff", "2", {}, "panel");
                const auto& nodes = doc.scene.nodes;
                check(nodes.size() == 2);
                check(nodes.front().kind == SceneNode::Gradient && nodes.front().id == "dim");
                check(nodes.front().x == 0 && nodes.front().y == 0 && nodes.front().w == w &&
                      nodes.front().h == h);
                check(nodes.front().decorator == "vertical-gradient(#101010c0 #101010d0)");
                check(nodes.back().id == "panel" && nodes.back().z == "2");
            }
    }
    check(ScaledGuiExtent(1281, 3) == 427);
    check(ScaledGuiExtent(721, 3) == 241);
    for (int scale = 1; scale <= 8; ++scale)
        for (int pixels : {0, 1, 319, 720, 721, 1280, 1281, 3840}) {
            const int extent = ScaledGuiExtent(pixels, scale);
            check(extent * scale >= pixels);
            check(pixels == 0 || (extent - 1) * scale < pixels);
        }
    check(IsHudTextBackdrop("title_background", "hud/hud_title_text"));
    check(IsHudTextBackdrop("background", "hud/hud_title_text/subtitle"));
    check(IsHudTextBackdrop("actionbar_bg", "hud"));
    check(IsHudTextBackdrop("item_name_background", "hud"));
    check(!IsHudTextBackdrop("scoreboard_background", "hud"));
    check(!IsHudTextBackdrop("title_background", "hud/scoreboard"));
    check(!IsHudTextBackdrop("objective_title_bg", "hud"));
    check(!IsHudTextBackdrop("chat_background", "hud/chat"));
    check(!IsHudTextBackdrop("item_text_background", "hud/chat/messages"));
    check(!IsHudTextBackdrop("debug_background", "hud/debug"));
    check(!IsHudTextBackdrop("subtitle_background", "hud/sound_subtitles"));
    check(!IsHudTextBackdrop("title_background", "hud/boss_bar"));
    check(!IsHudTextBackdrop("heart_background", "hud/health"));
    check(!IsHudTextBackdrop("hotbar_background", "hud/hotbar"));
    check(IsContainerScreenBackdrop("screen_background"));
    check(!IsContainerScreenBackdrop("slot_background"));
    std::cout << checks << " shared backdrop and HUD checks passed\n";
}
