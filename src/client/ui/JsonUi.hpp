#pragma once
#include "util/JsonValue.hpp"
#include <jsonui/detail/JsonUi.hpp>

namespace perlin::ui {
    using jsonui::engine::Vars;
    using jsonui::engine::Node;
    using jsonui::engine::DeferredFactory;
    using jsonui::engine::FactoryControl;
    using jsonui::engine::BuildReport;
    using jsonui::engine::BuildTree;
    using jsonui::engine::CompileFactory;
    using jsonui::engine::MarkHiddenBranches;
    using jsonui::engine::Substitute;

    // Whether any JSON UI file under these roots defines the hud_title_text control (as a key
    // "hud_title_text", "hud_title_text@base" or a path into it).
    bool DefinesTitleText(const std::vector<std::string>& roots);
    // Whether any JSON UI file under these roots draws pieces of the hotbar itself, or puts something of its
    // own at the bottom of the HUD.
    bool DrawsBesideTheHotbar(const std::vector<std::string>& roots);

    class UiLibrary : public jsonui::engine::UiLibrary {
    public:
        UiLibrary();
        void PreservePackHud(bool title, bool hotbar = false);
        void DeferFormatColors();
        void PublishFormatColors();
    };
}
