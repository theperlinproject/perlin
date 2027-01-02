#pragma once

#include "client/systems/hud/HudState.hpp"
#include "client/ui/Scene.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace perlin::ui {
    // Something between the lines of a tooltip: a grid of slots or an image.
    struct TooltipBlock {
        std::vector<HudItem> items;
        int columns = 0;
        std::string image;
        int width = 0, height = 0;
    };

    struct TooltipLine {
        std::string text;
        uint32_t color = 0xFFFFFF;
        bool italic = false;
        std::shared_ptr<const TooltipBlock> block{};
    };

    // What plugins make of the tooltip of an item.
    struct TooltipExtra {
        std::optional<std::vector<std::string>> replaced;
        std::vector<std::string> lines;
        std::vector<std::shared_ptr<const TooltipBlock>> above, below;
    };

    // How plugins want tooltips to look. Nothing changes while it is the default one.
    struct TooltipLook {
        float scale = 1, scrollX = 0, scrollY = 0, alpha = 1;
        int wrap = 0;
        bool custom = false;
        uint32_t background = 0, border = 0, borderEnd = 0; // ARGB
        bool operator==(const TooltipLook&) const = default;
    };
    const TooltipLook& CurrentTooltipLook();
    void SetTooltipLook(const TooltipLook& look);
    // Grows when tooltips have to be built again.
    uint32_t TooltipRevision();

    int ItemRarity(const HudItem& item);

    // The short texts that Bedrock writes right below the name: what an item is for, and its part in redstone.
    inline constexpr uint32_t kRedstoneHint = 0x971607;
    std::vector<TooltipLine> ItemHints(const HudItem& item);
    // How Bedrock names the trim of a piece, in the colour of its material.
    std::string TrimLine(const ArmorTrim& trim);
    std::string PrettyItemName(const std::string& id);

    // Java protocol (47, 340 or 763) whose ItemStack tooltip layout to follow; 0 for Bedrock.
    void SetTooltipJavaProtocol(int protocol);
    void SetTooltipExtender(std::function<TooltipExtra(const HudItem&)> extender);
    std::vector<TooltipLine> BuildItemTooltip(const HudItem& item, bool advanced,
                                              const std::string& nameOverride = {}, bool javaEdition = false);
    // Enchantment.getTranslatedName for a Java 1.8.9 enchantment id.
    std::string JavaEnchantmentName(int id, int level);
    // "Sharpness V", without the level when it is zero; empty for an unknown enchantment.
    std::string EnchantmentLabel(int id, int level, bool java);
    // The size that the last tooltip takes on the screen.
    struct TooltipExtent {
        float w = 0, h = 0;
    };
    TooltipExtent LastTooltipExtent();
    void PlaceTooltip(int mouseX, int mouseY, int guiW, int guiH, int& x, int& y);
    void AddTooltip(SceneBuilder& builder, const std::vector<TooltipLine>& lines, int mouseX, int mouseY,
                    int guiW, int guiH);
}
