#pragma once
#include "client/systems/hud/HudState.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include "client/ui/ItemTooltip.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::ui {
    enum class InventoryLayout { Survival, RecipeBook, Creative };

    // The common slot panel gates both its border and its tooltip on this
    // global, including for empty slots. Perlin has no pinned bundle popup.
    constexpr bool ShowSlotHover(std::string_view name) {
        return name == "#show_persistent_bundle_hover_text";
    }

    constexpr std::optional<bool> InventoryLayoutFlag(std::string_view name, InventoryLayout layout) {
        if (name == "#is_survival_layout")
            return layout == InventoryLayout::Survival;
        if (name == "#is_recipe_book_layout")
            return layout == InventoryLayout::RecipeBook;
        if (name == "#is_creative_layout")
            return layout == InventoryLayout::Creative;
        return std::nullopt;
    }

    // Packs of servers cut this text at fixed places, so the codes around the name have to be there.
    inline std::string InventoryHoverText(const HudItem& item, std::string_view defaultName,
                                          bool hints = true) {
        if (item.Empty())
            return {};
        constexpr std::array<std::string_view, 4> rarityColors{"§f", "§e", "§b", "§d"};
        std::string text = item.customName.empty() ? "" : "§o";
        text += rarityColors[static_cast<size_t>(std::clamp(ItemRarity(item), 0, 3))];
        text += item.customName.empty() ? defaultName : std::string_view(item.customName);
        text += "§r";
        if (hints)
            for (const auto& line : ItemHints(item))
                text += (line.color == kRedstoneHint ? "\n§m" : "\n§7") + line.text + "§r";
        for (const auto& [id, level] : item.enchants)
            if (const std::string label = EnchantmentLabel(id, level, false); !label.empty())
                text += "\n§r§7" + label + "§r";
        if (!item.trim.Empty())
            text += "\n" + TrimLine(item.trim) + "§r";
        for (const auto& line : item.lore) {
            text += "\n§5§o";
            text += FormatLoreLine(line);
        }
        return text;
    }
}
