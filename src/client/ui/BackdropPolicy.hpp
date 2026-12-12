#pragma once
#include <string_view>

namespace perlin::ui {
    // Vanilla Java has backgrounds on chat, the sidebar, F3 and sound captions.
    // Titles, action bars and selected item names have no background by default.
    constexpr double kHudTextBackgroundOpacity = 0.0;
    constexpr double kSidebarRowOpacity = 0.3;
    constexpr double kSidebarHeaderOpacity = 0.4;

    constexpr bool HasPersistentHudTextBackdrop(std::string_view name) {
        return name.contains("scoreboard") || name.contains("objective") || name.contains("chat") ||
               name.contains("debug") || name.contains("sound_subtitle") ||
               name.contains("subtitle_overlay") || name.contains("subtitle_renderer") ||
               name.contains("boss_bar") || name.contains("bossbar") || name.contains("tab_list") ||
               name.contains("player_list");
    }

    // A scoreboard title or chat item is not a transient HUD title or item tooltip.
    constexpr bool IsHudTextBackdrop(std::string_view name, std::string_view path) {
        const bool backdrop = name.contains("background") || name.ends_with("_bg") || name == "bg";
        if (!backdrop || HasPersistentHudTextBackdrop(name) || HasPersistentHudTextBackdrop(path))
            return false;
        const auto textWidget = [](std::string_view s) {
            return s.contains("title") || s.contains("actionbar") || s.contains("action_bar") ||
                   s.contains("item_name") || s.contains("item_text");
        };
        return textWidget(name) || textWidget(path);
    }

    constexpr bool IsContainerScreenBackdrop(std::string_view name) {
        return name == "screen_background" || name == "screen_bg" || name == "screen_dimmer" ||
               name == "screen_dim" || name == "screen_backdrop" || name == "black_background" ||
               name == "dark_background" || name == "dimming_background";
    }
}
