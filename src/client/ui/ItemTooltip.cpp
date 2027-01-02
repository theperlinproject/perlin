#include "client/ui/ItemTooltip.hpp"
#include "util/Resources.hpp"
#include "network/java/JavaEnchants.hpp"

#include "client/ui/HudFeed.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/WrapFormattedText.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include "client/ui/SceneKit.hpp"
#include "client/ui/UiPatches.hpp"
#include "client/ui/draw/Color.hpp"
#include "util/Strings.hpp"
#include "world/item/Potions.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <ranges>
#include <utility>

namespace perlin::ui {
    std::string PrettyItemName(const std::string& id) {
        std::string name = id;
        if (const size_t colon = name.find(':'); colon != std::string::npos)
            name = name.substr(colon + 1);
        bool start = true;
        for (char& c : name) {
            if (c == '_') {
                c = ' ';
                start = true;
            } else {
                if (start)
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                start = false;
            }
        }
        return name;
    }

    std::string TrimLine(const ArmorTrim& trim) {
        const auto name = [](const std::string& key, const std::string& id) {
            return i18n::Lang::Get().Has(key) ? i18n::Tr(key) : PrettyItemName(id);
        };
        const auto* material = FindTrimMaterial(trim.material);
        return std::string("§") + (material ? material->formatCode : '7') +
               name("trim_material." + trim.material + ".name", trim.material) + " " +
               name("trim_pattern." + trim.pattern + ".name", trim.pattern);
    }

    namespace {
        void AddJavaTrim(std::vector<TooltipLine>& lines, const ArmorTrim& trim) {
            const auto name = [](const std::string& kind, const std::string& id, const char* suffix) {
                const std::string key = kind + ".minecraft." + id;
                return " " + (i18n::Lang::Get().Has(key) ? i18n::Tr(key) : PrettyItemName(id) + suffix);
            };
            const auto* material = FindTrimMaterial(trim.material);
            const uint32_t color = material ? material->javaColor : 0xAAAAAA;
            lines.push_back(
                {i18n::TrOr("item.minecraft.smithing_template.upgrade", "Upgrade:"), 0xAAAAAA, false});
            lines.push_back({name("trim_pattern", trim.pattern, " Armor Trim"), color, false});
            lines.push_back({name("trim_material", trim.material, " Material"), color, false});
        }

        struct Enchant {
            const char* name;
            int maxLevel;
            bool curse;
        };

        const Enchant kEnchants[] = {{"Protection", 4, false},
                                     {"Fire Protection", 4, false},
                                     {"Feather Falling", 4, false},
                                     {"Blast Protection", 4, false},
                                     {"Projectile Protection", 4, false},
                                     {"Thorns", 3, false},
                                     {"Respiration", 3, false},
                                     {"Depth Strider", 3, false},
                                     {"Aqua Affinity", 1, false},
                                     {"Sharpness", 5, false},
                                     {"Smite", 5, false},
                                     {"Bane of Arthropods", 5, false},
                                     {"Knockback", 2, false},
                                     {"Fire Aspect", 2, false},
                                     {"Looting", 3, false},
                                     {"Efficiency", 5, false},
                                     {"Silk Touch", 1, false},
                                     {"Unbreaking", 3, false},
                                     {"Fortune", 3, false},
                                     {"Power", 5, false},
                                     {"Punch", 2, false},
                                     {"Flame", 1, false},
                                     {"Infinity", 1, false},
                                     {"Luck of the Sea", 3, false},
                                     {"Lure", 3, false},
                                     {"Frost Walker", 2, false},
                                     {"Mending", 1, false},
                                     {"Curse of Binding", 1, true},
                                     {"Curse of Vanishing", 1, true},
                                     {"Impaling", 5, false},
                                     {"Riptide", 3, false},
                                     {"Loyalty", 3, false},
                                     {"Channeling", 1, false},
                                     {"Multishot", 1, false},
                                     {"Piercing", 4, false},
                                     {"Quick Charge", 3, false},
                                     {"Soul Speed", 3, false},
                                     {"Swift Sneak", 3, false},
                                     {"Wind Burst", 3, false},
                                     {"Density", 5, false},
                                     {"Breach", 4, false},
                                     {"Lunge", 3, false},
                                     {"Sweeping Edge", 3, false}};

