#include "client/ui/ItemTooltip.hpp"
#include "util/Resources.hpp"
#include "network/java/JavaEnchants.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include "client/ui/SceneKit.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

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

    namespace {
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
        const std::string n = std::string(str::StripAnyNamespace(item.name));
        int rarity = 0;
        static const char* const kUncommon[] = {"experience_bottle", "nether_star",   "totem_of_undying",
                                                "heart_of_the_sea",  "dragon_breath", "enchanted_book"};
        static const char* const kRare[] = {"golden_apple", "beacon", "conduit"};
        static const char* const kEpic[] = {
            "enchanted_golden_apple",  "dragon_egg",      "command_block", "chain_command_block",
            "repeating_command_block", "structure_block", "jigsaw"};
        for (const char* k : kUncommon)
            if (n == k)
                rarity = 1;
        for (const char* k : kRare)
            if (n == k)
                rarity = 2;
        for (const char* k : kEpic)
            if (n == k)
                rarity = 3;
        if (n.starts_with("music_disc_"))
            rarity = 2;
        if (!item.enchants.empty() && n != "enchanted_book")
            rarity = rarity <= 1 ? 2 : 3;
        return rarity;
    }

    namespace {
        std::function<std::vector<std::string>(const HudItem&)>& Extender() {
            static std::function<std::vector<std::string>(const HudItem&)> extender;
            return extender;
        }
    }

    void SetTooltipExtender(std::function<std::vector<std::string>(const HudItem&)> extender) {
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
            const double base = kind == "sword" ? 4 : kind == "axe" ? 3 : kind == "pickaxe" ? 2 : kind == "shovel" ? 1 : -1;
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
            if (r1122 && (shortName.starts_with("netherite_") || shortName == "trident" || shortName == "mace" ||
                          shortName == "turtle_helmet"))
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
                    lines.push_back({"+" + Num(attr.knockback * 10.0) + " Knockback Resistance", kBlue, false});
            }
            return true;
        }
    }

    void SetTooltipJavaProtocol(int protocol) {
        TooltipProtocol() = protocol;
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

        for (const auto& [id, level] : item.enchants) {
            const int displayId = javaEdition ? JavaDisplayIndex(id) : id;
            // Sweeping Edge is exclusive to the Java tooltip list.
            const int count = static_cast<int>(std::size(kEnchants)) - (javaEdition ? 0 : 1);
            if (displayId < 0 || displayId >= count)
                continue;
            const Enchant& e = kEnchants[displayId];
            std::string text = e.name;
            if (!(level == 1 && e.maxLevel == 1))
                text += " " + Roman(level);
            lines.push_back({text, e.curse ? 0xFF5555u : 0xAAAAAAu, false});
        }
        for (const std::string& l : item.lore)
            lines.push_back({l, 0xAA00AA, !explicitStyle(l)});

        Attr attr{};
        if (javaEdition && AddJavaAttributeLines(lines, item, shortName, TooltipProtocol())) {
            // Version-specific Java layout already added.
        } else if (Attributes(shortName, attr)) {
            lines.push_back({"", 0xFFFFFF, false});
            lines.push_back({SlotLabel(attr.slot), 0xAAAAAA, false});
            if (attr.damage > 0)
                lines.push_back({Num(attr.damage) + " " + std::string("Attack Damage"), 0x00AA00, false});
            if (attr.speed > 0 && !javaEdition)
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
        if (const auto& extend = Extender())
            for (std::string& text : extend(item))
                lines.push_back({std::move(text), 0xAAAAAA, false});
        return lines;
    }

    namespace {
        int gTipW = 0, gTipH = 0;
    }

    void PlaceTooltip(int mouseX, int mouseY, int guiW, int guiH, int& x, int& y) {
        x = mouseX + 12;
        y = mouseY - 12;
        if (x + gTipW > guiW)
            x = std::max(4, mouseX - 12 - gTipW);
        if (y + gTipH > guiH)
            y = std::max(4, guiH - gTipH - 4);
        if (y < 4)
            y = 4;
    }

    void AddTooltip(SceneBuilder& b, const std::vector<TooltipLine>& input, int mouseX, int mouseY, int guiW,
                    int guiH) {
        std::vector<TooltipLine> lines;
        for (const TooltipLine& l : input) {
            size_t start = 0;
            for (;;) {
                const size_t nl = l.text.find('\n', start);
                TooltipLine part = l;
                part.text = l.text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
                while (!part.text.empty() && part.text.back() == '\r')
                    part.text.pop_back();
                lines.push_back(std::move(part));
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
        }
        if (lines.empty())
            return;
        const McFont& font = McFont::Instance();
        {
            const float maxW =
                static_cast<float>(std::max(120, std::min(guiW - 24, std::max(200, guiW / 2))));
            std::vector<TooltipLine> wrapped;
            for (TooltipLine& l : lines) {
                if (font.Width(l.text, 1.0f) <= maxW) {
                    wrapped.push_back(std::move(l));
                    continue;
                }
                std::string codes, current, carried;
                size_t i = 0;
                const auto flush = [&] {
                    TooltipLine part = l;
                    part.text = current;
                    wrapped.push_back(std::move(part));
                    current = carried;
                };
                while (i < l.text.size()) {
                    size_t j = l.text.find(' ', i);
                    if (j == std::string::npos)
                        j = l.text.size();
                    const std::string word = l.text.substr(i, j - i);
                    const std::string trial =
                        current.empty() || current == carried ? current + word : current + " " + word;
                    if (!current.empty() && current != carried && font.Width(trial, 1.0f) > maxW) {
                        carried = codes;
                        flush();
                        current = carried + word;
                    } else {
                        current = trial;
                    }
                    for (size_t k = 0; k + 1 < word.size(); k++) {
                        const bool sect = static_cast<unsigned char>(word[k]) == 0xC2 &&
                                          k + 2 < word.size() &&
                                          static_cast<unsigned char>(word[k + 1]) == 0xA7;
                        if (sect) {
                            const char code =
                                static_cast<char>(std::tolower(static_cast<unsigned char>(word[k + 2])));
                            const std::string token = word.substr(k, 3);
                            if (code == 'r' || (code >= '0' && code <= '9') || (code >= 'a' && code <= 'f'))
                                codes = code == 'r' ? std::string() : token;
                            else
                                codes += token;
                            k += 2;
                        }
                    }
                    i = j + 1;
                }
                if (!current.empty() && current != carried)
                    flush();
            }
            lines = std::move(wrapped);
        }
        int widest = 0;
        for (const TooltipLine& l : lines)
            widest = std::max(widest, static_cast<int>(font.Width(l.text, 1.0f)));
        const int estW = widest + 10;
        const int estH = static_cast<int>(lines.size()) * 10 + (lines.size() > 1 ? 2 : 0) + 8;
        gTipW = estW;
        gTipH = estH;
        int x, y;
        PlaceTooltip(mouseX, mouseY, guiW, guiH, x, y);
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(estW),
                   static_cast<float>(estH), {}, "tip", "40");
        SceneNode& border = kit::Image(b, 0, 0, static_cast<float>(estW), static_cast<float>(estH),
                                       "textures/ui/purpleBorder", "1");
        border.nine = "4 4 4 4";
        border.cls = "tipb";
        kit::Begin(b, 5, 4, static_cast<float>(estW - 10), 0, "txt", {}, "2");
        char color[16];
        for (size_t i = 0; i < lines.size(); i++) {
            const TooltipLine& l = lines[i];
            std::snprintf(color, sizeof color, "#%06X", l.color & 0xFFFFFFu);
            std::vector<SceneRun> runs = kit::Formatted(l.text, color);
            if (l.italic)
                for (SceneRun& run : runs)
                    run.style = "italic";
            const float ly = static_cast<float>(i) * 10.0f + (i > 0 && lines.size() > 1 ? 2.0f : 0.0f);
            kit::Label(b, 0, ly, static_cast<float>(estW - 10), "ln", std::move(runs));
        }
        b.End();
        b.End();
    }
}
