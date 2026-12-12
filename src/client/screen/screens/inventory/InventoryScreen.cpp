#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "util/Resources.hpp"

#include "client/systems/model/EffectData.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/UiSprite.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/ui/TextFieldRuns.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>
#include <cstdlib>
#include <cstdio>

namespace perlin::ui {
    int InventoryAddrFromId(const std::string& id) {
        if (id == "off")
            return kInvAddrOffhand;
        if (id == "co")
            return kInvAddrOutput;
        if (id.size() < 2 || !std::isdigit(static_cast<unsigned char>(id[1])))
            return -1;
        const int v = std::atoi(id.c_str() + 1);
        if (id[0] == 's' && v >= 0 && v < 36)
            return v;
        if (id[0] == 'a' && v >= 0 && v < 4)
            return kInvAddrArmor + v;
        if (id[0] == 'c' && v >= 0 && v < 4)
            return kInvAddrCraft + v;
        if (id[0] == 'w' && v >= 0 && v < 9)
            return kInvAddrWork + v;
        if (id[0] == 'k' && v >= 0 && v < 54)
            return kInvAddrChest + v;
        if (id[0] == 'h' && v >= 0 && v < 17)
            return kInvAddrHorse + v;
        return -1;
    }

    namespace {
        thread_local int gJavaKind = -1;
        thread_local bool gBrewingFuelSlot = false;
        // Container slot positions of the Java 1.8.9 screens (slot display position - 1).
        bool JavaSlotPos(int kind, int addr, int& x, int& y) {
            if (kind < 0)
                return false;
            if (addr < 36) {
                if (kind == kJavaHopper) {
                    x = 7 + (addr % 9) * 18;
                    y = addr < 9 ? 108 : 50 + ((addr - 9) / 9) * 18;
                    return true;
                }
                if (kind == kJavaBeacon) {
                    x = 35 + (addr % 9) * 18;
                    y = addr < 9 ? 194 : 136 + ((addr - 9) / 9) * 18;
                    return true;
                }
                x = 7 + (addr % 9) * 18;
                y = addr < 9 ? 141 : 83 + ((addr - 9) / 9) * 18;
                return true;
            }
            if (addr < kInvAddrChest)
                return false;
            const int c = addr - kInvAddrChest;
            if (const auto* menu = java::WorkstationFor(static_cast<java::WindowKind>(kind))) {
                if (c >= menu->slots || menu->kind == java::WindowKind::Lectern)
                    return false;

                const auto [left, top] = menu->positions[c];
                x = left - 1;
                y = top - 1;
                return true;
            }

            switch (kind) {
            case kJavaHopper:
                x = 43 + c * 18;
                y = 19;
                return true;
            case kJavaDispenser:
                x = 61 + (c % 3) * 18;
                y = 16 + (c / 3) * 18;
                return true;
            case kJavaBrewing: {
                static const int legacy[4][2] = {{55, 50}, {78, 57}, {101, 50}, {78, 16}};
                static const int modern[5][2] = {{55, 50}, {78, 57}, {101, 50}, {78, 16}, {16, 16}};
                x = gBrewingFuelSlot ? modern[std::min(c, 4)][0] : legacy[std::min(c, 3)][0];
                y = gBrewingFuelSlot ? modern[std::min(c, 4)][1] : legacy[std::min(c, 3)][1];
                return true;
            }
            case kJavaEnchanting:
                x = c == 0 ? 14 : 34;
                y = 46;
                return true;
            case kJavaAnvil:
                x = c == 0 ? 26 : c == 1 ? 75 : 133;
                y = 46;
                return true;
            case kJavaBeacon:
                x = 135;
                y = 109;
                return true;
            case kJavaVillager:
                x = c == 0 ? 35 : c == 1 ? 61 : 119;
                y = 36;
                return true;
            case kJavaHorse:
                if (c < 2) {
                    x = 7;
                    y = c == 0 ? 17 : 35;
                } else {
                    x = 79 + ((c - 2) % 5) * 18;
                    y = 17 + ((c - 2) / 5) * 18;
                }
                return true;
            default:
                return false;
            }
        }
    }

    int InventoryPanelW(const InventoryView& v) {
        return v.javaKind == kJavaBeacon ? 230 : kInvPanelW;
    }

    int InventoryPanelX(const InventoryView& v, int guiW) {
        return (guiW - InventoryPanelW(v)) / 2 + (CraftingBookOpen(v) ? 77 : 0);
    }

    int InventoryPanelH(const InventoryView& v) {
        if (v.javaKind == kJavaHopper)
            return 133;
        if (v.javaKind == kJavaBeacon)
            return 219;
        if (v.javaKind >= 0)
            return kInvPanelH;
        return v.chestRows > 0 ? 114 + v.chestRows * 18 : kInvPanelH;
    }