        int JavaDisplayIndex(int id) {
            if (id >= java::kDisplayOnlyEnchant)
                return id - java::kDisplayOnlyEnchant;

            if (id == 36 || id == 37)
                return id;

            return java::DisplayEnchantIndex(id);
        }

        std::string Roman(int n) {
            static const char* const k[] = {"", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
            if (n >= 1 && n <= 10)
                return k[n];
            return std::to_string(n);
        }

        std::string Num(double v) {
            char b[32];
            std::snprintf(b, sizeof b, "%.2f", v);
            std::string s = b;
            while (!s.empty() && s.back() == '0')
                s.pop_back();
            if (!s.empty() && s.back() == '.')
                s.pop_back();
            return s;
        }
        int Tier(const std::string& name) {
            static const char* const kTiers[] = {"wooden_", "stone_",   "iron_",
                                                 "golden_", "diamond_", "netherite_"};
            for (int i = 0; i < 6; i++)
                if (name.starts_with(kTiers[i]))
                    return i;
            return -1;
        }

        struct Attr {
            const char* slot;
            double damage = 0, speed = 0;
            double armor = 0, toughness = 0, knockback = 0;
        };

        bool Attributes(const std::string& name, Attr& a) {
            const int tier = Tier(name);
            static const double kSword[] = {4, 5, 6, 4, 7, 8};
            static const double kAxe[] = {7, 9, 9, 7, 9, 10};
            static const double kAxeSpeed[] = {0.8, 0.8, 0.9, 1.0, 1.0, 1.0};
            static const double kPick[] = {2, 3, 4, 2, 5, 6};
            static const double kShovel[] = {2.5, 3.5, 4.5, 2.5, 5.5, 6.5};
            static const double kHoeSpeed[] = {1, 2, 3, 1, 4, 4};
            if (tier >= 0) {
                const std::string kind = name.substr(name.find('_') + 1);
                a.slot = "mainhand";
                if (kind == "sword") {
                    a.damage = kSword[tier];
                    a.speed = 1.6;
                    return true;
                }
                if (kind == "axe") {
                    a.damage = kAxe[tier];
                    a.speed = kAxeSpeed[tier];
                    return true;
                }
                if (kind == "pickaxe") {
                    a.damage = kPick[tier];
                    a.speed = 1.2;
                    return true;
                }
                if (kind == "shovel") {
                    a.damage = kShovel[tier];
                    a.speed = 1.0;
                    return true;
                }
                if (kind == "hoe") {
                    a.damage = 1;
                    a.speed = kHoeSpeed[tier];
                    return true;
                }
            }
            if (name == "trident") {
                a.slot = "mainhand";
                a.damage = 9;
                a.speed = 1.1;
                return true;
            }
            if (name == "mace") {
                a.slot = "mainhand";
                a.damage = 6;
                a.speed = 0.6;
                return true;
            }
            static const struct {
                const char* material;
                double v[4];
                double toughness;
                double kb;
            } kArmor[] = {{"leather", {1, 3, 2, 1}, 0, 0},   {"golden", {2, 5, 3, 1}, 0, 0},
                          {"chainmail", {2, 5, 4, 1}, 0, 0}, {"iron", {2, 6, 5, 2}, 0, 0},
                          {"diamond", {3, 8, 6, 3}, 2, 0},   {"netherite", {3, 8, 6, 3}, 3, 0.1}};
            static const char* const kPiece[] = {"_helmet", "_chestplate", "_leggings", "_boots"};
            static const char* const kSlot[] = {"head", "chest", "legs", "feet"};
            for (const auto& m : kArmor)
                for (int i = 0; i < 4; i++)
                    if (name == std::string(m.material) + kPiece[i]) {
                        a.slot = kSlot[i];
                        a.armor = m.v[i];
                        a.toughness = m.toughness;
                        a.knockback = m.kb;
                        return true;
                    }
            if (name == "turtle_helmet") {
                a.slot = "head";
                a.armor = 2;
                return true;
            }
            return false;
        }

        const char* SlotLabel(const char* slot) {
            if (!std::strcmp(slot, "mainhand"))
                return "When in Main Hand:";
            if (!std::strcmp(slot, "head"))
                return "When on Head:";
            if (!std::strcmp(slot, "chest"))
                return "When on Body:";
            if (!std::strcmp(slot, "legs"))
                return "When on Legs:";
            return "When on Feet:";
        }

    }

