#pragma once
#include "client/screen/screens/CreativeCatalogView.hpp"
#include "client/systems/model/HudState.hpp"
#include "client/ui/Scene.hpp"

#include <array>
#include <string>
#include <vector>

namespace perlin::ui {
    struct CreativeView {
        int tab = 0;
        std::array<std::string, 6> tabTitles;
        std::array<bool, 6> tabPresent{};
        std::array<HudItem, 45> grid;
        std::array<std::string, 45> gridNames;
        std::array<creative::CellKind, 45> gridKinds{};
        float scroll = 0.0f;
        bool scrollable = false;
        std::string search;
        std::array<HudItem, 36> slots;
        std::array<HudItem, 4> armor;
        HudItem offhand, cursor;
        std::string hovered;
        float mouseX = 0, mouseY = 0;
        std::string title;
        std::vector<HudEffect> effects;
        bool advancedTooltips = false;
        bool javaEdition = false;
    };

    inline constexpr int kCreativeW = 195;
    inline constexpr int kCreativeH = 136;
    inline constexpr int kCreativeTabs = 6;
    inline constexpr int kCreativeSearchTab = 4;
    inline constexpr int kCreativeSurvivalTab = 5;
    void CreativeTabPos(int tab, int& x, int& y, bool& top);
    void CreativeSlotPos(const std::string& id, bool survival, int& x, int& y);
    // GuiContainerCreative of Java 1.8.9: twelve tabs, item icons on the tabs.
    struct JavaCreativeView {
        int tab = 0;
        std::array<HudItem, 12> icons;
        std::array<std::string, 12> titles;
        std::array<HudItem, 45> grid;
        std::array<HudItem, 36> slots;
        std::array<HudItem, 4> armor;
        bool hasOffhand = false;
        HudItem offhand;
        HudItem cursor;
        std::string hovered, search;
        float mouseX = 0, mouseY = 0, scroll = 0;
        bool scrollable = false, advancedTooltips = false;
        std::vector<HudEffect> effects;
    };
    void JavaCreativeTabPos(int tab, int& x, int& y, bool& top);
    SceneDoc BuildJavaCreativeScreen(const JavaCreativeView& view, int guiW, int guiH);
    SceneDoc BuildCreativeScreen(const CreativeView& view, int guiW,
                                       int guiH);
}
