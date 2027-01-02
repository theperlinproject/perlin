#include "client/screen/PauseNavigation.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include "client/ui/TextFieldRuns.hpp"
#include "SettingsView.hpp"

namespace perlin::screen {
    void PauseScreen::ApplyDrafts() {
        auto& options = services.options;
        panel.pendingLimits.Apply(options.vsync, options.maxFps, options.backgroundFps);
        panel.ApplyRenderDistance(options.renderDistance);
        panel.typed = false;
        if (panel.pendingMods) {
            options.disabledMods = std::move(*panel.pendingMods);
            panel.pendingMods.reset();
            services.manager.SetDisabled(options.disabledMods);
        }
        panel.profiles.message.clear();
        CommitPanelPacks();
    }

    void PauseScreen::KeepClosedPanel() {
        if (!panelSaved)
            return;
        if (panel.typed)
            ApplyDrafts();
        else
            CommitPanelPacks();
    }

    void PauseScreen::UpdateSettingsPanel(OptionsModel& m, PauseFrame& f) {
        using settings::Page;
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        const bool capturing = optionsUi.bindCapture >= 0;
        if (capturing) {
            CaptureBinding(f);
            panel.refresh = {};
        }
        settings::SettingsView v(guiW, guiH);
        v.down = down;
        auto& l = v.layout;
        v.Arrange(m.rows);

        const float x = mx / scale, y = my / scale;
        const bool click = !capturing && down && !leftDown && clickReady;
        leftDown = down;
        const bool right = host.input.IsMouseDown(Mouse::Right);
        const bool edit = !capturing && right && !optionsUi.rightDown && clickReady && !down;
        optionsUi.rightDown = right;
        if (!down) {
            if (panel.scalePreview >= 0) {
                services.options.SetGuiScale(std::round(panel.scalePreview * 4));
                panel.scalePreview = -1;
            }
            optionsUi.drag = -1;
            panel.scrolling = 0;
        }
        const bool inside = y >= l.top + 2 && y < l.bottom - 2;
        const bool side = x >= l.left && x < l.split;
        const bool content = x >= l.split + 5 && x < l.right;
        if (panel.dropdown >= 0 &&
            (panel.dropdown >= static_cast<int>(m.rows.size()) ||
             m.rows[panel.dropdown].label != panel.dropdownLabel || m.rows[panel.dropdown].items.empty()))
            panel.dropdown = -1;
        if (inside && !down && !capturing && panel.dropdown < 0 && (side || content))
            (side ? panel.sideScroll : optionsUi.scroll) -= host.inputManager.Scroll() * 22.f;

        if (panel.packDrag >= 0 && down && content) {
            if (y < l.top + 10)
                optionsUi.scroll -= 3;
            if (y >= l.bottom - 10)
                optionsUi.scroll += 3;
        }
        auto scroll = [&](int id, int edge, int height, float& pos) {
            const float limit = std::max(0, height - l.viewport());
            pos = std::clamp(pos, 0.f, limit);
            auto bar = [&] {
                return ui::MakeScrollbar(edge - 6, l.top + 2, l.viewport(), height, pos, limit, 12, 5);
            };
            auto track = bar();
            if (click && panel.dropdown < 0 && track.Contains(x, y)) {
                panel.scrolling = id;
                panel.grab = track.Grab(y);
            }
            if (panel.scrolling == id) {
                pos = track.ScrollFor(y, panel.grab);
                track = bar();
            }
            return track;
        };
        v.sideBar = scroll(1, l.split, l.sideHeight, panel.sideScroll);
        v.bar = scroll(2, l.right, l.height, optionsUi.scroll);
        v.side = static_cast<int>(panel.sideScroll);
        v.scroll = static_cast<int>(optionsUi.scroll);
        if (inside && !panel.scrolling) {
            if (side && x < l.split - 6) {
                const int local = static_cast<int>(y) - l.top - 2 + v.side;
                for (int i = 0; i < settings::count; ++i)
                    if (local >= l.nav[i] && local < l.nav[i] + 19)
                        v.navHover = i;
            } else if (content && x < l.right - 6) {
                const int local = static_cast<int>(y) - l.top - 2 + v.scroll;
                if (local < l.height) {
                    int i = static_cast<int>(std::upper_bound(l.row.begin(), l.row.end(), local) -
                                             l.row.begin()) -
                            1;
                    if (i >= 0 && !m.rows[i].header &&
                        (edit || v.HitControl(m.rows[i], x, y, i) || v.HitValue(m.rows[i], x, y, i)))
                        v.hover = i;
                }
            }
        }
        v.reset = panel.search.empty() && panel.page != Page::World && panel.page != Page::Shaders &&
                  panel.page != Page::Storage && panel.page != Page::Profiles;
        if (panel.packDrag >= 0 && !down) {
            if (v.hover >= 0 && std::abs(y - panel.packStart) > 3)
                panel.MovePack(panel.packDrag, m.rows[v.hover].packIndex);
            panel.packDrag = -1;
        }
        if (click && v.navHover >= 0)
            panel.dropdown = -1;
        if (panel.dropdown >= 0) {
            const int i = panel.dropdown;
            auto& row = m.rows[i];
            const int total = static_cast<int>(row.items.size());
            const int height = (i + 1 < static_cast<int>(l.row.size()) ? l.row[i + 1] : l.height) - l.row[i];
            const auto popup = settings::SettingsPopup::Place(
                l.top + 2, l.bottom - 2, v.RowY(i) + height / 2 - 10, 20, total,
                panel.first - static_cast<int>(host.inputManager.Scroll() * 2));
            panel.first = popup.first;
            v.visible = popup.visible;
            v.dropY = popup.y;
            v.dropW = l.control;
            v.dropX = l.right - 12 - v.dropW;
            const int span = 18 * v.visible;
            const auto bar = ui::MakeScrollbar(v.dropX + v.dropW - 7, v.dropY, span, 18 * total, panel.first,
                                               total - v.visible, 4, 7);
            if (click && bar.Contains(x, y)) {
                panel.scrolling = 3;
                panel.grab = bar.Grab(y);
            }
            if (panel.scrolling == 3) {
                panel.first = static_cast<int>(std::lround(bar.ScrollFor(y, panel.grab)));
            } else if (x >= v.dropX && x < v.dropX + v.dropW && y >= v.dropY && y < v.dropY + span)
                v.hot = panel.first + static_cast<int>(y - v.dropY) / 18;
            v.hover = i;
            if ((click || edit) && panel.scrolling != 3) {
                if (click && v.hot >= 0 && row.select && !row.locked) {
                    row.select(v.hot);
                    if (row.category != Page::World && !row.action)
                        panel.changed.set(static_cast<size_t>(row.category));
                }
                panel.dropdown = -1;
                optionsUi.signature.clear();
                return;
            }
        } else if (click || edit) {
            optionsUi.typingRow = -1;
            panel.focused = click && y >= l.margin && y < l.margin + 20 && x >= l.left && x < l.right;
            if (panel.focused && x >= l.right - 53 && !panel.search.empty()) {
                panel.search.clear();
                optionsUi.scroll = 0;
            } else if (click && v.navHover >= 0) {
                panel.Open(static_cast<Page>(v.navHover), optionsUi.scroll);
                optionsUi.signature.clear();
                return;
            } else if (click && y >= l.footer && y < l.footer + 20) {
                auto button = [&](int start) {
                    return x >= start && x < start + l.button;
                };
                if ((panel.back || panel.shaderEditor) && panel.search.empty() && x >= l.left &&
                    x < l.left + std::max(l.button, 62)) {
                    panel.Back(optionsUi.scroll);
                    optionsUi.signature.clear();
                    return;
                }
                const bool done = button(l.right - l.button);
                if (done || (panel.changed.any() && button(l.right - 2 * l.button - 4))) {
                    ApplyDrafts();
                    services.options.Save();
                    if (!done) {
                        *panelSaved = services.options;
                        panel.changed.reset();
                        optionsUi.signature.clear();
                        return;
                    }
                    view = pause_view::kMenu;
                    signature.clear();
                    optionsUi.signature.clear();
                    hud.Overlay().ClearOverlay();
                    return;
                }
                if (v.reset && x >= l.left && x < l.left + std::max(l.button, 62)) {
                    RestorePanelPage(panel.page, Options{}, f);
                    panel.changed.set(static_cast<size_t>(panel.page));
                } else if (panel.changed.any() && button(l.right - 3 * l.button - 8)) {
                    for (int i = 0; i < settings::count; ++i)
                        if (panel.changed.test(i))
                            RestorePanelPage(static_cast<Page>(i), *panelSaved, f);
                    panel.pendingLimits = {};
                    panel.pendingRenderDistance.reset();
                    panel.pendingMods.reset();
                    panel.profiles.message.clear();
                    panel.typed = false;
                    panel.changed.reset();
                    services.options.Save();
                }
            } else if (v.hover >= 0) {
                auto& r = m.rows[v.hover];
                const int end = v.PackEnd();
                const int ty = v.ToolY(v.RowY(v.hover), v.Height(v.hover), bool(r.clearKey));
                const bool tools = y >= ty && y < ty + 20 && x >= end - v.ToolsWidth() && x < end;
                if (click && v.HitGear(r, x, y, v.hover)) {
                    r.configure();
                    optionsUi.signature.clear();
                    return;
                } else if (click && r.selection && r.configure && x >= end - 78 && x < end - 20) {
                    const int top = v.RowY(v.hover) + v.Height(v.hover) / 2 - 10;
                    if (y < top || y >= top + 20)
                        return;
                    r.configure();
                    optionsUi.signature.clear();
                    return;
                } else if (click && !r.locked && r.clearKey) {
                    if (!tools)
                        return;
                    if (x >= end - v.ActionWidth()) {
                        if (r.resetKey)
                            r.resetKey();
                    } else if (x >= end - v.ActionStep() - v.ActionWidth() && x < end - v.ActionStep()) {
                        if (r.value != "Unbound")
                            r.clearKey();
                    } else if (r.addKey && x >= end - v.AddOffset() && x < end - 2 * v.ActionStep())
                        r.addKey();
                    else if (x < end - v.ToolsWidth() + v.BindingWidth(r) && r.apply)
                        r.apply(0, true);
                } else if (click && r.packIndex >= 0) {
                    if (tools && x >= end - v.packTools) {
                        if (x >= end - v.packButton) {
                            r.apply(0, true);
                            panel.changed.set(size_t(Page::Resources));
                        } else {
                            const int local = int(x) - (end - v.packTools);
                            if (local % v.packStep < 18)
                                panel.MovePack(r.packIndex, r.packIndex + (local >= v.packStep ? 1 : -1));
                        }
                    } else if (r.packIndex < panel.MovableCount()) {
                        panel.packDrag = r.packIndex;
                        panel.packStart = y;
                    }
                } else if (click && !r.locked && r.select && !r.items.empty()) {
                    panel.dropdown = v.hover;
                    panel.dropdownLabel = r.label;
                    panel.first = 0;
                    auto current = std::find(r.items.begin(), r.items.end(), r.value);
                    if (current != r.items.end())
                        panel.first = std::max(0, int(current - r.items.begin()) - 2);
                    optionsUi.signature.clear();
                    return;
                } else if (!r.locked && r.apply && (r.fraction < 0 || x >= v.ControlX())) {
                    if ((edit && r.category != Page::World && r.fraction >= 0 && r.numericInput) ||
                        (click && v.HitValue(r, x, y, v.hover))) {
                        optionsUi.typingRow = v.hover;
                        optionsUi.typingKey =
                            options_detail::PageKey(pause_view::kOptions, options_page::kMain);
                        optionsUi.typingText.clear();
                        optionsUi.typingCommit = false;
                    } else if (click) {
                        if (r.fraction >= 0) {
                            optionsUi.drag = v.hover;
                            panel.dragX = x;
                            optionsUi.dragLabel = r.label;
                        }
                        if (!r.action && r.category != Page::World &&
                            (r.reset || !r.value.empty() || r.fraction >= 0))
                            panel.changed.set(static_cast<size_t>(r.category));
                        if (r.stops == 5)
                            panel.scalePreview = v.Fraction(x);
                        else
                            r.apply(v.Fraction(x), true);
                    }
                }
            }
        } else if (down && optionsUi.drag >= 0 && x != panel.dragX) {
            panel.dragX = x;
            if (m.rows[optionsUi.drag].stops == 5)
                panel.scalePreview = v.Fraction(x);
            else
                m.rows[optionsUi.drag].apply(v.Fraction(x), false);
        }

        if (panel.scalePreview >= 0 && optionsUi.drag >= 0) {
            auto& scaleRow = m.rows[optionsUi.drag];
            const int step = static_cast<int>(std::lround(panel.scalePreview * 4));
            scaleRow.fraction = step / 4.f;
            scaleRow.value = step ? std::to_string(step) : i18n::TrOr("options.guiScale.auto", "Auto");
        }
        if (view != pause_view::kOptions || optionsUi.page != options_page::kMain || optionsUi.touchEditing ||
            !IsOpen()) {
            optionsUi.drag = -1;
            optionsUi.signature.clear();
            return;
        }
        const std::string input = ui::TextFieldPlain(panel.search, panel.focused);
        std::string key = "panel|" + input;
        if (panel.motionPreview && panel.page == Page::Hud && !panel.motionScreen &&
            services.options.betterUiAnimations && services.options.uiMotion.chat.enabled) {
            for (size_t i = 0; i < m.rows.size(); ++i) {
                if (!m.rows[i].drawPreview || l.row[i] - v.scroll > l.viewport() ||
                    l.row[i] - v.scroll < -100)
                    continue;
                panel.refresh = now + std::chrono::milliseconds(16);
                key += "|" + std::to_string(
                                 std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch())
                                     .count() /
                                 16);
                break;
            }
        }
        for (int val : {guiW, guiH, v.scroll, v.side, v.hover, v.navHover, static_cast<int>(panel.page),
                        int(panel.changed.any()), int(panel.focused), panel.dropdown, panel.first, v.hot,
                        int(panel.back), int(panel.shaderEditor), panel.packDrag, int(down)})
            key += "|" + std::to_string(val);
        for (const auto& r : m.rows)
            key += "|" + r.label + "|" + r.description + "|" + r.icon + "|" + r.value +
                   (r.configure ? "gear" : "") + (r.addKey ? "more" : "") + std::to_string(r.packIndex) +
                   (r.locked     ? "-"
                    : r.resetKey ? "!"
                                 : "+") +
                   std::to_string(r.fraction);
        if (key != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = std::move(key);
            SubmitPackOverlay(hud, settings::Draw(m, panel, v, guiW, guiH, input), "settings");
        }
        hud.Overlay().MouseMove(x, y);
        hud.UpdateOverlay(fbW, fbH, scale);
    }
}