    int ItemRarity(const HudItem& item) {
        return ItemRarity(str::StripAnyNamespace(item.name), !item.enchants.empty());
    }

    namespace {
        std::function<TooltipExtra(const HudItem&)>& Extender() {
            static std::function<TooltipExtra(const HudItem&)> extender;
            return extender;
        }
    }

    void SetTooltipExtender(std::function<TooltipExtra(const HudItem&)> extender) {
        Extender() = std::move(extender);
    }

    namespace {
        int& TooltipProtocol() {
            static int protocol = 0;
            return protocol;
        }

        // ItemSword / ItemTool attack damage in 1.8.9 (4 + material, 3 + material, ...).
        // Hoes have no attribute modifiers and armour is not an attribute there.
        bool Attributes189(const std::string& name, double& damage) {
            const int tier = Tier(name);
            if (tier < 0 || tier > 4)
                return false;
            static const double kMaterial[] = {0, 1, 2, 0, 3};
            const std::string kind = name.substr(name.find('_') + 1);
            const double base = kind == "sword"     ? 4
                                : kind == "axe"     ? 3
                                : kind == "pickaxe" ? 2
                                : kind == "shovel"  ? 1
                                                    : -1;
            if (base < 0)
                return false;
            damage = base + kMaterial[tier];
            return true;
        }

        std::string Num3(double v) { // DecimalFormat("#.###")
            char b[32];
            std::snprintf(b, sizeof b, "%.3f", v);
            std::string s = b;
            while (!s.empty() && s.back() == '0')
                s.pop_back();
            if (!s.empty() && s.back() == '.')
                s.pop_back();
            return s;
        }

        int SharpnessLevel(const HudItem& item) {
            for (const auto& [id, level] : item.enchants)
                if (JavaDisplayIndex(id) == 9)
                    return level;
            return 0;
        }

        // Attribute section of ItemStack.getTooltip for the selected Java release.
        bool AddJavaAttributeLines(std::vector<TooltipLine>& lines, const HudItem& item,
                                   const std::string& shortName, int protocol) {
            constexpr uint32_t kGray = 0xAAAAAA, kBlue = 0x5555FF, kDarkGreen = 0x00AA00;
            const int sharpness = SharpnessLevel(item);
            if (protocol == 47) {
                double damage = 0;
                if (!Attributes189(shortName, damage))
                    return true;
                damage += sharpness * 1.25;
                lines.push_back({"", 0xFFFFFF, false});
                lines.push_back({"+" + Num3(damage) + " Attack Damage", kBlue, false});
                return true;
            }
            if (protocol != 340 && protocol != 763)
                return false;
            const bool r1122 = protocol == 340;
            if (r1122 && (shortName.starts_with("netherite_") || shortName == "trident" ||
                          shortName == "mace" || shortName == "turtle_helmet"))
                return true;
            if (!r1122 && shortName == "mace")
                return true;
            Attr attr{};
            if (!Attributes(shortName, attr))
                return true;
            const auto slotLabel = [&](const char* slot) -> std::string {
                if (!r1122)
                    return SlotLabel(slot);
                if (!std::strcmp(slot, "mainhand"))
                    return "When in main hand:";
                if (!std::strcmp(slot, "head"))
                    return "When on head:";
                if (!std::strcmp(slot, "chest"))
                    return "When on body:";
                if (!std::strcmp(slot, "legs"))
                    return "When on legs:";
                return "When on feet:";
            };
            lines.push_back({"", 0xFFFFFF, false});
            lines.push_back({slotLabel(attr.slot), kGray, false});
            const uint32_t equalsColor = r1122 ? kGray : kDarkGreen;
            if (attr.damage > 0 || attr.speed > 0) {
                // 1.9+ sharpness: 1 + 0.5 * (level - 1).
                const double damage = attr.damage + (sharpness > 0 ? 1.0 + 0.5 * (sharpness - 1) : 0.0);
                const TooltipLine damageLine{" " + Num(damage) + " Attack Damage", equalsColor, false};
                const TooltipLine speedLine{" " + Num(attr.speed) + " Attack Speed", equalsColor, false};
                if (r1122) {
                    // HashMultimap order: generic.attackSpeed hashes before generic.attackDamage.
                    lines.push_back(speedLine);
                    lines.push_back(damageLine);
                } else {
                    lines.push_back(damageLine);
                    lines.push_back(speedLine);
                }
                return true;
            }
            const TooltipLine armorLine{"+" + Num(attr.armor) + " Armor", kBlue, false};
            if (r1122) {
                if (attr.toughness > 0)
                    lines.push_back({"+" + Num(attr.toughness) + " Armor Toughness", kBlue, false});
                if (attr.armor > 0)
                    lines.push_back(armorLine);
            } else {
                if (attr.armor > 0)
                    lines.push_back(armorLine);
                if (attr.toughness > 0)
                    lines.push_back({"+" + Num(attr.toughness) + " Armor Toughness", kBlue, false});
                if (attr.knockback > 0) // shown multiplied by ten
                    lines.push_back(
                        {"+" + Num(attr.knockback * 10.0) + " Knockback Resistance", kBlue, false});
            }
            return true;
        }
    }