    void InventorySlotPos(int addr, int& x, int& y, bool workbench, int chestRows) {
        x = y = 0;
        if (JavaSlotPos(gJavaKind, addr, x, y))
            return;
        if (addr >= kInvAddrChest && chestRows < 0) {
            const int c = addr - kInvAddrChest;
            x = c == 2 ? 115 : 55;
            y = c == 0 ? 16 : c == 1 ? 52 : 34;
            return;
        }
        if (addr >= kInvAddrChest) {
            const int c = addr - kInvAddrChest;
            x = 7 + (c % 9) * 18;
            y = 17 + (c / 9) * 18;
            return;
        }
        if (chestRows > 0 && addr < 36) {
            x = 7 + (addr % 9) * 18;
            y = addr < 9 ? chestRows * 18 + 88 : chestRows * 18 + 30 + ((addr - 9) / 9) * 18;
            return;
        }
        if (addr >= kInvAddrHorse) {
            const int h = addr - kInvAddrHorse;
            if (h == 0) {
                x = 7;
                y = 17;
            } else if (h == 1) {
                x = 7;
                y = 35;
            } else {
                x = 79 + ((h - 2) % 5) * 18;
                y = 17 + ((h - 2) / 5) * 18;
            }
            return;
        }
        if (addr >= kInvAddrWork) {
            x = 29 + ((addr - kInvAddrWork) % 3) * 18;
            y = 16 + ((addr - kInvAddrWork) / 3) * 18;
            return;
        }
        if (addr == kInvAddrOutput && workbench) {
            x = 123;
            y = 34;
            return;
        }
        if (addr < 9) {
            x = 7 + addr * 18;
            y = 141;
        } else if (addr < 36) {
            x = 7 + ((addr - 9) % 9) * 18;
            y = 83 + ((addr - 9) / 9) * 18;
        } else if (addr < 40) {
            x = 7;
            y = 7 + (addr - 36) * 18;
        } else if (addr == kInvAddrOffhand) {
            x = 76;
            y = 61;
        } else if (addr < kInvAddrOutput) {
            x = 97 + ((addr - kInvAddrCraft) % 2) * 18;
            y = 17 + ((addr - kInvAddrCraft) / 2) * 18;
        } else {
            x = 153;
            y = 27;
        }
    }

    namespace {
        void Chrome(SceneBuilder& b, bool workbench, bool horse = false, int chestRows = 0,
                    int furnace = -1) {
            if (furnace >= 0) {
                AddSprite(b,
                          furnace == 1   ? "ui_blast_furnace.png"
                          : furnace == 2 ? "ui_smoker.png"
                                         : "ui_furnace.png",
                          0, 0, 176, 166, 0, 0);
                return;
            }
            if (chestRows > 0) {
                const int top = 17 + chestRows * 18;
                AddSprite(b, "ui_chest.png", 0, 0, 176, top, 0, 0);
                AddSprite(b, "ui_chest.png", 0, 126, 176, 96, 0, top);
                return;
            }
            if (horse) {
                AddSprite(b, "ui_horse.png", 0, 0, 176, 166, 0, 0);
                return;
            }
            AddSprite(b, workbench ? "ui_crafting_table.png" : "ui_inventory.png", 0, 0, 176, 166, 0, 0);
        }

        void Cell(SceneBuilder& b, const std::string& id, int px, int py, int addr, const HudItem& item,
                  bool workbench, int chestRows = 0, const HudItem* preview = nullptr) {
            int x, y;
            InventorySlotPos(addr, x, y, workbench, chestRows);
            BeginSlot(b, id, px + x, py + y);
            if (java::WorkstationFor(static_cast<java::WindowKind>(gJavaKind)))
                AddSprite(b, "ui_horse_slot.png", 0, 0, 18, 18, 0, 0);

            if (addr == kInvAddrHorse || addr == kInvAddrHorse + 1) {
                AddSprite(b, "ui_horse_slot.png", 0, 0, 18, 18, 0, 0);
                if (item.Empty())
                    AddSprite(b, "ui_horse_icons.png", (addr - kInvAddrHorse) * 16, 0, 16, 16, 1, 1);
            }
            // The legacy brewing background does not have a fuel slot. Draw
            // the extra slot over it until the modern asset profile is loaded.
            if (gBrewingFuelSlot && gJavaKind == kJavaBrewing && addr == kInvAddrChest + 4)
                AddSprite(b, "ui_horse_slot.png", 0, 0, 18, 18, 0, 0);
            if (item.Empty() &&
                ((addr >= kInvAddrArmor && addr < kInvAddrOffhand) || addr == kInvAddrOffhand)) {
                const int icon = addr == kInvAddrOffhand ? 4 : addr - kInvAddrArmor;
                AddSprite(b, "ui_slot_icons.png", icon * 16, 0, 16, 16, 1, 1);
            }
            if (preview && !preview->Empty() && item.Empty()) {
                kit::Rect(b, 1, 1, 16, 16, "#ff000030", "3");
                AddSlotItem(b, *preview, -1, 10);
                kit::Rect(b, 1, 1, 16, 16, "#ffffff30", "5");
            } else {
                AddSlotItem(b, item, -1, 10);
            }

            EndSlot(b);
        }

        void Label(SceneBuilder& b, int x, int y, const std::string& text, const std::string& z) {
            kit::Label(b, static_cast<float>(x), static_cast<float>(y), 0, "label", kit::Plain(text), z);
        }
    }

