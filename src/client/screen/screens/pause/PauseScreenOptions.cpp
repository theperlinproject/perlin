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

    void PauseScreen::UpdateOptionsMenu(PauseFrame& f) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        packUi.modRowTips.clear();
        OptionsModel m;
        m.navigate = [this](int page) {
            optionsUi.page = page;
            optionsUi.sub = 0;
            optionsUi.signature.clear();
            optionsUi.bindCapture = -1;
        };
        const auto buildModel = [&](OptionsModel& m) {
            if (this->view == 3)
                BuildWorldOptions(m, f);
            else if (this->view == 4)
                BuildModsOptions(m, f);
            else if (optionsUi.page == 0)
                BuildMainOptions(m, f);
            else if (optionsUi.page == 1)
                BuildVideoOptions(m, f);
            else if (optionsUi.page == 7)
                BuildResourcePacksOptions(m, f);
            else if (optionsUi.page == 8)
                BuildShaderPacksOptions(m, f);
            else if (optionsUi.page == 2)
                BuildSoundOptions(m, f);
            else if (optionsUi.page == 3)
                BuildControlsOptions(m, f);
            else if (optionsUi.page == 11)
                BuildModSettingsOptions(m, f);
            else if (optionsUi.page == 10 && services.renderer && services.renderer->JavaShaderPackActive())
                BuildJavaShaderSettingsOptions(m, f);
            else if (optionsUi.page == 10)
                BuildShaderSettingsOptions(m, f);
            else if (optionsUi.page == 9)
                BuildSkinOptions(m, f);
            else if (optionsUi.page == 4)
                BuildPerlinOptions(m, f);
            else if (optionsUi.page == 12)
                BuildChatOptions(m, f);
            else
                BuildKeyBindsOptions(m, f);
        };
        buildModel(m);
        if (optionsUi.drag >= 0 &&
            (optionsUi.drag >= static_cast<int>(m.rows.size()) ||
             m.rows[static_cast<size_t>(optionsUi.drag)].label != optionsUi.dragLabel ||
             m.rows[static_cast<size_t>(optionsUi.drag)].fraction < 0.0f ||
             m.rows[static_cast<size_t>(optionsUi.drag)].locked)) {
            optionsUi.drag = -1;
            optionsUi.dragLabel.clear();
        }
        const int typingKey = this->view * 100 + optionsUi.page;
        if (optionsUi.typingRow >= 0 &&
            (optionsUi.typingKey != typingKey || optionsUi.typingRow >= static_cast<int>(m.rows.size()) ||
             m.rows[static_cast<size_t>(optionsUi.typingRow)].fraction < 0.0f ||
             !m.rows[static_cast<size_t>(optionsUi.typingRow)].numericInput)) {
            optionsUi.typingRow = -1;
            optionsUi.typingCommit = false;
        }
        if (optionsUi.typingRow >= 0 && optionsUi.typingCommit) {
            optionsUi.typingCommit = false;
            const size_t row = static_cast<size_t>(optionsUi.typingRow);
            optionsUi.typingRow = -1;
            const auto numberIn = [](const std::string& text, double& out) {
                for (size_t i = 0; i < text.size(); i++) {
                    const bool digit = std::isdigit(static_cast<unsigned char>(text[i])) != 0;
                    const bool sign = text[i] == '-' && i + 1 < text.size() &&
                                      std::isdigit(static_cast<unsigned char>(text[i + 1])) != 0;
                    const bool dot = text[i] == '.' && i + 1 < text.size() &&
                                     std::isdigit(static_cast<unsigned char>(text[i + 1])) != 0;
                    if (digit || sign || dot) {
                        char* end = nullptr;
                        out = std::strtod(text.c_str() + i, &end);
                        return end != text.c_str() + i;
                    }
                }
                return false;
            };
            double target = 0.0;
            if (numberIn(optionsUi.typingText, target)) {
                const float original = m.rows[row].fraction;
                const auto valueAt = [&](float fraction, double& out) {
                    m.rows[row].apply(fraction, false);
                    OptionsModel probe;
                    buildModel(probe);
                    if (row >= probe.rows.size())
                        return false;
                    if (!numberIn(probe.rows[row].value, out))
                        out = 0.0;
                    return true;
                };
                double low = 0.0, high = 0.0;
                if (valueAt(0.0f, low) && valueAt(1.0f, high)) {
                    const bool rising = high >= low;
                    float lo = 0.0f, hi = 1.0f;
                    for (int step = 0; step < 32; step++) {
                        const float mid = (lo + hi) * 0.5f;
                        double v = 0.0;
                        valueAt(mid, v);
                        if ((v < target) == rising)
                            lo = mid;
                        else
                            hi = mid;
                    }
                    double vLo = 0.0, vHi = 0.0;
                    valueAt(lo, vLo);
                    valueAt(hi, vHi);
                    const float best = std::abs(vHi - target) <= std::abs(vLo - target) ? hi : lo;
                    m.rows[row].apply(best, false);
                    services.options.Save();
                } else {
                    m.rows[row].apply(original, false);
                }
                m = OptionsModel{};
                m.navigate = [this](int page) {
                    optionsUi.page = page;
                    optionsUi.sub = 0;
                    optionsUi.signature.clear();
                    optionsUi.bindCapture = -1;
                };
                buildModel(m);
            }
        }
        if (optionsUi.typingRow >= 0)
            m.rows[static_cast<size_t>(optionsUi.typingRow)].value = "> " + optionsUi.typingText + "_ <";

        std::vector<ui::OptionsRow> view;
        for (const OptRow& r : m.rows) {
            ui::OptionsRow row{r.label, r.value, r.fraction};
            row.header = r.header;
            row.locked = r.locked;
            row.wide = r.wide;
            row.tab = r.tab;
            ui::SettingInfo info;
            if (!r.header && ui::FindSettingInfo(r.label, info)) {
                row.tip = info.description;
                row.impact = info.impact;
            }
            row.icon = r.icon;
            row.formatted = r.formatted;
            if ((optionsUi.page == 11 && this->view == 1) ||
                (optionsUi.page == 10 && services.renderer && services.renderer->JavaShaderPackActive())) {
                const size_t idx = view.size();
                if (idx < packUi.modRowTips.size())
                    row.tip = packUi.modRowTips[idx];
            }
            view.push_back(row);
        }
        const int scrollKey = this->view * 100 + optionsUi.page;
        if (scrollKey != optionsUi.scrollKey) {
            optionsUi.scrollKey = scrollKey;
            optionsUi.scroll = 0.0f;
        }
        const ui::OptionsLayout probe = ui::ComputeOptionsLayout(view, guiW, guiH, 0.0f, m.columns);
        if (probe.scrolling && optionsUi.bindCapture < 0)
            optionsUi.scroll =
                std::clamp(optionsUi.scroll - host.inputManager.Scroll() * 20.0f, 0.0f, probe.maxScroll);
        else if (!probe.scrolling)
            optionsUi.scroll = 0.0f;
        const float gx = mx / static_cast<float>(scale), gy = my / static_cast<float>(scale);
        if (!this->leftDown)
            optionsUi.scrollDrag = false;
        if (down && optionsUi.scrollDrag && probe.scrolling)
            optionsUi.scroll =
                ui::OptionsScrollbar(probe, optionsUi.scroll, guiW).ScrollFor(gy, optionsUi.scrollGrab);
        const ui::OptionsLayout layout =
            ui::ComputeOptionsLayout(view, guiW, guiH, optionsUi.scroll, m.columns);
        int hoverRow = -1;
        for (int i = 0; i < layout.count; i++)
            if (layout.visible[static_cast<size_t>(i)] && !view[static_cast<size_t>(i)].header &&
                gx >= layout.x[i] && gx < layout.x[i] + layout.rowW[static_cast<size_t>(i)] &&
                gy >= layout.y[i] && gy < layout.y[i] + layout.h && gy >= layout.listTop - 2.0f &&
                gy < layout.listBottom) {
                hoverRow = i;
                break;
            }
        if (hoverRow != optionsUi.hoverRow) {
            optionsUi.hoverRow = hoverRow;
            optionsUi.hoverSince = Clock::now();
        }
        const bool showTip =
            hoverRow >= 0 && Clock::now() - optionsUi.hoverSince > std::chrono::milliseconds(350);
        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + m.title +
                                std::to_string(m.columns) +
                                std::to_string(static_cast<int>(optionsUi.scroll)) +
                                (showTip ? "T" + std::to_string(hoverRow) : "");
        for (const ui::OptionsRow& r : view)
            signature += "|" + r.label + r.value;
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            std::string error;
            if (!hud.Overlay().SetOverlay(
                    ui::BuildOptionsScreen(view, m.title, i18n::TrOr("gui.done", "Done"), optionsUi.scroll,
                                           guiW, guiH, showTip ? hoverRow : -1, m.columns),
                    error))
                Log("ui", "options screen: {}", error);
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        const auto sliderFraction = [&](int row) {
            return (gx - layout.x[row] - 4.0f) / (layout.rowW[static_cast<size_t>(row)] - 8.0f);
        };
        host.input.SetPadCapture(optionsUi.bindCapture >= 0 && optionsUi.bindDevice == 1);
        if (optionsUi.bindCapture >= 0) {
            bool captured = false;
            if (optionsUi.bindDevice == 1 &&
                Clock::now() - optionsUi.bindStartedAt > std::chrono::milliseconds(300))
                for (int code = 0; code < 40 && !captured; code++)
                    if (host.input.IsPadDown(code)) {
                        SetBindingOf(static_cast<Action>(optionsUi.bindCapture), Binding::PadButton(code));
                        captured = true;
                    }
            for (const auto& t : host.inputManager.TakeTyped()) {
                if (t.character || t.mouse >= 0 ||
                    Clock::now() - optionsUi.bindStartedAt < std::chrono::milliseconds(120))
                    continue;
                if (captured)
                    continue;
                if (t.key == Key::Escape)
                    SetBindingOf(static_cast<Action>(optionsUi.bindCapture), Binding{});
                else if (optionsUi.bindDevice == 0)
                    SetBindingOf(static_cast<Action>(optionsUi.bindCapture), Binding::KeyboardKey(t.key));
                captured = true;
            }
            if (!host.input.IsMouseDown(Mouse::Left))
                optionsUi.bindLeftArmed = true;
            for (int b = 0; b <= Mouse::Forward && !captured && optionsUi.bindDevice == 0; b++) {
                if (b == Mouse::Left && !optionsUi.bindLeftArmed)
                    continue;
                if (host.input.IsMouseDown(b) &&
                    Clock::now() - optionsUi.bindStartedAt > std::chrono::milliseconds(120)) {
                    SetBindingOf(static_cast<Action>(optionsUi.bindCapture), Binding::MouseButton(b));
                    captured = true;
                }
            }
            if (captured) {
                optionsUi.bindCapture = -1;
                optionsUi.bindWasCapturing = true;
                services.options.Save();
                optionsUi.signature.clear();
            }
            this->leftDown = down;
            return;
        }
        optionsUi.bindWasCapturing = false;
        {
            const bool right = host.input.IsMouseDown(Mouse::Right);
            if (right && !optionsUi.rightDown && hoverRow >= 0 &&
                m.rows[static_cast<size_t>(hoverRow)].fraction >= 0.0f &&
                !m.rows[static_cast<size_t>(hoverRow)].locked &&
                m.rows[static_cast<size_t>(hoverRow)].numericInput) {
                optionsUi.typingRow = hoverRow;
                optionsUi.typingKey = typingKey;
                optionsUi.typingText.clear();
                optionsUi.typingCommit = false;
                optionsUi.signature.clear();
            }
            optionsUi.rightDown = right;
        }
        if (down && !this->leftDown && clickReady && optionsUi.typingRow >= 0) {
            optionsUi.typingCommit = !optionsUi.typingText.empty();
            if (!optionsUi.typingCommit)
                optionsUi.typingRow = -1;
            optionsUi.signature.clear();
        }
        if (down && !this->leftDown && clickReady && optionsUi.typingRow < 0) {
            const ui::Scrollbar bar = ui::OptionsScrollbar(layout, optionsUi.scroll, guiW);
            optionsUi.scrollDrag = bar.Contains(gx, gy);
            if (optionsUi.scrollDrag) {
                optionsUi.scrollGrab = bar.Grab(gy);
                optionsUi.scroll = bar.ScrollFor(gy, optionsUi.scrollGrab);
            }
            for (int i = 0; i < layout.count && !optionsUi.scrollDrag; i++)
                if (layout.visible[static_cast<size_t>(i)] && !m.rows[static_cast<size_t>(i)].header &&
                    inside(layout.x[i], layout.y[i], layout.rowW[static_cast<size_t>(i)], layout.h)) {
                    const OptRow& row = m.rows[static_cast<size_t>(i)];
                    if (row.locked)
                        break;
                    if (row.fraction >= 0.0f) {
                        optionsUi.drag = i;
                        optionsUi.dragLabel = row.label;
                        row.apply(sliderFraction(i), true);
                    } else {
                        row.apply(0.0f, true);
                    }
                    break;
                }
        } else if (down && optionsUi.drag >= 0 && optionsUi.drag < static_cast<int>(m.rows.size())) {
            m.rows[static_cast<size_t>(optionsUi.drag)].apply(sliderFraction(optionsUi.drag), false);
        }
        if (!down && this->leftDown) {
            if (optionsUi.drag >= 0 || clickReady) {
                if (inside(layout.doneX, layout.doneY, layout.doneW, layout.h) && optionsUi.drag < 0 &&
                    !optionsUi.scrollDrag) {
                    services.options.Save();
                    if (this->view == 1 && optionsUi.page == 11) {
                        services.manager.SettingsClosed(services.modRequest.settingsFor);
                        this->view = 4;
                        optionsUi.page = 0;
                        optionsUi.sub = 0;
                    } else if (this->view == 1 && optionsUi.page != 0) {
                        optionsUi.page = optionsUi.page == 5 ? 3 : optionsUi.page == 10 ? 8 : 0;
                        optionsUi.sub = 0;
                    } else {
                        this->view = 0;
                        this->signature.clear();
                    }
                    optionsUi.signature.clear();
                    hud.Overlay().ClearOverlay();
                }
            }
            if (optionsUi.drag >= 0)
                services.options.Save();
            optionsUi.drag = -1;
            optionsUi.dragLabel.clear();
            optionsUi.scrollDrag = false;
        }
        this->leftDown = down;
    }

    void PauseScreen::BuildWorldOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.worldOptions", "World Options");
        const GameSession::WorldSettings ws = live ? live->World().Settings() : GameSession::WorldSettings{};
        const int perm = live ? live->OwnPermission() : 2;
        const bool isOp = perm >= 2;
        const bool cheats = isOp && (!live || ws.commandsEnabled);
        const double nowSec = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        const auto ruleDefault = [](const std::string& k) {
            if (k == "playerssleepingpercentage")
                return 100;
            if (k == "spawnradius")
                return 10;
            if (k == "randomtickspeed")
                return 1;
            for (const char* off :
                 {"showcoordinates", "showdaysplayed", "doimmediaterespawn", "keepinventory", "locatorbar"})
                if (k == off)
                    return 0;
            return 1;
        };
        const auto ruleValue = [this, ws, nowSec, ruleDefault](const std::string& k) {
            const auto o = optionsUi.worldOverride.find(k);
            if (o != optionsUi.worldOverride.end() && nowSec - o->second.second < 2.0)
                return o->second.first;
            const auto it = ws.rules.find(k);
            return it == ws.rules.end() ? ruleDefault(k) : it->second;
        };
        const auto run = [live](const std::string& cmd) {
            if (live)
                live->SendCommand(cmd);
        };
        const auto setRule = [this, run, nowSec](const std::string& k, int v, bool boolean) {
            optionsUi.worldOverride[k] = {v, nowSec};
            run("gamerule " + k + " " + (boolean ? (v != 0 ? "true" : "false") : std::to_string(v)));
        };
        const auto head = [&](const std::string& text) {
            m.Header(text);
        };
        const auto cyc = [&](const std::string& label, const std::vector<std::string>& names, int at,
                             bool enabled, std::function<void(int)> pick) {
            const int safe = std::clamp(at, 0, static_cast<int>(names.size()) - 1);
            m.rows.push_back({label, names[static_cast<size_t>(safe)], -1.0f, [=](float, bool click) {
                                  if (click && enabled)
                                      pick((safe + 1) % static_cast<int>(names.size()));
                              }});
            m.rows.back().locked = !enabled;
        };
        const auto rule = [&](const std::string& label, const std::string& key, bool enabled) {
            const bool on = ruleValue(key) != 0;
            m.rows.push_back({label, OnOff(on), -1.0f, [=](float, bool click) {
                                  if (click && enabled)
                                      setRule(key, on ? 0 : 1, true);
                              }});
            m.rows.back().locked = !enabled;
        };
        const auto ruleSlider = [&](const std::string& label, const std::string& key, int maxValue,
                                    const char* suffix, bool enabled) {
            const int v = std::clamp(ruleValue(key), 0, maxValue);
            m.rows.push_back({label, std::to_string(v) + suffix,
                              static_cast<float>(v) / static_cast<float>(maxValue), [=](float f, bool) {
                                  if (enabled)
                                      setRule(key,
                                              static_cast<int>(std::lround(std::clamp(f, 0.0f, 1.0f) *
                                                                           static_cast<float>(maxValue))),
                                              false);
                              }});
        };
        head("Game");
        static const char* const kDiff[] = {"peaceful", "easy", "normal", "hard"};
        cyc(i18n::TrOr("options.difficulty", "Difficulty"), {"Peaceful", "Easy", "Normal", "Hard"},
            ws.difficulty, isOp, [=](int i) {
                run(std::string("difficulty ") + kDiff[i]);
            });
        static const char* const kModes[] = {"survival", "creative", "adventure"};
        cyc("Default Mode", {"Survival", "Creative", "Adventure"}, ws.worldGameMode, isOp, [=](int i) {
            run(std::string("defaultgamemode ") + kModes[i]);
        });
        static const char* const kPersonal[] = {"survival", "creative", "adventure", "spectator"};
        cyc("Your Game Mode", {"Survival", "Creative", "Adventure", "Spectator"}, live ? live->GameType() : 0,
            isOp, [=](int i) {
                run(std::string("gamemode ") + kPersonal[i]);
            });
        head("World");
        rule("Friendly Fire", "pvp", isOp);
        rule("Show Coordinates", "showcoordinates", isOp);
        rule("Player Waypoints", "locatorbar", isOp);
        rule("Show Days Played", "showdaysplayed", isOp);
        rule("Fire Spreads", "dofiretick", isOp);
        rule("Recipes Unlocking", "recipesunlock", isOp);
        rule("TNT Explodes", "tntexplodes", isOp);
        rule("Respawn Blocks Explode", "respawnblocksexplode", isOp);
        rule("Mob Loot", "domobloot", isOp);
        rule("Natural Regeneration", "naturalregeneration", isOp);
        rule("Tile Drops", "dotiledrops", isOp);
        rule("Immediate Respawn", "doimmediaterespawn", isOp);
        ruleSlider("Skip Night By Sleeping", "playerssleepingpercentage", 100, "%", isOp);
        ruleSlider("Respawn Radius", "spawnradius", 128, " blocks", isOp);
        head("Cheats");
        {
            const auto co = optionsUi.worldOverride.find("commandsenabled");
            const bool on = (co != optionsUi.worldOverride.end() && nowSec - co->second.second < 3.0)
                                ? co->second.first != 0
                                : (!live || ws.commandsEnabled);
            m.rows.push_back(
                {"Activate Cheats", OnOff(on), -1.0f, [=, this](float, bool click) {
                     if (click && isOp) {
                         optionsUi.worldOverride["commandsenabled"] = {on ? 0 : 1, nowSec};
                         if (live)
                             live->SendSettingsCommand(std::string("changesetting allow-cheats ") +
                                                       (on ? "false" : "true"));
                         else
                             run(std::string("changesetting allow-cheats ") + (on ? "false" : "true"));
                     }
                 }});
            m.rows.back().locked = !isOp;
        }
        rule("Normal Day/Night Cycle", "dodaylightcycle", cheats);
        {
            const bool always = ruleValue("dodaylightcycle") == 0;
            m.rows.push_back({"Always Day", OnOff(always), -1.0f, [=, this](float, bool click) {
                                  if (click && cheats) {
                                      optionsUi.worldOverride["dodaylightcycle"] = {always ? 1 : 0, nowSec};
                                      run(always ? "alwaysday false" : "alwaysday true");
                                  }
                              }});
            m.rows.back().locked = !cheats;
        }
        rule("Keep Inventory", "keepinventory", cheats);
        rule("Mob Spawn Normally", "domobspawning", cheats);
        rule("Mob Griefing", "mobgriefing", cheats);
        rule("Entities Drop Loot", "doentitydrops", cheats);
        rule("Normal Weather Cycle", "doweathercycle", cheats);
        rule("Command Blocks Enabled", "commandblocksenabled", cheats);
        ruleSlider("Tick Speed", "randomtickspeed", 100, "", cheats);
        m.rows.push_back({"Reset Tick Speed", "", -1.0f, [=](float, bool click) {
                              if (click && cheats)
                                  setRule("randomtickspeed", 1, false);
                          }});
    }

    void PauseScreen::BuildModsOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.mods", "Mods");
        auto& mm = services.manager;
        m.rows.push_back({"Reload All Mods", "", -1.0f, [&mm](float, bool click) {
                              if (click)
                                  mm.ReloadAll();
                          }});
        m.Toggle("Hot Reload On Save", services.options.hotReload);
        const auto infos = mm.List();
        if (infos.empty())
            m.rows.push_back(
                {"No mods (folders or .zip files) in", mm.Directory(), -1.0f, [](float, bool) {}});
        for (const mods::ModInfo& info : infos) {
            const std::string name = info.name;
            std::string state = info.enabled ? info.state : std::string("disabled");
            if (!info.error.empty())
                state += " - " + info.error.substr(0, 24);
            m.rows.push_back({name, state, -1.0f, [this, name](float, bool click) {
                                  if (!click)
                                      return;
                                  services.toggleMod(name);
                              }});
        }
    }

    void PauseScreen::BuildMainOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.Slider(i18n::TrOr("options.fov", "FOV"),
                 std::to_string(static_cast<int>(std::lround(services.options.fov))),
                 (services.options.fov - 30.0f) / 80.0f, [this](float f) {
                     services.options.fov = std::round(30.0f + std::clamp(f, 0.0f, 1.0f) * 80.0f);
                 });
        m.rows.back().wide = true;
        m.Nav(i18n::TrOr("perlin.wardrobe.skinCustomization", "Skin Customization..."), 9);
        m.Nav(i18n::TrOr("options.sounds.title", "Music & Sounds..."), 2);
        m.Nav(i18n::TrOr("options.videoTitle", "Video Settings..."), 1);
        m.Nav(i18n::TrOr("options.controls", "Controls..."), 3);
        m.Nav(i18n::TrOr("options.language", "Language..."), 6);
        m.Nav(i18n::TrOr("options.chat", "Chat Settings..."), 12);
        m.Nav(i18n::TrOr("resourcePack.title", "Resource Packs..."), 7);
        m.Nav(i18n::TrOr("perlin.shaderPacks", "Shader Packs..."), 8);
        m.Nav(i18n::TrOr("perlin.options.perlin", "Perlin Settings..."), 4);
        m.Nav(i18n::TrOr("perlin.options.storage", "Storage..."), 13);
    }

    void PauseScreen::BuildChatOptions(OptionsModel& m, PauseFrame&) {
        m.title = i18n::TrOr("options.chat.title", "Chat Settings");
        auto& c = services.options.chat;
        const auto fraction = [&m](const char* key, const char* fallback, float& ref, std::string shown) {
            m.Slider(i18n::TrOr(key, fallback), std::move(shown), ref, [&ref](float f) {
                ref = Snap(f, 100.0f);
            });
        };
        const auto px = [](float v, float range, float min) {
            return std::to_string(static_cast<int>(std::floor(v * range + min))) + "px";
        };
        fraction("options.chat.opacity", "Chat Text Opacity", c.textOpacity,
                 Percent(c.textOpacity * 0.9f + 0.1f));
        fraction("options.accessibility.text_background_opacity", "Text Background Opacity",
                 c.backgroundOpacity, Percent(c.backgroundOpacity));
        m.Slider(i18n::TrOr("options.chat.scale", "Chat Text Size"), Percent(std::max(0.1f, c.scale)),
                 (c.scale - 0.1f) / (kChatMaxScale - 0.1f), [&c](float f) {
                     c.scale = 0.1f + Snap(f, (kChatMaxScale - 0.1f) * 100.0f) * (kChatMaxScale - 0.1f);
                 });
        fraction("options.chat.line_spacing", "Line Spacing", c.lineSpacing, Percent(c.lineSpacing));
        const auto pixels = [&](const char* key, const char* fallback, float& ref, float range, float min,
                                float maxFraction) {
            m.Slider(i18n::TrOr(key, fallback), px(ref, range, min), ref / maxFraction,
                     [&ref, range, min, maxFraction](float f) {
                         const float pxValue =
                             std::round(std::clamp(f, 0.0f, 1.0f) * maxFraction * range + min);
                         ref = (pxValue - min) / range;
                     });
        };
        pixels("options.chat.width", "Width", c.width, 280.0f, 40.0f, kChatMaxWidth);
        pixels("options.chat.height.focused", "Focused Height", c.focusedHeight, 160.0f, 20.0f,
               kChatMaxHeight);
        pixels("options.chat.height.unfocused", "Unfocused Height", c.unfocusedHeight, 160.0f, 20.0f,
               kChatMaxHeight);
        m.Toggle(i18n::TrOr("perlin.options.chat.bottom", "Bottom Chat"), c.bottom);
        OptRow reset{i18n::TrOr("controls.reset", "Reset"), "", -1.0f, [this](float, bool click) {
                         if (click)
                             services.options.chat = ChatSettings{};
                     }};
        reset.wide = true;
        m.rows.push_back(reset);
    }

    void PauseScreen::BuildPerlinOptions(OptionsModel& m, PauseFrame& f) {
        [[maybe_unused]] auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down,
                                clickReady] = f;
        m.title = i18n::TrOr("perlin.options.perlin.title", "Perlin Settings");
        const auto head = [&](const std::string& text) {
            m.Header(text);
        };
        head(i18n::TrOr("perlin.options.header.graphics", "Graphics"));
        {
            std::vector<std::pair<std::string, std::string>> apis = {{"auto", "Auto"}};
            for (conduit::api api : conduit::compiled_apis())
                apis.emplace_back(conduit::api_id(api), conduit::api_name(api));
            size_t at = 0;
            for (size_t i = 0; i < apis.size(); i++)
                if (apis[i].first == services.options.renderer)
                    at = i;
            const size_t last = apis.size() - 1;
            const std::string label =
                apis[at].second +
                (services.options.renderer != services.runningRenderer ? " (restart to apply)" : "");
            m.Slider("Renderer", label, last ? static_cast<float>(at) / static_cast<float>(last) : 0.0f,
                     [this, apis, last](float f) {
                         services.options.renderer =
                             apis[static_cast<size_t>(
                                      std::lround(std::clamp(f, 0.0f, 1.0f) * static_cast<float>(last)))]
                                 .first;
                     });
            m.rows.back().wide = true;
        }
        head(i18n::TrOr("perlin.options.header.network", "Network"));
        m.rows.push_back({i18n::TrOr("perlin.options.versionMismatchAsk", "Ask On Version Mismatch"),
                          OnOff(!services.options.versionMismatchNoAsk), -1.0f, [this](float, bool click) {
                              if (click) {
                                  services.options.versionMismatchNoAsk =
                                      !services.options.versionMismatchNoAsk;
                                  services.setVersionMismatchNoAsk(services.options.versionMismatchNoAsk);
                              }
                          }});
        if (services.discordSupported()) {
            head("Discord");
            m.Toggle(i18n::TrOr("perlin.options.discordPresence", "Discord Status"),
                     services.options.discordPresence);
            m.rows.back().wide = true;
            if (services.options.discordPresence) {
                m.Toggle(i18n::TrOr("perlin.options.discordShowServer", "Show Server in Discord"),
                         services.options.discordShowServer);
                m.Toggle(i18n::TrOr("perlin.options.discordJoin", "Discord Friends Can Join"),
                         services.options.discordJoin);
            }
        }
        head(i18n::TrOr("perlin.options.header.app", "App"));
        m.Nav("Logs...", 14);
        m.rows.back().wide = true;
        if (services.updateSupported())
            m.Toggle(i18n::TrOr("perlin.options.autoUpdate", "Auto Update"), services.options.autoUpdate);
        m.Toggle("Hot Reload On Save", services.options.hotReload);
        m.rows.back().wide = !services.updateSupported();
#ifndef __ANDROID__
        m.rows.push_back({i18n::TrOr("perlin.options.dataFolder", "Open Data Folder"), "", -1.0f,
                          [this](float, bool click) {
                              if (!click)
                                  return;
                              std::error_code ec;
                              services.openUrl(
                                  "file://" +
                                  std::filesystem::absolute(paths::DataDir(), ec).generic_string());
                          }});
        m.rows.back().wide = true;
#endif
    }

}