    namespace {
        // The first stacks of a shulker box, then how many more there are.
        void AddContents(std::vector<TooltipLine>& lines, const std::vector<StoredItem>& contents, int java) {
            constexpr size_t shown = 5;
            const uint32_t color = java >= 763 ? 0xFFFFFF : 0xAAAAAA;
            for (const auto& stack : contents | std::views::take(shown)) {
                const auto name = stack.customName.empty()
                                      ? UiAssets::Instance().ItemName(stack.name, stack.aux)
                                      : stack.customName;
                lines.push_back({name + " x" + std::to_string(stack.count), color, false});
            }
            if (contents.size() <= shown)
                return;
            const std::string key = java ? "container.shulkerBox.more" : "container.shulkerboxContains";
            const std::string rest = std::to_string(contents.size() - shown);
            lines.push_back({i18n::Lang::Get().Has(key) ? i18n::Tr(key, {rest}) : "and " + rest + " more...",
                             color, java != 0});
        }
    }

    void SetTooltipJavaProtocol(int protocol) {
        TooltipProtocol() = protocol;
    }

    std::string EnchantmentLabel(int id, int level, bool java) {
        const int index = java ? JavaDisplayIndex(id) : id;
        if (index < 0 || index >= static_cast<int>(std::size(kEnchants)))
            return {};
        const Enchant& e = kEnchants[index];
        return level <= 0 || (level == 1 && e.maxLevel == 1) ? e.name : e.name + (" " + Roman(level));
    }

    std::string JavaEnchantmentName(int id, int level) {
        const int displayId = JavaDisplayIndex(id);
        if (displayId < 0 || displayId >= static_cast<int>(sizeof(kEnchants) / sizeof(kEnchants[0])))
            return "enchantment.unknown";
        const Enchant& e = kEnchants[displayId];
        std::string text = e.name;
        if (!(level == 1 && e.maxLevel == 1))
            text += " " + Roman(level);
        return text;
    }

    std::vector<TooltipLine> ItemHints(const HudItem& item) {
        constexpr uint32_t kGray = 0xAAAAAA;
        constexpr std::pair<std::string_view, std::string_view> kSharedTexts[]{
            {"chipped_anvil", "anvil"},
            {"damaged_anvil", "anvil"},
            {"barrel", "storage"},
            {"chest", "storage"},
            {"lodestone_compass", "lodestonecompass"},
        };
        constexpr std::pair<std::string_view, std::string_view> kRedstoneParts[]{
            {"redstone_torch", "source"},    {"observer", "source"},     {"comparator", "source"},
            {"daylight_detector", "source"}, {"redstone", "conductor"},  {"redstone_block", "conductor"},
            {"repeater", "conductor"},       {"dropper", "powered"},     {"dispenser", "powered"},
            {"crafter", "powered"},          {"piston", "powered"},      {"sticky_piston", "powered"},
            {"redstone_lamp", "powered"},    {"golden_rail", "powered"},
        };
        const auto find = [](const auto& list, std::string_view name) {
            for (const auto& [item, text] : list)
                if (item == name)
                    return text;
            return std::string_view{};
        };
        constexpr std::string_view vanilla = "minecraft:";
        std::string_view name = item.name;
        if (name.starts_with(vanilla))
            name.remove_prefix(vanilla.size());
        if (const auto shared = find(kSharedTexts, name); !shared.empty())
            name = shared;
        else if (!name.contains(':')) {
            if (name.ends_with("_hoe"))
                name = "hoe";
            else if (name.ends_with("copper_chest"))
                name = "copper_chest";
            else if (name.ends_with("_shulker_box"))
                name = "storage";
        }

        std::vector<TooltipLine> lines;
        const auto add = [&](const std::string& key, uint32_t color) {
            if (const auto& lang = i18n::Lang::Get(); lang.Has(key))
                lines.push_back({lang.Tr(key), color, false});
        };
        add("tile." + std::string(name) + ".tooltip", kGray);
        if (const auto part = find(kRedstoneParts, name); !part.empty())
            add("tile.redstone.tag." + std::string(part), kRedstoneHint);
        if (name == "ominous_bottle")
            add("item.ominous_bottle.tooltip", kGray);
        else if (const auto* potion = items::potionItem(name, item.aux))
            if (const auto kind = static_cast<size_t>(item.aux - potion->firstKind);
                kind < std::size(items::kPotionKinds))
                add("potion." + std::string(items::kPotionKinds[kind].name) + ".tooltip", kGray);
        return lines;
    }