    void BeginSlot(SceneBuilder& b, const std::string& id, int x, int y) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), 18, 18, "slot", id, "2");
    }

    void AddSlotItem(SceneBuilder& b, const HudItem& item, int countX, int countY) {
        if (item.Empty())
            return;
        SceneNode& node = kit::Item(b, 1, 1, 16, 16, item.Key(), "4");
        if (item.enchanted)
            node.glint = "1";
        if (item.count > 1)
            kit::Label(b, static_cast<float>(countX), static_cast<float>(countY), 19, "cnt",
                       kit::Plain(std::to_string(item.count)), "6");
    }

    void EndSlot(SceneBuilder& b) {
        kit::Box(b, 1, 1, 16, 16, "hl", {}, "5");
        b.End();
    }

    void AddEffectsPanel(SceneBuilder& b, const std::vector<HudEffect>& effects, int x, int y, int guiW) {
        if (effects.empty())
            return;
        const int space = guiW - x;
        if (space < 32)
            return;
        const bool wide = space >= 120;
        const int count = static_cast<int>(effects.size());
        const int gap = count > 5 ? 132 / (count - 1) : 33;
        for (int i = 0; i < count; i++) {
            const HudEffect& e = effects[static_cast<size_t>(i)];
            EffectInfo info;
            if (!GetEffectInfo(e.id, info))
                continue;
            const int ey = y + i * gap;
            const int w = wide ? 120 : 32;
            kit::Begin(b, static_cast<float>(x), static_cast<float>(ey), static_cast<float>(w), 32, "fx", {},
                       "2");
            SceneNode& back =
                kit::Image(b, 0, 0, static_cast<float>(w), 32,
                           std::string("mcres:") + (e.ambient ? "ui_inv_effect_background_ambient.png"
                                                              : "ui_inv_effect_background.png"),
                           "1");
            back.nine = "4 4 4 4";
            kit::Image(b, 7, 7, 18, 18, "mcres:effect_" + std::string(info.texture) + ".png", "3");
            if (wide) {
                kit::Label(b, 28, 6, 0, "fxn", kit::Plain(EffectLabel(e)), "4");
                kit::Label(b, 28, 16, 0, "fxd", kit::Plain(EffectDuration(e)), "4");
            }
            b.End();
        }
    }

    namespace {
        const char* JavaChrome(int kind) {
            switch (kind) {
            case kJavaHopper:
                return "ui_hopper.png";
            case kJavaDispenser:
                return "ui_dispenser.png";
            case kJavaBrewing:
                return "ui_brewing.png";
            case kJavaEnchanting:
                return "ui_enchanting.png";
            case kJavaAnvil:
                return "ui_anvil.png";
            case kJavaBeacon:
                return "ui_beacon.png";
            case kJavaVillager:
                return "ui_villager189.png";
            default:
                return "ui_horse.png";
            }
        }
        void Text(SceneBuilder& b, int x, int y, const std::string& formatted, const std::string& z = "3",
                  const std::string& id = {}) {
            SceneNode& n = kit::Label(b, static_cast<float>(x), static_cast<float>(y), 0, "label",
                                      kit::Formatted(formatted), z);
            if (!id.empty())
                n.id = id;
        }
        void MenuButton(SceneBuilder& b, int x, int y, int width, const std::string& id,
                        const std::string& label, bool selected = false) {
            kit::Begin(b, x, y, width, 14, "slot", id, "5");
            kit::Rect(b, 0, 0, width, 14, "#454545", "1");
            kit::Rect(b, 1, 1, width - 2, 12, selected ? "#afdc92" : "#dedede", "2");
            Label(b, 3, 3, label, "3");
            kit::Box(b, 1, 1, width - 2, 12, "hl", {}, "4");
            b.End();
        }

        void Lectern(SceneBuilder& b, const InventoryView& v, int px, int py) {
            const auto& controls = v.java.controls;
            const int page = v.java.property[0];

            if (controls.pages > 0) {
                const auto number = std::to_string(page + 1) + " / " + std::to_string(controls.pages);
                Label(b, px + 112, py + 8, number, "3");
            }

            int y = py + 20;
            for (const auto& line : v.lecternLines) {
                if (y + 9 > py + 140)
                    break;

                Text(b, px + 14, y, line);
                y += 9;
            }

            if (page > 0)
                MenuButton(b, px + 12, py + 144, 14, "menu:previous", "<");

            if (page + 1 < controls.pages)
                MenuButton(b, px + 150, py + 144, 14, "menu:next", ">");

            if (controls.mayTakeBook)
                MenuButton(b, px + 39, py + 144, 98, "menu:take",
                           i18n::TrOr("lectern.take_book", "Take Book"));
        }

        std::string ChoiceLabel(const java::v763::MenuChoice& choice) {
            auto name = choice.label;
            if (name.starts_with("minecraft:"))
                name.erase(0, 10);

            const auto key = "block.minecraft." + name;
            if (i18n::Lang::Get().Has(key))
                return i18n::Tr(key);

            std::ranges::replace(name, '_', ' ');
            if (!name.empty())
                name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())));

            return name;
        }

        void MenuChoices(SceneBuilder& b, const InventoryView& v, int px, int py) {
            const auto& choices = v.java.controls.choices;
            const int first = v.menuPage * kMenuRows;
            const int end = std::min(first + kMenuRows, static_cast<int>(choices.size()));

            for (int i = first; i < end; ++i) {
                auto label = ChoiceLabel(choices[i]);
                if (label.size() > 13) {
                    size_t length = 11;
                    while (length && (static_cast<unsigned char>(label[length]) & 0xc0) == 0x80)
                        --length;

                    label = label.substr(0, length) + "..";
                }

                MenuButton(b, px + 51, py + 20 + (i - first) * 15, 86, "menu:choice:" + std::to_string(i),
                           label, v.java.property[0] == i);
            }

            if (first > 0)
                MenuButton(b, px + 139, py + 16, 14, "menu:back", "<");

            if (size_t(end) < choices.size())
                MenuButton(b, px + 154, py + 16, 14, "menu:more", ">");
        }

        void JavaContainer(SceneBuilder& b, const InventoryView& v, int px, int py) {
            const auto& j = v.java;
            const auto* menu = java::WorkstationFor(static_cast<java::WindowKind>(v.javaKind));
            if (menu && menu->kind == java::WindowKind::Lectern) {
                Lectern(b, v, px, py);
                return;
            }

            if (!j.controls.choices.empty())
                MenuChoices(b, v, px, py);

            const int slots = menu                            ? menu->slots
                              : v.javaKind == kJavaHopper     ? 5
                              : v.javaKind == kJavaDispenser  ? 9
                              : v.javaKind == kJavaBrewing    ? (gBrewingFuelSlot ? 5 : 4)
                              : v.javaKind == kJavaEnchanting ? 2
                              : v.javaKind == kJavaBeacon     ? 1
                              : v.javaKind == kJavaHorse      ? std::min(17, 2 + (j.horseChest ? 15 : 0))
                                                              : 3;
            for (int i = 0; i < slots; i++) {
                if (v.javaKind == kJavaHorse && i == 1 && !j.horseArmor)
                    continue;
                Cell(b, "k" + std::to_string(i), px, py, kInvAddrChest + i,
                     v.chestItems[static_cast<size_t>(i)], false, 1);
            }
            const std::string title = v.title;
            switch (v.javaKind) {
            case kJavaBrewing: {
                const int brew = j.property[0];
                const int h =
                    brew > 0 ? static_cast<int>(28.0f * (1.0f - static_cast<float>(brew) / 400.0f)) : 0;
                if (h > 0) {
                    kit::Begin(b, static_cast<float>(px + 97), static_cast<float>(py + 16), 9,
                               static_cast<float>(h), {}, {}, "3");
                    AddSprite(b, "ui_brew_progress.png", 0, 0, 9, h, 0, 0);
                    b.End();
                }
                Text(b, px + 88 - static_cast<int>(title.size()) * 3, py + 6, title);
                break;
            }
            case kJavaEnchanting: {
                Text(b, px + 12, py + 5, title);
                for (int k = 0; k < 3; k++) {
                    const int level = j.property[k];
                    const int sy = level <= 0 ? 19 : j.enchantOk[static_cast<size_t>(k)] ? 0 : 19;
                    kit::Begin(b, static_cast<float>(px + 60), static_cast<float>(py + 14 + 19 * k), 108, 19,
                               "eb", "en" + std::to_string(k), "3");
                    AddSprite(b, "ui_ench_slots.png", 0, sy, 108, 19, 0, 0);
                    if (level > 0) {
                        AddSprite(b, "ui_ench_levels.png",
                                  (j.enchantOk[static_cast<size_t>(k)] ? 0 : 48) + 16 * k, 0, 16, 16, 1, 1);
                        const std::string n = std::to_string(level);
                        Text(b, 106 - static_cast<int>(n.size()) * 6, 9,
                             std::string(j.enchantOk[static_cast<size_t>(k)] ? "\xC2\xA7"
                                                                               "a"
                                                                             : "\xC2\xA7"
                                                                               "2") +
                                 n,
                             "4");
                    }
                    b.End();
                }
                break;
            }
            case kJavaAnvil: {
                Text(b, px + 60, py + 6, title);
                kit::Begin(b, static_cast<float>(px + 59), static_cast<float>(py + 20), 110, 16, "af", "af",
                           "3");
                AddSprite(b, "ui_anvil_field.png", 0, j.anvilEnabled ? 0 : 16, 110, 16, 0, 0);
                b.End();
                kit::Label(b, static_cast<float>(px + 62), static_cast<float>(py + 24), 0, "label",
                           TextFieldRuns(j.anvilText, j.anvilFocused), "4");
                if (j.anvilCost > 0) {
                    std::string text = "\xC2\xA7"
                                       "a" +
                                       i18n::TrOr("container.repair.cost", "Enchantment Cost: %1$s");
                    if (const size_t at = text.find("%1$s"); at != std::string::npos)
                        text.replace(at, 4, std::to_string(j.anvilCost));
                    else if (const size_t at2 = text.find("%s"); at2 != std::string::npos)
                        text.replace(at2, 2, std::to_string(j.anvilCost));
                    bool show = true;
                    if (j.anvilCost >= 40 && !j.creative)
                        text = "\xC2\xA7"
                               "c" +
                               i18n::TrOr("container.repair.expensive", "Too Expensive!");
                    else if (!j.anvilHasOutput)
                        show = false;
                    else if (!j.anvilCanTake)
                        text = "\xC2\xA7"
                               "c" +
                               text.substr(3);
                    if (show)
                        Text(b, px + 168 - static_cast<int>(text.size() - 3) * 6, py + 69, text, "4");
                }
                if ((!v.chestItems[0].Empty() || !v.chestItems[1].Empty()) && !j.anvilHasOutput) {
                    kit::Begin(b, static_cast<float>(px + 99), static_cast<float>(py + 45), 28, 21, {}, {},
                               "3");
                    AddSprite(b, "ui_anvil_error.png", 0, 0, 28, 21, 0, 0);
                    b.End();
                }
                break;
            }
            case kJavaBeacon: {
                Text(b, px + 62 - 30, py + 10,
                     "\xC2\xA7"
                     "7" +
                         i18n::TrOr("block.minecraft.beacon.primary", "Primary Power"),
                     "3");
                Text(b, px + 169 - 36, py + 10,
                     "\xC2\xA7"
                     "7" +
                         i18n::TrOr("block.minecraft.beacon.secondary", "Secondary Power"),
                     "3");
                for (const auto& btn : j.beacon) {
                    kit::Begin(b, static_cast<float>(px + btn.x), static_cast<float>(py + btn.y), 22, 22,
                               "bb", "bb" + std::to_string(btn.id), "3");
                    AddSprite(b, "ui_beacon_buttons.png",
                              !btn.enabled   ? 22
                              : btn.selected ? 66
                                             : 0,
                              0, 22, 22, 0, 0);
                    EffectInfo info;
                    if (GetEffectInfo(btn.effect, info))
                        kit::Image(b, 2, 2, 18, 18, "mcres:effect_" + std::string(info.texture) + ".png",
                                   "4");
                    b.End();
                }
                kit::Begin(b, static_cast<float>(px + 164), static_cast<float>(py + 107), 22, 22, "bb", "bc",
                           "3");
                AddSprite(b, "ui_beacon_buttons.png", j.beaconConfirm ? 0 : 22, 0, 22, 22, 0, 0);
                AddSprite(b, "ui_beacon_marks.png", 0, 0, 18, 18, 2, 2);
                b.End();
                kit::Begin(b, static_cast<float>(px + 190), static_cast<float>(py + 107), 22, 22, "bb", "bx",
                           "3");
                AddSprite(b, "ui_beacon_buttons.png", 0, 0, 22, 22, 0, 0);
                AddSprite(b, "ui_beacon_marks.png", 18, 0, 18, 18, 2, 2);
                b.End();
                return;
            }
            case kJavaVillager: {
                Text(b, px + 88 - static_cast<int>(title.size()) * 3, py + 6, title);
                if (j.tradeIndex >= 0 && j.tradeIndex < static_cast<int>(j.trades.size())) {
                    const auto& t = j.trades[static_cast<size_t>(j.tradeIndex)];
                    const auto ghost = [&](const GameSession::ItemStackInfo& info, int x, const char* id) {
                        HudItem item = perlin::ToHudItem(info);
                        if (item.Empty())
                            return;
                        kit::Begin(b, static_cast<float>(px + x), static_cast<float>(py + 17), 18, 18, "slot",
                                   id, "3");
                        AddSlotItem(b, item, -1, 10);
                        b.End();
                    };
                    ghost(t.buy, 35, "tb");
                    if (t.hasSecond)
                        ghost(t.second, 61, "ts");
                    ghost(t.sell, 119, "tr");
                    if (t.disabled) {
                        kit::Begin(b, static_cast<float>(px + 83), static_cast<float>(py + 35), 28, 21, {},
                                   "tx", "4");
                        AddSprite(b, "ui_villager_x.png", 0, 0, 28, 21, 0, 0);
                        b.End();
                    }
                }
                const auto arrow = [&](const char* id, int x, int rest, int hover, bool enabled) {
                    if (!enabled)
                        return;
                    kit::Begin(b, static_cast<float>(px + x), static_cast<float>(py + 17), 12, 17, "pg", id,
                               "6");
                    AddSprite(b, "ui_recipe_pages.png", rest, 0, 12, 17, 0, 0);
                    kit::Begin(b, 0, 0, 0, 0, "ph");
                    AddSprite(b, "ui_recipe_pages.png", hover, 0, 12, 17, 0, 0);
                    b.End();
                    b.End();
                };
                arrow("tp", 17, 0, 12, j.tradeIndex > 0);
                arrow("tn", 147, 24, 36, j.tradeIndex < static_cast<int>(j.trades.size()) - 1);
                break;
            }
            default:
                Text(b, px + 8, py + 6, title);
                break;
            }
            Text(b, px + 8, py + (v.javaKind == kJavaHopper ? 40 : 72), i18n::Tr("container.inventory"));
        }
    }

    SceneDoc BuildInventoryScreen(const InventoryView& v, int guiW, int guiH) {
        gJavaKind = v.javaKind;
        gBrewingFuelSlot = v.java1122 || v.java1201;
        struct Restore {
            ~Restore() {
                gJavaKind = -1;
            }
        } restore;
        const int px = InventoryPanelX(v, guiW), py = (guiH - InventoryPanelH(v)) / 2;
        const bool wb = v.workbench;
        const int rows = v.chestRows;
        SceneDoc doc;
        SceneBuilder slots(doc.scene.lists["slots"]);
        const int labelX = px + (v.furnace >= 0        ? 88 - static_cast<int>(v.title.size()) * 3
                                 : v.horse || rows > 0 ? 8
                                 : wb                  ? 28
                                                       : 97);
        const int labelY = py + (v.furnace >= 0 || v.horse || rows > 0 ? 6 : wb ? 6 : 8);
        if (v.javaKind < 0)
            kit::Label(slots, static_cast<float>(labelX), static_cast<float>(labelY), 0, "label",
                       kit::Formatted(v.title.empty() ? i18n::Tr(v.horse ? "entity.minecraft.horse"
                                                                         : "container.crafting")
                                                      : v.title),
                       "3");
        if (v.javaKind >= 0) {
            JavaContainer(slots, v, px, py);
        } else if (v.furnace >= 0) {
            for (int i = 0; i < 3; i++)
                Cell(slots, "k" + std::to_string(i), px, py, kInvAddrChest + i,
                     v.chestItems[static_cast<size_t>(i)], false, -1);
            const int flame = static_cast<int>(std::ceil(v.burn * 13.0f));
            if (flame > 0) {
                kit::Begin(slots, static_cast<float>(px + 56), static_cast<float>(py + 36 + 14 - flame), 14,
                           static_cast<float>(flame), {}, {}, "3");
                AddSprite(slots, "ui_furnace_progress.png", 0, 14 - flame, 14, flame, 0, 0);
                slots.End();
            }
            const int arrow = static_cast<int>(std::floor(v.cook * 24.0f));
            if (arrow > 0) {
                kit::Begin(slots, static_cast<float>(px + 79), static_cast<float>(py + 34),
                           static_cast<float>(arrow), 16, {}, {}, "3");
                AddSprite(slots, "ui_furnace_progress.png", 0, 14, arrow, 16, 0, 0);
                slots.End();
            }
            Label(slots, px + 8, py + 72, i18n::Tr("container.inventory"), "3");
        } else if (rows > 0) {
            for (int i = 0; i < std::min(rows * 9, v.chestSlotCount); i++)
                Cell(slots, "k" + std::to_string(i), px, py, kInvAddrChest + i,
                     v.chestItems[static_cast<size_t>(i)], false, rows);
            Label(slots, px + 8, py + rows * 18 + 20, i18n::Tr("container.inventory"), "3");
        } else if (v.horse) {
            Cell(slots, "h0", px, py, kInvAddrHorse, v.horseItems[0], false);
            Cell(slots, "h1", px, py, kInvAddrHorse + 1, v.horseItems[1], false);
            if (v.horseChest > 0) {
                kit::Begin(slots, static_cast<float>(px + 79), static_cast<float>(py + 17), 90, 54, {}, {},
                           "1");
                AddSprite(slots, "ui_horse_chest.png", 0, 0, 90, 54, 0, 0);
                slots.End();
                for (int i = 0; i < std::min(v.horseChest, 15); i++)
                    Cell(slots, "h" + std::to_string(i + 2), px, py, kInvAddrHorse + 2 + i,
                         v.horseItems[static_cast<size_t>(i + 2)], false);
            }
            Label(slots, px + 8, py + 72, i18n::Tr("container.inventory"), "3");
        } else if (!wb) {
            for (int i = 0; i < 4; i++)
                Cell(slots, "a" + std::to_string(i), px, py, kInvAddrArmor + i,
                     v.armor[static_cast<size_t>(i)], wb);
            if (!v.javaEdition || v.java1122 || v.java1201)
                Cell(slots, "off", px, py, kInvAddrOffhand, v.offhand, wb);
            for (int i = 0; i < 4; i++)
                Cell(slots, "c" + std::to_string(i), px, py, kInvAddrCraft + i,
                     v.craft[static_cast<size_t>(i)], wb, 0, &v.recipePreview[i + 1]);
        } else {
            for (int i = 0; i < 9; i++)
                Cell(slots, "w" + std::to_string(i), px, py, kInvAddrWork + i, v.work[static_cast<size_t>(i)],
                     wb, 0, &v.recipePreview[i + 1]);
        }
        if (!v.horse && rows == 0 && v.furnace < 0 && v.javaKind < 0)
            Cell(slots, "co", px, py, kInvAddrOutput, v.output, wb, 0, &v.recipePreview[0]);
        const auto* menu = java::WorkstationFor(static_cast<java::WindowKind>(v.javaKind));
        const bool lectern = menu && menu->kind == java::WindowKind::Lectern;
        if (!lectern) {
            for (int i = 0; i < 36; i++)
                Cell(slots, "s" + std::to_string(i), px, py, i, v.slots[static_cast<size_t>(i)], wb, rows);
        }

        SceneBuilder chrome(doc.scene.lists["chrome"]);
        if (menu) {
            kit::Rect(chrome, 0, 0, kInvPanelW, kInvPanelH, "#161616");
            kit::Rect(chrome, 1, 1, kInvPanelW - 2, kInvPanelH - 2, "#ffffff");
            kit::Rect(chrome, 3, 3, kInvPanelW - 4, kInvPanelH - 4, "#555555");
            kit::Rect(chrome, 3, 3, kInvPanelW - 6, kInvPanelH - 6, lectern ? "#f6e8c5" : "#c6c6c6");
        } else if (v.javaKind >= 0)
            AddSprite(chrome, JavaChrome(v.javaKind), 0, 0, InventoryPanelW(v), InventoryPanelH(v), 0, 0);
        else
            Chrome(chrome, wb, v.horse, rows, v.furnace);

        const int bx = (guiW - 147) / 2 - 86;
        SceneBuilder book(doc.scene.lists["book"]);
        if (CraftingBookOpen(v)) {
            kit::Begin(book, static_cast<float>(bx), static_cast<float>(py), 147, 166, {}, "bookpanel", "2");
            AddSprite(book, "ui_recipe_book.png", 0, 0, 147, 166, 0, 0);
            book.End();
            for (size_t n = 0; n < v.recipes.size(); n++) {
                const RecipeCard& c = v.recipes[n];
                const int cx = bx + 11 + static_cast<int>(n % kBookCols) * 25,
                          cy = py + 31 + static_cast<int>(n / kBookCols) * 25;
                kit::Begin(book, static_cast<float>(cx), static_cast<float>(cy), 25, 25, "rc",
                           "r" + std::to_string(n), "3");
                AddSprite(book, "ui_recipe_slots.png", c.craftable ? 0 : 25, 0, 25, 25, 0, 0);
                kit::Item(book, 4, 4, 16, 16, c.out.Key(), "4");
                if (c.out.count > 1)
                    kit::Label(book, 3, 13, 19, "cnt", kit::Plain(std::to_string(c.out.count)), "6");
                book.End();
            }
            const auto page = [&](const char* id, int x, int rest, int hover) {
                kit::Begin(book, static_cast<float>(x), static_cast<float>(py + 137), 12, 17, "pg", id, "6");
                AddSprite(book, "ui_recipe_pages.png", rest, 0, 12, 17, 0, 0);
                kit::Begin(book, 0, 0, 0, 0, "ph");
                AddSprite(book, "ui_recipe_pages.png", hover, 0, 12, 17, 0, 0);
                book.End();
                book.End();
            };
            if (v.bookPage > 0)
                page("rp", bx + 38, 0, 12);
            if (v.bookPage + 1 < v.bookPages)
                page("rn", bx + 93, 24, 36);
            Label(book, bx + 54, py + 141,
                  std::to_string(v.bookPage + 1) + "/" + std::to_string(std::max(1, v.bookPages)), "6");
        }
        const int btnX = wb ? px + 5 : px + 104, btnY = wb ? py + 34 : py + 61;
        SceneBuilder bookButton(doc.scene.lists["bookbutton"]);
        if (SupportsCraftingBook(v)) {
            kit::Begin(bookButton, static_cast<float>(btnX), static_cast<float>(btnY), 20, 18, "rbtn", "rb",
                       "6");
            kit::Begin(bookButton, 0, 0, 0, 0, "rn");
            AddSprite(bookButton, "ui_recipe_button.png", 0, 0, 20, 18, 0, 0);
            bookButton.End();
            kit::Begin(bookButton, 0, 0, 0, 0, "rh");
            AddSprite(bookButton, "ui_recipe_button.png", 0, 18, 20, 18, 0, 0);
            bookButton.End();
            bookButton.End();
        }

        SceneBuilder effects(doc.scene.lists["effects"]);
        AddEffectsPanel(effects, v.effects, px + kInvPanelW + 2, py, guiW);
        SceneBuilder cursor(doc.scene.lists["cursor"]);
        AddInventoryCursor(cursor, v);
        SceneBuilder tooltip(doc.scene.lists["tooltip"]);
        AddInventoryTooltip(tooltip, v, guiW, guiH);

        doc.scene.theme = Theme::Inventory;
        auto& L = doc.scene.lists;
        auto& out = doc.scene.nodes;
        SceneBuilder backdrop(out);
        kit::ContainerBackdrop(backdrop, static_cast<float>(guiW), static_cast<float>(guiH));
        kit::Append(out, L["book"]);
        kit::Append(out, L["effects"]);
        kit::Container(out, "panel", static_cast<float>(px), static_cast<float>(py),
                       static_cast<float>(InventoryPanelW(v)), static_cast<float>(InventoryPanelH(v)), "auto",
                       std::move(L["chrome"]));
        kit::Append(out, L["bookbutton"]);
        kit::Append(out, L["slots"]);
        kit::TopLayer(out, static_cast<float>(guiW), static_cast<float>(guiH), "50", L["cursor"],
                      L["tooltip"]);
        L.clear();
        return doc;
    }

    void AddInventoryCursor(SceneBuilder& b, const InventoryView& v) {
        if (v.cursor.Empty())
            return;
        kit::Begin(b, static_cast<float>(static_cast<int>(v.mouseX) - 8),
                   static_cast<float>(static_cast<int>(v.mouseY) - 8), 16, 16, {}, "cursor", "30");
        SceneNode& item = kit::Item(b, 0, 0, 16, 16, v.cursor.Key());
        if (v.cursor.enchanted)
            item.glint = "1";
        if (v.cursor.count > 1)
            kit::Label(b, -3, 9, 19, "cnt", kit::Plain(std::to_string(v.cursor.count)), "31");
        b.End();
    }

    void AddInventoryTooltip(SceneBuilder& b, const InventoryView& v, int guiW, int guiH) {
        if (v.javaKind >= 0 && v.cursor.Empty() && v.hoveredId.size() >= 2) {
            const auto& j = v.java;
            const std::string& id = v.hoveredId;
            std::vector<TooltipLine> lines;
            if (id.starts_with("menu:choice:")) {
                const int index = std::atoi(id.c_str() + 12);
                if (index >= 0 && size_t(index) < j.controls.choices.size())
                    lines.push_back({ChoiceLabel(j.controls.choices[index]), 0xffffff, false});
            } else if (id.starts_with("en") && id.size() == 3) {
                const int k = id[2] - '0';
                const int level = k >= 0 && k < 3 ? j.property[k] : 0;
                const int clue = k >= 0 && k < 3 ? j.property[4 + k] : -1;
                if (level > 0 && clue >= 0) {
                    lines.push_back(
                        {"\xC2\xA7o" + JavaEnchantmentName(clue & 255, (clue & 0xFF00) >> 8) + " . . . ?",
                         0xFFFFFF, true});
                    if (!j.creative) {
                        lines.push_back({"", 0xFFFFFF, false});
                        const int need = k + 1;
                        if (j.xpLevel < level)
                            lines.push_back({"Level Requirement: " + std::to_string(level), 0xFF5555, false});
                        else {
                            const int lapis = v.chestItems[1].Empty() ? 0 : v.chestItems[1].count;
                            lines.push_back({need == 1 ? std::string("1 Lapis Lazuli")
                                                       : std::to_string(need) + " Lapis Lazuli",
                                             lapis >= need ? 0xAAAAAAu : 0xFF5555u, false});
                            lines.push_back({need == 1 ? std::string("1 Enchantment Level")
                                                       : std::to_string(need) + " Enchantment Levels",
                                             0xAAAAAA, false});
                        }
                    }
                }
            } else if (id.starts_with("bb") && id.size() > 2 &&
                       std::isdigit(static_cast<unsigned char>(id[2]))) {
                const int bid = std::atoi(id.c_str() + 2), effect = bid & 255, tier = bid >> 8;
                static const std::pair<int, const char*> names[] = {{1, "Speed"},       {3, "Haste"},
                                                                    {11, "Resistance"}, {8, "Jump Boost"},
                                                                    {5, "Strength"},    {10, "Regeneration"}};
                for (const auto& [eid, name] : names)
                    if (eid == effect)
                        lines.push_back(
                            {std::string(name) + (tier >= 3 && effect != 10 ? " II" : ""), 0xFFFFFF, false});
            } else if (id == "bc") {
                lines.push_back({"Done", 0xFFFFFF, false});
            } else if (id == "bx") {
                lines.push_back({"Cancel", 0xFFFFFF, false});
            } else if ((id == "tb" || id == "ts" || id == "tr") && j.tradeIndex >= 0 &&
                       j.tradeIndex < static_cast<int>(j.trades.size())) {
                const auto& t = j.trades[static_cast<size_t>(j.tradeIndex)];
                const HudItem item = perlin::ToHudItem(id == "tb" ? t.buy : id == "ts" ? t.second : t.sell);
                if (!item.Empty())
                    lines = BuildItemTooltip(item, v.advancedTooltips, {}, true);
            }
            if (!lines.empty()) {
                AddTooltip(b, lines, static_cast<int>(v.mouseX), static_cast<int>(v.mouseY), guiW, guiH);
                return;
            }
        }
        if (v.cursor.Empty()) {
            const HudItem* it = nullptr;
            if (v.hovered >= 0) {
                if (v.hovered >= kInvAddrChest)
                    it = &v.chestItems[static_cast<size_t>(std::min(v.hovered - kInvAddrChest, 53))];
                else if (v.hovered >= kInvAddrHorse)
                    it = &v.horseItems[static_cast<size_t>(std::min(v.hovered - kInvAddrHorse, 16))];
                else if (v.hovered < 36)
                    it = &v.slots[static_cast<size_t>(v.hovered)];
                else if (v.hovered < kInvAddrOffhand)
                    it = &v.armor[static_cast<size_t>(v.hovered - kInvAddrArmor)];
                else if (v.hovered == kInvAddrOffhand)
                    it = &v.offhand;
                else if (v.hovered < kInvAddrOutput)
                    it = &v.craft[static_cast<size_t>(v.hovered - kInvAddrCraft)];
                else if (v.hovered == kInvAddrOutput)
                    it = &v.output;
                else if (v.hovered - kInvAddrWork < 9)
                    it = &v.work[static_cast<size_t>(v.hovered - kInvAddrWork)];
            } else if (v.hoveredId.size() > 1 && v.hoveredId[0] == 'r' &&
                       std::isdigit(static_cast<unsigned char>(v.hoveredId[1]))) {
                const size_t n = static_cast<size_t>(std::atoi(v.hoveredId.c_str() + 1));
                if (n < v.recipes.size())
                    it = &v.recipes[n].out;
            }
            if (it && !it->Empty())
                AddTooltip(b, BuildItemTooltip(*it, v.advancedTooltips, {}, v.javaEdition),
                           static_cast<int>(v.mouseX), static_cast<int>(v.mouseY), guiW, guiH);
        }
    }
}
