#include "client/screen/PauseNavigation.hpp"
#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include "client/systems/javashaders/ShaderScreens.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"
#include <algorithm>
#include <cmath>

#include "client/screen/screens/pause/options/OptionsModel.hpp"

namespace perlin::screen {
    using namespace options_detail;

    void PauseScreen::BuildSoundOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrHeading("options.sounds.title", "Music & Sounds");
        m.Volume("soundCategory.master", "Master Volume", services.options.sound.master);
        m.Toggle("Background Music", services.options.backgroundMusic);
        m.Volume("soundCategory.music", "Music", services.options.sound.music);
        m.Volume("soundCategory.record", "Jukebox/Note Blocks", services.options.sound.record);
        m.Volume("soundCategory.weather", "Weather", services.options.sound.weather);
        m.Volume("soundCategory.block", "Blocks", services.options.sound.block);
        m.Volume("soundCategory.hostile", "Hostile Creatures", services.options.sound.hostile);
        m.Volume("soundCategory.neutral", "Friendly Creatures", services.options.sound.neutral);
        m.Volume("soundCategory.player", "Players", services.options.sound.player);
        m.Volume("soundCategory.ambient", "Ambient/Environment", services.options.sound.ambient);
        m.Volume("soundCategory.voice", "Voice/Speech", services.options.sound.voice);
        m.Group(settings::Page::Audio, "Subtitles");
        m.Toggle(i18n::TrOr("options.showSubtitles", "Show Subtitles"), services.options.sound.subtitles);
    }

    void PauseScreen::BuildControlsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrHeading("options.controls", "Controls");
        static const char* kTabs[3] = {"Keyboard", "Controller", "Touch"};
        for (int t = 0; t < 3; t++) {
            OptRow tab{kTabs[t], "", -1.0f, [this, t](float, bool click) {
                           if (click && optionsUi.controlsTab != t) {
                               optionsUi.controlsTab = t;
                               optionsUi.signature.clear();
                           }
                       }};
            tab.tab = t + 1;
            tab.locked = optionsUi.controlsTab == t;
            m.rows.push_back(tab);
        }
        const auto bindsRow = [&](const std::string& label, int device) {
            if (m.panel)
                return;
            m.rows.push_back({label, "", -1.0f, [this, device](float, bool click) {
                                  if (click) {
                                      optionsUi.bindDevice = device;
                                      optionsUi.page = options_page::kKeyBindings;
                                      optionsUi.sub = 0;
                                      optionsUi.signature.clear();
                                      optionsUi.bindCapture = -1;
                                  }
                              }});
        };
        if (optionsUi.controlsTab == 0) {
            m.Slider(i18n::TrOr("options.sensitivity", "Sensitivity"),
                     Percent(services.options.MouseSlider(static_cast<float>(fbW))),
                     services.options.MouseSlider(static_cast<float>(fbW)), [this](float f) {
                         services.options.SetMouseSlider(std::round(std::clamp(f, 0.0f, 1.0f) * 100.0f) /
                                                         100.0f);
                     });
            m.Toggle(i18n::TrOr("options.invertMouse", "Invert Mouse"), services.options.invertMouse);
            m.Toggle(i18n::TrOr("perlin.options.mouseWheelHotbar", "Scroll Wheel Hotbar"),
                     services.options.mouseWheelHotbar);
            m.Toggle(i18n::TrOr("perlin.options.centerCursor", "Center Cursor"),
                     services.options.centerCursor);
            m.Group(settings::Page::Mouse, "Movement");
            m.Choice(i18n::TrOr("key.sprint", "Sprint"), services.options.sprintMode,
                     {{"hold", i18n::TrOr("options.key.hold", "Hold")},
                      {"toggle", i18n::TrOr("options.key.toggle", "Toggle")}});
            m.Choice(i18n::TrOr("key.sneak", "Sneak"), services.options.sneakMode,
                     {{"hold", i18n::TrOr("options.key.hold", "Hold")},
                      {"toggle", i18n::TrOr("options.key.toggle", "Toggle")}});
            bindsRow(i18n::TrOr("controls.keybinds", "Key Binds..."), 0);
        } else if (optionsUi.controlsTab == 1) {
            m.rows.push_back({"Gamepad", host.input.PadConnected() ? "Connected" : "Not connected", -1.0f,
                              [](float, bool) {}});
            m.rows.back().locked = true;
            // 100% is the fastest of the game. Some players want more.
            static constexpr float kFastestStick = 1.6f;
            m.Slider("Look Sensitivity", Percent(services.options.PadSlider()),
                     services.options.PadSlider() / kFastestStick, [this](float f) {
                         services.options.SetPadSlider(
                             std::round(std::clamp(f, 0.0f, 1.0f) * kFastestStick * 100.0f) / 100.0f);
                     });
            m.Slider("Stick Dead Zone",
                     services.options.padDeadzone > 0.0f ? Percent(services.options.padDeadzone) : "Default",
                     services.options.padDeadzone / 0.6f, [this](float f) {
                         services.options.padDeadzone =
                             std::round(std::clamp(f, 0.0f, 1.0f) * 60.0f) / 100.0f;
                     });
            m.Toggle("Invert Look Y", services.options.padInvertY);
            m.Toggle("Vibration", services.options.padVibration);
            m.Toggle("Hide Controller Cursor", services.options.padHideCursor);
            m.Slider(
                "Cursor Sensitivity", Percent(services.options.padCursorSensitivity),
                services.options.padCursorSensitivity / Options::kMaxPadCursorSensitivity, [this](float f) {
                    services.options.padCursorSensitivity =
                        std::round(std::clamp(f, 0.0f, 1.0f) * Options::kMaxPadCursorSensitivity * 100.0f) /
                        100.0f;
                });
            bindsRow("Controller Binds...", 1);
        } else {
            m.TouchSensitivitySlider(services.options.touchSensitivity);
            m.Slider("Button Size", Percent(services.options.touchScale),
                     (services.options.touchScale - 0.5f) / 1.3f, [this](float f) {
                         services.options.touchScale =
                             std::round((0.5f + std::clamp(f, 0.0f, 1.0f) * 1.3f) * 20.0f) / 20.0f;
                     });
            m.Slider("Button Opacity", Percent(services.options.touchOpacity),
                     (services.options.touchOpacity - 0.2f) / 0.8f, [this](float f) {
                         services.options.touchOpacity =
                             std::round((0.2f + std::clamp(f, 0.0f, 1.0f) * 0.8f) * 20.0f) / 20.0f;
                     });
            {
                int& mode = services.options.touchInteraction;
                m.rows.push_back({"Interaction Model", mode == 1 ? "Crosshair" : "Touch", -1.0f,
                                  [&mode](float, bool click) {
                                      if (click)
                                          mode = mode == 1 ? 0 : 1;
                                  }});
                if (m.panel) {
                    m.rows.back().items = {"Touch", "Crosshair"};
                    m.rows.back().select = [&mode](int i) {
                        mode = i;
                    };
                }
            }
            {
                bool& dpad = services.options.touchDpad;
                m.rows.push_back({"Movement", dpad ? "D-Pad" : "Joystick", -1.0f, [&dpad](float, bool click) {
                                      if (click)
                                          dpad = !dpad;
                                  }});
                if (m.panel) {
                    m.rows.back().items = {"Joystick", "D-Pad"};
                    m.rows.back().select = [&dpad](int i) {
                        dpad = i != 0;
                    };
                }
            }
            if (!services.options.touchDpad) {
                m.Toggle("Auto Sprint", services.options.touchAutoSprint);
                m.Toggle("Floating Joystick", services.options.touchFloatingStick);
            }
            if (services.options.touchInteraction != 1) {
                m.Toggle("Touch Circle", services.options.touchCircle);
                m.Slider("Touch Circle Size", Percent(services.options.touchCircleSize),
                         (services.options.touchCircleSize - 0.3f) / 2.7f, [this](float f) {
                             services.options.touchCircleSize =
                                 std::round((0.3f + std::clamp(f, 0.0f, 1.0f) * 2.7f) * 20.0f) / 20.0f;
                         });
                m.Slider(
                    "Hold To Break",
                    std::to_string(static_cast<int>(std::lround(services.options.touchHoldDelay * 1000.0f))) +
                        " ms",
                    (services.options.touchHoldDelay - 0.1f) / 0.9f, [this](float f) {
                        services.options.touchHoldDelay =
                            std::round((0.1f + std::clamp(f, 0.0f, 1.0f) * 0.9f) * 20.0f) / 20.0f;
                    });
            }
            if (services.options.touchDpad)
                m.Slider("D-Pad Spacing", Percent(services.options.touchDpadGap / 0.12f),
                         services.options.touchDpadGap / 0.5f, [this](float f) {
                             services.options.touchDpadGap =
                                 std::round(std::clamp(f, 0.0f, 1.0f) * 50.0f) / 100.0f;
                         });
            m.Toggle("F1 / F3 Buttons", services.options.touchDebugButtons);
            m.Toggle("Left Handed", services.options.touchLeftHanded);
            m.Toggle("Invert Look Y", services.options.touchInvertY);
            OptRow edit{"Edit Touch Layout...", "", -1.0f, [this](float, bool click) {
                            if (click) {
                                optionsUi.touchEditing = true;
                                optionsUi.touchEditHidden = false;
                                services.options.Save();
                                optionsUi.signature.clear();
                            }
                        }};
            edit.wide = true;
            m.rows.push_back(edit);
            OptRow reset{"Reset Touch Layout", "", -1.0f, [this](float, bool click) {
                             if (click) {
                                 services.options.touchLayout.clear();
                                 services.options.Save();
                             }
                         }};
            reset.wide = true;
            reset.reset = true;
            m.rows.push_back(reset);
        }
    }

    void PauseScreen::BuildModSettingsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        auto& mm = services.manager;
        std::string modTitle = services.modRequest.settingsFor;
        if (!m.panel)
            for (const mods::ModInfo& mi : mm.List())
                if (mi.name == services.modRequest.settingsFor && !mi.displayName.empty())
                    modTitle = mi.displayName;
        m.title = modTitle + " - " + i18n::TrOr("perlin.mods.settings", "Settings");
        const std::string owner = services.modRequest.settingsFor;
        const auto iconOf = [&](const abi::SettingDef& def) -> std::string {
            if (def.icon.starts_with("item:"))
                return def.icon;
            if (def.icon.starts_with("texture:"))
                return def.icon.substr(8);
            if (def.icon.starts_with("file:")) {
                const std::string rel = def.icon.substr(5);
                if (rel.empty() || rel.contains("..") || rel[0] == '/' || rel[0] == '\\')
                    return {};
                const std::string full =
                    (std::filesystem::path(mm.Directory()) / (owner + ".data") / rel).string();
                const std::string key = "modset:" + owner + ":" + rel;
                std::error_code ec;
                const std::string stamp = std::to_string(static_cast<long long>(
                    std::filesystem::last_write_time(full, ec).time_since_epoch().count()));
                auto& assets = services.uiAssets;
                std::string& seen = packUi.modIconStamp[key];
                if (seen != stamp) {
                    seen = stamp;
                    Texture t;
                    if (LoadTexture(full, t))
                        assets.SetHead(key, t);
                }
                return assets.HasHead(key) ? "mchead:" + key : std::string();
            }
            return {};
        };
        const std::vector<abi::SettingDef> defs = mm.Settings(owner);
        for (const abi::SettingDef& def : defs) {
            const size_t before = m.rows.size();
            const std::string label = def.label.empty() ? def.id : def.label;
            const auto withUnit = [&](std::string v) {
                return def.unit.empty() ? v : v + " " + def.unit;
            };
            switch (def.kind) {
            case abi::SettingKind::Header:
                m.Header(label);
                break;
            case abi::SettingKind::Label: {
                m.rows.push_back({label, def.value, -1.0f, [](float, bool) {}});
                m.rows.back().locked = true;
                break;
            }
            case abi::SettingKind::Toggle: {
                const bool on = def.value == "true" || def.value == "1";
                m.rows.push_back({label, OnOff(on), -1.0f, [this, owner, id = def.id, on](float, bool click) {
                                      if (click)
                                          services.manager.ChangeSetting(owner, id, on ? "false" : "true");
                                  }});
                break;
            }
            case abi::SettingKind::Integer:
            case abi::SettingKind::Number: {
                const double lo = def.min, hi = std::max(def.max, def.min + 1.0e-9);
                const double cur = std::clamp(std::atof(def.value.c_str()), lo, hi);
                const bool whole = def.kind == abi::SettingKind::Integer;
                char buf[48];
                if (whole)
                    std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::llround(cur)));
                else
                    std::snprintf(buf, sizeof(buf), def.step > 0 && def.step < 0.095 ? "%.2f" : "%.1f", cur);
                m.rows.push_back({label, withUnit(buf), static_cast<float>((cur - lo) / (hi - lo)),
                                  [this, owner, id = def.id, lo, hi, whole, step = def.step](float f, bool) {
                                      double v =
                                          lo + std::clamp(static_cast<double>(f), 0.0, 1.0) * (hi - lo);
                                      if (step > 0)
                                          v = lo + std::round((v - lo) / step) * step;
                                      if (whole)
                                          v = std::round(v);
                                      v = std::clamp(v, lo, hi);
                                      char out[48];
                                      std::snprintf(out, sizeof(out), whole ? "%.0f" : "%.6g", v);
                                      services.manager.ChangeSetting(owner, id, out);
                                  }});
                break;
            }
            case abi::SettingKind::Choice: {
                size_t at = 0;
                for (size_t i = 0; i < def.choices.size(); i++)
                    if (def.choices[i] == def.value)
                        at = i;
                const std::string shown = at < def.choiceLabels.size() && !def.choiceLabels[at].empty()
                                              ? def.choiceLabels[at]
                                              : def.value;
                m.rows.push_back({label, shown, -1.0f,
                                  [this, owner, id = def.id,
                                   next = def.choices.empty() ? std::string()
                                                              : def.choices[(at + 1) % def.choices.size()]](
                                      float, bool click) {
                                      if (click)
                                          services.manager.ChangeSetting(owner, id, next);
                                  }});
                break;
            }
            case abi::SettingKind::Button:
                m.rows.push_back({label, "", -1.0f, [this, owner, id = def.id](float, bool click) {
                                      if (click)
                                          services.manager.ChangeSetting(owner, id, "pressed");
                                  }});
                break;
            }
            if (m.rows.size() > before && !m.rows.back().header) {
                auto& row = m.rows.back();
                if (m.panel) {
                    row.description = def.description;
                    if (def.restart)
                        row.description += (row.description.empty() ? "" : " ") +
                                           std::string("Reloads when settings close.");
                    row.restart = def.restart;
                    row.toggle = def.kind == abi::SettingKind::Toggle;
                    row.action = def.kind == abi::SettingKind::Button;
                    row.keywords = def.id;
                    if (def.kind == abi::SettingKind::Choice) {
                        row.choice = true;
                        for (size_t j = 0; j < def.choices.size(); ++j)
                            row.items.push_back(j < def.choiceLabels.size() && !def.choiceLabels[j].empty()
                                                    ? def.choiceLabels[j]
                                                    : def.choices[j]);
                        row.select = [this, owner, id = def.id, values = def.choices](int j) {
                            if (j >= 0 && j < int(values.size()))
                                services.manager.ChangeSetting(owner, id, values[j]);
                        };
                    }
                }
                row.icon = iconOf(def);
                if (m.panel)
                    continue;
                packUi.modRowTips.resize(m.rows.size());
                packUi.modRowTips[m.rows.size() - 1] = def.description;
            }
        }
        if (m.panel)
            return;
        if (defs.empty()) {
            m.Header(i18n::TrOr("perlin.mods.noSettings", "This mod has no settings"));
        } else {
            m.rows.push_back({i18n::TrOr("perlin.mods.resetSettings", "Reset to Defaults"), "", -1.0f,
                              [this, owner](float, bool click) {
                                  if (click)
                                      services.manager.ResetSettings(owner);
                              }});
        }
    }

    void PauseScreen::BuildSkinOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("options.skinCustomisation.title", "Skin Customization");
        m.rows.push_back(
            {i18n::TrOr("perlin.wardrobe", "Wardrobe..."), "", -1.0f, [this, &hud](float, bool click) {
                 if (click) {
                     services.options.Save();
                     this->view = pause_view::kWardrobe;
                     optionsUi.signature.clear();
                     hud.Overlay().ClearOverlay();
                 }
             }});
        m.rows.back().wide = true;
        { m.Header(i18n::TrOr("perlin.options.header.skin", "Skin Layers")); }
        m.Toggle(i18n::TrOr("options.modelPart.cape", "Cape"), services.options.skinParts.cape);
        m.Choice("Java Cape Priority", services.options.javaCapeProvider,
                 {{"vanilla", "Vanilla"},
                  {"optifine", "OptiFine"},
                  {"labymod", "LabyMod"},
                  {"minecraftcapes", "MinecraftCapes"},
                  {"all", "All"}});
        m.Toggle("Provider Cape on Elytra", services.options.providerElytra);
        m.Choice("Cape Physics", services.options.capePhysics,
                 {{"noshoulder", "No Shoulder"}, {"shoulder", "Shoulder"}, {"off", "Off"}});
        m.Toggle(i18n::TrOr("options.modelPart.jacket", "Jacket"), services.options.skinParts.jacket);
        m.Toggle(i18n::TrOr("options.modelPart.left_sleeve", "Left Sleeve"),
                 services.options.skinParts.leftSleeve);
        m.Toggle(i18n::TrOr("options.modelPart.right_sleeve", "Right Sleeve"),
                 services.options.skinParts.rightSleeve);
        m.Toggle(i18n::TrOr("options.modelPart.left_pants_leg", "Left Pants Leg"),
                 services.options.skinParts.leftPants);
        m.Toggle(i18n::TrOr("options.modelPart.right_pants_leg", "Right Pants Leg"),
                 services.options.skinParts.rightPants);
        m.Toggle(i18n::TrOr("options.modelPart.hat", "Hat"), services.options.skinParts.hat);
        m.Toggle("3D Skins", services.options.skins3d);
        m.Group(settings::Page::Hud, "Hotbar");
        m.Slider("Hotbar Size", Percent(services.options.hotbarScale),
                 (services.options.hotbarScale - .5f) / 1.5f, [this](float f) {
                     services.options.hotbarScale = .5f + 1.5f * Snap(f, 30.f);
                 });
        m.Group(settings::Page::Hud, "Paper Doll");
        m.Toggle("Show Paperdoll", services.options.paperDoll);
        m.Toggle("Always Show Paperdoll", services.options.paperDollAlways);
        m.Slider("Paperdoll Scale", Percent(services.options.paperDollScale),
                 (services.options.paperDollScale - 0.5f) / 2.0f, [this](float f) {
                     services.options.paperDollScale =
                         std::round((0.5f + std::clamp(f, 0.0f, 1.0f) * 2.0f) * 20.0f) / 20.0f;
                 });
        m.Slider("Paperdoll X", Percent(services.options.paperDollX), services.options.paperDollX,
                 [this](float f) {
                     services.options.paperDollX = Snap(std::clamp(f, 0.f, 1.f), 100.f);
                 });
        m.Slider("Paperdoll Y", Percent(services.options.paperDollY), services.options.paperDollY,
                 [this](float f) {
                     services.options.paperDollY = Snap(std::clamp(f, 0.f, 1.f), 100.f);
                 });
        m.Group(settings::Page::Appearance, "Hand");
        m.Header("Hand");
        m.Toggle(i18n::TrOr("options.showHand", "Show Hand"), services.options.hand.show);
        m.Toggle(i18n::TrOr("perlin.options.bobHand", "Hand Bobbing"), services.options.hand.bobHand);
        m.Group(settings::Page::Animations, "Hands & Items");
        m.Toggle(i18n::TrOr("perlin.options.swing", "Swing Animation"), services.options.hand.swing);
        m.Toggle(i18n::TrOr("perlin.options.equip", "Equip Animation"), services.options.hand.equipAnimation);
        m.Toggle(i18n::TrOr("perlin.options.sway", "Hand Sway"), services.options.hand.sway);
        if (m.panel)
            m.Slider("Swing Speed", Percent(services.options.hand.swingSpeed),
                     (services.options.hand.swingSpeed - .1f) / 1.9f, [this](float f) {
                         services.options.hand.swingSpeed = .1f + Snap(f, 38.f) * 1.9f;
                     });
        m.Group(settings::Page::Appearance, "Hand");
        m.Toggle(i18n::TrOr("options.mainHand.left", "Left Handed"), services.options.hand.leftHanded);
        m.Toggle(i18n::TrOr("perlin.options.offhand", "Show Offhand"), services.options.hand.showOffhand);
        m.Slider(i18n::TrOr("perlin.options.handScale", "Hand Size"), Percent(services.options.hand.scale),
                 (services.options.hand.scale - 0.5f) / 1.5f, [this](float f) {
                     services.options.hand.scale =
                         0.5f + std::round(std::clamp(f, 0.0f, 1.0f) * 150.0f) / 100.0f;
                 });
        const auto fieldSlider = [&](const std::string& label, float& ref, float lo, float hi, float step,
                                     const char* unit) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), step < 0.5f ? "%.2f%s" : "%.0f%s", ref, unit);
            m.Slider(label, buf, (ref - lo) / (hi - lo), [&ref, lo, hi, step](float f) {
                ref = std::round((lo + std::clamp(f, 0.0f, 1.0f) * (hi - lo)) / step) * step;
                if (std::fabs(ref) < step * 0.5f && lo < 0.0f)
                    ref = 0.0f;
            });
        };
        { m.Header(i18n::TrOr("perlin.options.handCustom", "Hand Position")); }
        auto& hs = services.options.hand;
        fieldSlider("Hand X", hs.armX, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Hand Y", hs.armY, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Hand Z", hs.armZ, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Hand Pitch", hs.armRotX, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Hand Yaw", hs.armRotY, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Hand Roll", hs.armRotZ, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Hand Scale", hs.armScale, 0.25f, 2.0f, 0.01f, "");
        { m.Header(i18n::TrOr("perlin.options.itemCustom", "Held Item Position")); }
        fieldSlider("Item X", hs.itemX, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Item Y", hs.itemY, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Item Z", hs.itemZ, -1.0f, 1.0f, 0.01f, "");
        fieldSlider("Item Pitch", hs.itemRotX, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Item Yaw", hs.itemRotY, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Item Roll", hs.itemRotZ, -180.0f, 180.0f, 1.0f, "\xC2\xB0");
        fieldSlider("Item Scale", hs.itemScale, 0.25f, 2.0f, 0.01f, "");
        m.rows.push_back({i18n::TrOr("perlin.options.handReset", "Reset Hand Position"), "", -1.0f,
                          [this](float, bool click) {
                              if (click) {
                                  HandSettings d;
                                  auto& h = services.options.hand;
                                  h.armX = d.armX;
                                  h.armY = d.armY;
                                  h.armZ = d.armZ;
                                  h.armRotX = d.armRotX;
                                  h.armRotY = d.armRotY;
                                  h.armRotZ = d.armRotZ;
                                  h.armScale = d.armScale;
                                  h.itemX = d.itemX;
                                  h.itemY = d.itemY;
                                  h.itemZ = d.itemZ;
                                  h.itemRotX = d.itemRotX;
                                  h.itemRotY = d.itemRotY;
                                  h.itemRotZ = d.itemRotZ;
                                  h.itemScale = d.itemScale;
                                  services.options.Save();
                              }
                          }});
        m.rows.back().reset = true;
    }

    void PauseScreen::BuildKeyBindsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = optionsUi.bindDevice == 1 ? std::string("Controller Binds")
                                            : i18n::TrOr("controls.keybinds.title", "Key Binds");
        static const std::pair<Action, const char*> kBinds[] = {{Action::Forward, "Forward"},
                                                                {Action::Left, "Left"},
                                                                {Action::Back, "Back"},
                                                                {Action::Right, "Right"},
                                                                {Action::Jump, "Jump"},
                                                                {Action::Sneak, "Sneak"},
                                                                {Action::Sprint, "Sprint"},
                                                                {Action::Attack, "Attack"},
                                                                {Action::Use, "Use Item"},
                                                                {Action::PickBlock, "Pick Block"},
                                                                {Action::Inventory, "Inventory"},
                                                                {Action::Drop, "Drop Item"},
                                                                {Action::SwapOffhand, "Swap Offhand"},
                                                                {Action::Hotbar1, "Hotbar 1"},
                                                                {Action::Hotbar2, "Hotbar 2"},
                                                                {Action::Hotbar3, "Hotbar 3"},
                                                                {Action::Hotbar4, "Hotbar 4"},
                                                                {Action::Hotbar5, "Hotbar 5"},
                                                                {Action::Hotbar6, "Hotbar 6"},
                                                                {Action::Hotbar7, "Hotbar 7"},
                                                                {Action::Hotbar8, "Hotbar 8"},
                                                                {Action::Hotbar9, "Hotbar 9"},
                                                                {Action::CycleItemLeft, "Cycle Item Left"},
                                                                {Action::CycleItemRight, "Cycle Item Right"},
                                                                {Action::Chat, "Chat"},
                                                                {Action::Emotes, "Emotes (Bedrock)"},
                                                                {Action::Command, "Command"},
                                                                {Action::PlayerList, "Player List"},
                                                                {Action::Screenshot, "Screenshot"},
                                                                {Action::CyclePerspective, "Perspective"},
                                                                {Action::ToggleHud, "Hide GUI"},
                                                                {Action::DebugScreen, "Debug Screen"},
                                                                {Action::Zoom, "Zoom"},
                                                                {Action::MenuBack, "Menu Back"}};
        constexpr int kPerPage = 12;
        const int total = static_cast<int>(std::size(kBinds));
        const int pages = (total + kPerPage - 1) / kPerPage;
        optionsUi.sub = std::clamp(optionsUi.sub, 0, pages - 1);
        for (int i = optionsUi.sub * kPerPage; i < std::min(total, (optionsUi.sub + 1) * kPerPage); i++) {
            const Action a = kBinds[i].first;
            const std::string name = kBinds[i].second;
            const bool waiting = optionsUi.bindCapture == static_cast<int>(a);
            std::string value = waiting ? "> ? <" : BindingOf(a).Serialize();
            for (const char* prefix : {"key.keyboard.", "key.mouse.", "pad."}) {
                const std::string pre = prefix;
                if (value.starts_with(pre))
                    value = value.substr(pre.size());
            }
            if (value == "left" || value == "right" || value == "middle")
                value += " button";
            else if (value == "back" || value == "forward")
                value = "mouse " + value;
            if (!waiting && !value.empty()) {
                bool word = true;
                for (char& c : value) {
                    if (word && c >= 'a' && c <= 'z')
                        c = static_cast<char>(c - 32);
                    word = c == ' ' || c == '.' || c == '_';
                    if (c == '_')
                        c = ' ';
                }
            }
            if (value.empty())
                value = "Not bound";
            m.rows.push_back({name, value, -1.0f, [this, a](float, bool click) {
                                  if (click) {
                                      optionsUi.bindCapture = static_cast<int>(a);
                                      optionsUi.bindStartedAt = Clock::now();
                                      optionsUi.bindLeftArmed = false;
                                      optionsUi.signature.clear();
                                  }
                              }});
        }
        m.rows.push_back(
            {i18n::TrOr("controls.resetAll", "Reset Keys"), "", -1.0f, [this](float, bool click) {
                 if (click) {
                     if (optionsUi.bindDevice == 1)
                         services.options.padKeys = DefaultPadBindings();
                     else
                         services.options.keys = DefaultBindings();
                     optionsUi.bindCapture = -1;
                 }
             }});
        m.rows.push_back({i18n::TrOr("perlin.options.page", "Page") + " " +
                              std::to_string(optionsUi.sub + 1) + "/" + std::to_string(pages),
                          "", -1.0f, [this, pages](float, bool click) {
                              if (click) {
                                  optionsUi.sub = (optionsUi.sub + 1) % pages;
                                  optionsUi.bindCapture = -1;
                                  optionsUi.signature.clear();
                              }
                          }});
    }
}