    std::vector<TooltipLine> BuildItemTooltip(const HudItem& item, bool advanced,
                                              const std::string& nameOverride, bool javaEdition) {
        std::vector<TooltipLine> lines;
        if (item.Empty())
            return lines;
        static const uint32_t kRarityColor[] = {0xFFFFFF, 0xFFFF55, 0x55FFFF, 0xFF55FF};
        const std::string shortName = std::string(str::StripAnyNamespace(item.name));
        const bool custom = !item.customName.empty();
        std::string title =
            custom
                ? item.customName
                : (!nameOverride.empty() ? nameOverride : UiAssets::Instance().ItemName(item.name, item.aux));
        const auto explicitStyle = [](const std::string& text) {
            return text.find("\xC2\xA7") != std::string::npos;
        };
        lines.push_back({title, kRarityColor[ItemRarity(item)], custom && !explicitStyle(title)});

        if (!javaEdition)
            std::ranges::move(ItemHints(item), std::back_inserter(lines));
        // A Java preview can have no negotiated protocol yet. Its lore is already formatted.
        const auto javaProtocol = javaEdition ? std::optional{TooltipProtocol()} : std::nullopt;
        AddContents(lines, item.contents, javaProtocol.value_or(0));
        if (!item.trim.Empty() && javaProtocol)
            AddJavaTrim(lines, item.trim);
        // Sweeping Edge is exclusive to the Java tooltip list.
        const int count = static_cast<int>(std::size(kEnchants)) - (javaProtocol ? 0 : 1);
        for (const auto& [id, level] : item.enchants) {
            const int displayId = javaProtocol ? JavaDisplayIndex(id) : id;
            if (displayId < 0 || displayId >= count)
                continue;
            const Enchant& e = kEnchants[displayId];
            std::string text = e.name;
            if (!(level == 1 && e.maxLevel == 1))
                text += " " + Roman(level);
            lines.push_back({text, e.curse ? 0xFF5555u : 0xAAAAAAu, false});
        }
        if (!item.trim.Empty() && !javaProtocol)
            lines.push_back({TrimLine(item.trim), 0xAAAAAA, false});
        for (const auto& line : item.lore) {
            auto text = javaProtocol ? line : FormatLoreLine(line);
            const bool italic = !explicitStyle(text);
            lines.push_back({std::move(text), 0xAA00AA, italic});
        }

        Attr attr{};
        if (javaProtocol && AddJavaAttributeLines(lines, item, shortName, *javaProtocol)) {
            // Version-specific Java layout already added.
        } else if (Attributes(shortName, attr)) {
            lines.push_back({"", 0xFFFFFF, false});
            lines.push_back({SlotLabel(attr.slot), 0xAAAAAA, false});
            if (attr.damage > 0)
                lines.push_back({Num(attr.damage) + " " + std::string("Attack Damage"), 0x00AA00, false});
            if (attr.speed > 0 && !javaProtocol)
                lines.push_back({Num(attr.speed) + " " + std::string("Attack Speed"), 0x00AA00, false});
            if (attr.armor > 0)
                lines.push_back({"+" + Num(attr.armor) + " " + std::string("Armor"), 0x5555FF, false});
            if (attr.toughness > 0)
                lines.push_back(
                    {"+" + Num(attr.toughness) + " " + std::string("Armor Toughness"), 0x5555FF, false});
            if (attr.knockback > 0)
                lines.push_back(
                    {"+" + Num(attr.knockback) + " " + std::string("Knockback Resistance"), 0x5555FF, false});
        }

        if (advanced) {
            if (item.maxDamage > 0)
                lines.push_back({"Durability: " + std::to_string(item.maxDamage - item.aux) + " / " +
                                     std::to_string(item.maxDamage),
                                 0xFFFFFF, false});
            lines.push_back({item.name, 0x555555, false});
            if (item.nbtTags > 0)
                lines.push_back({"NBT: " + std::to_string(item.nbtTags) + " tag(s)", 0x555555, false});
        }
        if (const auto& extend = Extender()) {
            TooltipExtra extra = extend(item);
            if (extra.replaced) {
                lines.clear();
                for (std::string& text : *extra.replaced)
                    lines.push_back({std::move(text)});
            }
            for (std::string& text : extra.lines)
                lines.push_back({std::move(text), 0xAAAAAA, false});
            // The name stays on top.
            const auto first = lines.begin() + (lines.empty() ? 0 : 1);
            std::vector<TooltipLine> above;
            for (auto& block : extra.above)
                above.push_back({{}, 0, false, std::move(block)});
            lines.insert(first, std::make_move_iterator(above.begin()), std::make_move_iterator(above.end()));
            for (auto& block : extra.below)
                lines.push_back({{}, 0, false, std::move(block)});
        }
        return lines;
    }

    namespace {
        int gTipW = 0, gTipH = 0;

        TooltipLook& Look() {
            static TooltipLook look;
            return look;
        }
        uint32_t gTooltipRevision = 0;

        std::string CssColor(uint32_t argb) {
            return draw::HexRgba(argb << 8 | argb >> 24);
        }

        void AddCustomPanel(SceneBuilder& b, const TooltipLook& look, float w, float h) {
            const std::string top = CssColor(look.border), bottom = CssColor(look.borderEnd);
            kit::Rect(b, 1, 1, w - 2, h - 2, CssColor(look.background), "1");
            kit::Rect(b, 0, 0, w, 1, top, "1");
            kit::Rect(b, 0, h - 1, w, 1, bottom, "1");
            const std::string side = "vertical-gradient(" + top + " " + bottom + ")";
            kit::Gradient(b, 0, 1, 1, h - 2, side, "1");
            kit::Gradient(b, w - 1, 1, 1, h - 2, side, "1");
        }

        void AddBlock(SceneBuilder& b, const TooltipBlock& block, float y) {
            if (!block.image.empty())
                kit::Image(b, 0, y, static_cast<float>(block.width), static_cast<float>(block.height),
                           block.image);
            for (size_t i = 0; i < block.items.size() && block.columns > 0; ++i) {
                const HudItem& item = block.items[i];
                const int column = static_cast<int>(i) % block.columns;
                const int row = static_cast<int>(i) / block.columns;
                kit::Begin(b, static_cast<float>(column * 18), y + static_cast<float>(row * 18), 18, 18, {},
                           {}, "2");
                kit::Rect(b, 0, 0, 17, 17, "#373737ff", "1");
                kit::Rect(b, 1, 1, 17, 17, "#ffffff60", "2");
                kit::Rect(b, 1, 1, 16, 16, "#8b8b8bff", "3");
                if (!item.Empty()) {
                    kit::Item(b, 1, 1, 16, 16, item.Key(), "4").glint = SceneFlag(item.enchanted);
                    if (item.count > 1)
                        kit::Label(b, -2, 9, 19, "cnt", kit::Plain(std::to_string(item.count)), "6");
                }
                if (!item.Empty() && item.maxDamage > 0 && item.aux > 0) {
                    const float left =
                        1.0f - static_cast<float>(item.aux) / static_cast<float>(item.maxDamage);
                    kit::Rect(b, 3, 14, 13, 2, "#000000", "5");
                    kit::Rect(b, 3, 14, std::clamp(std::round(13 * left), 1.0f, 13.0f), 1,
                              left > 0.5f    ? "#55ff55"
                              : left > 0.25f ? "#ffff55"
                                             : "#ff5555",
                              "6");
                }
                b.End();
            }
        }
    }

    const TooltipLook& CurrentTooltipLook() {
        return Look();
    }

    void SetTooltipLook(const TooltipLook& look) {
        TooltipLook& now = Look();
        // The rest is applied while the tooltip is drawn.
        if (now.wrap != look.wrap || now.custom != look.custom || now.background != look.background ||
            now.border != look.border || now.borderEnd != look.borderEnd)
            ++gTooltipRevision;
        now = look;
    }

    uint32_t TooltipRevision() {
        return gTooltipRevision + patches::BindingRevision();
    }

    TooltipExtent LastTooltipExtent() {
        const float scale = Look().scale;
        return {static_cast<float>(gTipW) * scale, static_cast<float>(gTipH) * scale};
    }

    void PlaceTooltip(int mouseX, int mouseY, int guiW, int guiH, int& x, int& y) {
        const auto [tipW, tipH] = LastTooltipExtent();
        const int w = static_cast<int>(std::ceil(tipW)), h = static_cast<int>(std::ceil(tipH));
        x = mouseX + 12;
        y = mouseY - 12;
        if (x + w > guiW)
            x = std::max(4, mouseX - 12 - w);
        if (y + h > guiH)
            y = std::max(4, guiH - h - 4);
        if (y < 4)
            y = 4;
    }

    void AddTooltip(SceneBuilder& b, const std::vector<TooltipLine>& input, int mouseX, int mouseY, int guiW,
                    int guiH) {
        const McFont& font = McFont::Instance();
        const TooltipLook& look = CurrentTooltipLook();
        const int maxWidth =
            look.wrap > 0 ? look.wrap : std::max(1, std::min(guiW - 24, std::max(200, guiW / 2)));
        std::vector<TooltipLine> lines;
        for (const TooltipLine& l : input) {
            if (l.block) {
                lines.push_back(l);
                continue;
            }
            size_t start = 0;
            for (;;) {
                const size_t nl = l.text.find('\n', start);
                std::string paragraph =
                    l.text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
                while (!paragraph.empty() && paragraph.back() == '\r')
                    paragraph.pop_back();
                for (auto& row : WrapFormattedText(font, paragraph, maxWidth))
                    lines.push_back({std::move(row), l.color, l.italic});
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
        }
        if (lines.empty())
            return;
        int widest = 0;
        int tall = lines.size() > 1 ? 2 : 0;
        for (const TooltipLine& l : lines) {
            widest =
                std::max(widest, l.block ? l.block->width : static_cast<int>(std::ceil(font.Width(l.text))));
            tall += l.block ? l.block->height + 2 : 10;
        }
        const int estW = widest + 10;
        const int estH = tall + 8;
        gTipW = estW;
        gTipH = estH;
        int x, y;
        PlaceTooltip(mouseX, mouseY, guiW, guiH, x, y);
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(estW),
                   static_cast<float>(estH), {}, "tip", "40");
        if (look.custom) {
            AddCustomPanel(b, look, static_cast<float>(estW), static_cast<float>(estH));
        } else {
            SceneNode& border = kit::Image(b, 0, 0, static_cast<float>(estW), static_cast<float>(estH),
                                           "textures/ui/purpleBorder", "1");
            border.nine = "4 4 4 4";
            border.cls = "tipb";
        }
        kit::Begin(b, 5, 4, static_cast<float>(estW - 10), 0, "txt", {}, "2");
        char color[16];
        float ly = 0;
        for (size_t i = 0; i < lines.size(); i++) {
            const TooltipLine& l = lines[i];
            if (i == 1)
                ly += 2;
            if (l.block) {
                AddBlock(b, *l.block, ly);
                ly += static_cast<float>(l.block->height + 2);
                continue;
            }
            std::snprintf(color, sizeof color, "#%06X", l.color & 0xFFFFFFu);
            std::vector<SceneRun> runs = kit::Formatted(l.text, color);
            if (l.italic)
                for (SceneRun& run : runs)
                    run.style = "italic";
            kit::Label(b, 0, ly, static_cast<float>(estW - 10), "ln", std::move(runs));
            ly += 10;
        }
        b.End();
        b.End();
    }
}
