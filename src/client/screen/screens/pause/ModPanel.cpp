#include "PauseFrame.hpp"
#include "options/SettingsView.hpp"
#include "client/ui/ModCardLayout.hpp"
#include "client/ui/PanelText.hpp"
#include "client/ui/TextFieldRuns.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"

namespace perlin::screen {
    namespace {
        using namespace mod_panel;
        using ui::panel_text::Text;
        using ui::panel_text::Fit;
        namespace kit = ui::kit;
        constexpr const char* orders[] = {"Favorites first", "Z-A", "Enabled first", "A-Z"};
        void Stars(ui::UiAssets& assets) {
            if (assets.HasHead("ward:gold") && assets.HasHead("ward:gray"))
                return;
            std::string bytes;
            Texture t;
            if (!resources::Read("ui/wardrobe/favorites.png", bytes) ||
                !LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), t))
                return;
            for (size_t j = 0; j < t.pixels.size(); j += 4)
                if (t.pixels[j] <= 71)
                    t.pixels[j + 3] = 0;
            assets.SetHead("ward:gold", t);
            for (size_t j = 0; j < t.pixels.size(); j += 4)
                std::fill_n(t.pixels.data() + j, 3, 104);
            assets.SetHead("ward:gray", std::move(t));
        }
        void Button(ui::SceneBuilder& b, Rect r, std::string id, std::string label, bool off = false,
                    bool selected = false) {
            auto& node = kit::Button(b, id, r.x, r.y, r.w, kit::Plain(Fit(label, r.w - 6)), off);
            if (selected)
                node.cls += " latched";
        }
        void FrameBox(ui::SceneBuilder& b, Rect r, const char* color) {
            kit::Rect(b, r.x, r.y, r.w, r.h, "#08090b");
            kit::Rect(b, r.x + 1, r.y + 1, r.w - 2, r.h - 2, color);
        }
        void PrepareRows(OptionsModel& model, settings::View& v, const Layout& box) {
            v.mod = true;
            auto& l = v.layout;
            l.start = box.right;
            l.right = box.end;
            l.top = box.body;
            l.bottom = box.bottom;
            l.Columns();
            v.Arrange(model.rows);
        }
    }

    void PauseScreen::CloseModEditor() {
        auto& b = packUi.browser;
        if (!b.editing.empty()) {
            services.manager.SettingsClosed(b.editing);
            b.editing.clear();
            b.opened.clear();
        }
        b.hint = {};
        b.Dismiss();
    }

    void PauseScreen::UpdateModPanel(PauseFrame& f, const PackMenuInput& in,
                                     const std::vector<const mods::ModInfo*>& shown,
                                     const std::vector<ui::ModEntry>& entries, int selected,
                                     const ui::ModDetail& detail) {
        using namespace mod_panel;
        auto& s = packUi.browser;
        auto& opts = services.options;
        auto& mm = services.manager;
        auto& search = packUi.modSearch;
        auto& scroll = packUi.modScroll;
        auto& offset = packUi.modDetailScroll;
        auto& id = packUi.modSelected;
        auto& hud = f.hud;
        const int w = f.guiW, h = f.guiH;
        const Layout l(w, h);
        const float x = in.gx, y = in.gy;
        bool click = in.click;
        leftDown = f.down;
        const auto* info = selected < 0 ? nullptr : shown[selected];
        const bool editor = detail.hasSettings && s.tab == Settings;
        auto& source = packUi.script;
        const bool canEdit = info && (info->path.ends_with(".lua") || info->path.ends_with(".luau")) &&
                             !info->source.ends_with(".zip") && !info->source.ends_with(".perlinmod");
        const bool editButton = canEdit && !editor;
        if (!source.id.empty()) {
            const auto save = l.Action(2), back = l.Action(3);
            if (click && back.Has(x, y))
                source.close = true;
            if (source.close) {
                source.close = false;
                if (source.discard || source.saved == source.text || source.path.empty()) {
                    source = {};
                    ui::TextEdit::Focused().Reset();
                    optionsUi.signature.clear();
                    return;
                }
                source.discard = true;
                source.message = "Unsaved edits. Press Discard again to close.";
            }
            if (source.save || (click && save.Has(x, y))) {
                source.save = false;
                if (!source.path.empty() && source.Save())
                    mm.ReloadMod(source.id);
            }
            const int top = l.margin + 21, left = l.margin + 36;
            const int visible = std::max(1, (l.footer - top - 19) / 12);
            const int row = source.Row();
            if (source.reveal) {
                source.first = std::clamp(source.first, row - visible + 1, row);
                source.reveal = false;
            }
            source.first =
                std::clamp(source.first - int(in.wheel), 0, std::max(0, int(source.lines.size()) - visible));
            const auto face = ui::draw::FaceFromFamily("minecraft", 8, false, false);
            const int available = w - left - l.margin - 5;
            auto skip = [&](int i) {
                if (i != row)
                    return size_t(0);
                auto line = source.Line(i);
                size_t at = std::min(source.cursor - source.lines[i], line.size());
                size_t start = at > size_t(std::max(1, available)) ? at - available : 0;
                while (start < at &&
                       ((line[start] & 0xc0) == 0x80 ||
                        ui::draw::ExactStringWidth(face, line.substr(start, at - start)) > available - 14))
                    ++start;
                return start;
            };
            if (click && x >= l.margin && x < l.end && y >= top && y < top + visible * 12) {
                int i = std::min(int(source.lines.size()) - 1, source.first + int(y - top) / 12);
                auto line = source.Line(i);
                size_t start = skip(i), at = start;
                while (at < line.size()) {
                    size_t next = at + 1;
                    while (next < line.size() && (line[next] & 0xc0) == 0x80)
                        ++next;
                    if (ui::draw::ExactStringWidth(face, line.substr(start, next - start)) > x - left + 2)
                        break;
                    at = next;
                }
                source.cursor = source.lines[i] + at;
            }
            std::string status = source.message;
            if (status.empty() || status == "Saved") {
                if (info && source.id == info->name && !info->error.empty())
                    status = info->error;
                else if (status.empty())
                    status = "Ctrl+S to save";
            }
            size_t pos, a, z;
            ui::TextEdit::Focused().State(source.text, pos, a, z);
            if (pos != source.cursor)
                a = z = source.cursor;
            std::string key = "luau|" + source.id + "|" + status + "|" + std::to_string(source.cursor) + "|" +
                              std::to_string(source.first) + "|" + std::to_string(w) + "|" +
                              std::to_string(h) + "|" + std::to_string(a) + "|" + std::to_string(z) + "|" +
                              std::to_string(source.revision);
            if (optionsUi.signature != key || !hud.Overlay().HasOverlay()) {
                optionsUi.signature = std::move(key);
                ui::SceneDoc doc;
                doc.scene.theme = ui::Theme::Options;
                ui::SceneBuilder b(doc.scene.nodes);
                kit::Dim(b, w, h, 180);
                FrameBox(b, {l.margin, l.margin, w - 2 * l.margin, l.footer - l.margin - 4}, "#11151bf8");
                Text(b, l.margin + 6, l.margin + 6, w - 2 * l.margin - 12,
                     source.id + "   /   Luau" + (source.text == source.saved ? "" : "   *"));
                for (int j = 0; j < visible && j + source.first < int(source.lines.size()); ++j) {
                    int i = source.first + j, py = top + 12 * j;
                    if (i == row)
                        kit::Rect(b, l.margin + 2, py - 2, w - 2 * l.margin - 4, 12, "#243043");
                    Text(b, l.margin + 2, py, 29, std::to_string(i + 1), "#94a7bf", false, true);
                    auto start = skip(i);
                    auto line = source.Line(i).substr(start, std::max(1, available));
                    auto base = source.lines[i] + start;
                    const auto pixel = [&](size_t p) {
                        return left +
                               int(ui::draw::ExactStringWidth(
                                   face, line.substr(0, std::clamp(p, base, base + line.size()) - base)));
                    };
                    if (a < z && z > base && a < base + line.size()) {
                        int first = std::min(l.end - 5, pixel(a)), last = std::min(l.end - 5, pixel(z));
                        kit::Rect(b, first, py - 1, last - first, 10, "#365c90");
                    }
                    Text(b, left, py, available, std::string(line), "#eef4ff");
                    if (i == row)
                        kit::Rect(b, pixel(source.cursor), py - 1, 1, 10, "#ffffff");
                }
                Text(b, l.margin + 6, l.footer - 16, w - 2 * l.margin - 12, status, "#bbd6fc");
                Button(b, save, "scriptSave", "Save", source.path.empty());
                Button(b, back, "scriptBack", source.discard ? "Discard" : "Back");
                SubmitPackOverlay(hud, doc, "mods");
            }
            hud.Overlay().MouseMove(x, y);
            hud.UpdateOverlay(f.fbW, f.fbH, services.options.guiScale);
            return;
        }
        if (!s.editing.empty() && (!editor || s.editing != id))
            CloseModEditor();
        if (!s.target.empty() && (!info || id != s.target || info->requested != s.requested))
            s.Dismiss();
        const auto favorite = [&](const std::string& key) {
            return std::ranges::find(opts.favoriteMods, key) != opts.favoriteMods.end();
        };
        OptionsModel model;
        settings::View v(w, h);
        v.down = f.down;
        if (editor) {
            s.editing = id;
            services.modRequest.settingsFor = id;
            packUi.modRowTips.clear();
            model.panel = true;
            BuildModSettingsOptions(model, f);
            for (auto& row : model.rows)
                if (row.restart && s.opened.try_emplace(row.keywords, row.value).first->second != row.value)
                    row.note = "Reloads when settings close.";
        }
        PrepareRows(model, v, l);
        auto& rows = model.rows;
        auto& layout = v.layout;
        const bool permissions = s.tab == Permissions;
        const bool access = permissions && info && info->requested;
        const Rect permissionButton{l.right + l.pad, l.bottom - 26, l.width - 2 * l.pad};
        std::string text;
        if (info && !editor) {
            if (permissions) {
                text = detail.permissions;
                if (text.empty())
                    text = "This mod requests no extra permissions.";
            } else if (s.tab == Details)
                text = detail.body;
            else
                text = entries[selected].desc + "\n\n" +
                       (info->needsApproval        ? "Review permissions to enable this mod."
                        : !info->enabled           ? "Enable this mod to use its settings."
                        : info->state == "loading" ? "Loading mod..."
                                                   : "This mod has no settings.");
        }
        // Measuring wrapped descriptions and long permission lists is independent of scrolling.
        if (s.measured != text || s.measuredWidth != l.width) {
            s.measured = text;
            s.measuredWidth = l.width;
            s.measuredHeight = int(std::ceil(ui::draw::MeasureWrappedTextHeight(
                                   ui::ParseFormatLines(text, ""), l.width - 2 * l.pad - 17))) +
                               16;
        }
        const int textWidth = l.width - 2 * l.pad - 17;
        const int content = editor ? layout.height : s.measuredHeight;
        const Rect list{l.margin, l.list, l.left, l.bottom - l.list - 2};
        const Rect body{l.right, l.body + 2, l.width, layout.viewport() - (access ? 27 : 0)};
        const Rect searchBox{l.margin, l.margin, l.end - l.margin, l.search};
        const int count = int(entries.size());
        if (count == 0)
            offset = 0;
        if (s.reveal && selected >= 0) {
            s.reveal = false;
            scroll = std::clamp(scroll, float(std::max(0, (selected + 1) * l.row - list.h)),
                                float(selected * l.row));
        }
        const int maxA = std::max(0, count * l.row - list.h), maxB = std::max(0, content - body.h);
        const auto listBar = [&] {
            return ui::MakeScrollbar(l.margin + l.left - 7, l.list, list.h, count * l.row, scroll, maxA);
        };
        const auto detailBar = [&] {
            return ui::MakeScrollbar(l.end - 7, body.y, body.h, content, offset, maxB);
        };
        const auto valid = [&](int i) {
            return i >= 0 && i < int(rows.size()) && rows[i].keywords == s.control;
        };
        if (s.dropdown >= 0 && (!valid(s.dropdown) || rows[s.dropdown].items.empty()))
            s.Dismiss();
        if (!f.down || !valid(s.drag))
            s.drag = -1;
        const bool free = s.popup == None && s.dropdown < 0;
        if (free && s.drag < 0) {
            if (list.Has(x, y))
                scroll -= in.wheel;
            if (body.Has(x, y))
                offset -= in.wheel;
        }
        scroll = std::clamp(scroll, 0.f, float(maxA));
        offset = std::clamp(offset, 0.f, float(maxB));
        const bool grabbed = free && (packUi.scrollA.Update(listBar(), x, y, click, f.down, scroll) ||
                                      packUi.scrollB.Update(detailBar(), x, y, click, f.down, offset));
        v.scroll = int(offset);
        v.bar = detailBar();
        const int hot =
            free && list.Has(x, y) && x < l.margin + l.left - 7 ? int(y - l.list + int(scroll)) / l.row : -1;
        if (body.Has(x, y) && x < l.end - 7 && free)
            for (int i = 0; i < int(rows.size()); ++i)
                if (y >= v.RowY(i) && y < v.RowY(i) + v.Height(i) && !rows[i].header)
                    v.hover = i;
        const bool touch = host.input.ActiveDevice() == InputDevice::Touch;
        const bool run = v.Explain(s.hint, rows, f.now,
                                   {.x = x,
                                    .y = y,
                                    .touch = touch,
                                    .press = in.click,
                                    .down = f.down,
                                    .blocked = !free || grabbed || s.drag >= 0});
        if (run && editor && !rows[v.hover].locked && rows[v.hover].apply)
            rows[v.hover].apply(0, true);
        const Rect sortBox = l.SortBox();
        const Rect choices = l.Orders(settings::Popup::step);
        const int sortHot = choices.Has(x, y) ? int(y - choices.y) / settings::Popup::step : -1;
        const int dw = std::min(w - 14, 270);
        const Rect modal{(w - dw) / 2, (h - 84) / 2, dw, 84};
        const Rect cancel{modal.x + 7, modal.y + 57, (dw - 18) / 2},
            ok{cancel.x + cancel.w + 4, cancel.y, cancel.w};
        // Opening the OS folder or dismissing this panel on press would hide the depressed frame.
        if (click || (!f.down && s.held.w)) {
            Rect button{};
            const auto test = [&](Rect r) {
                if (r.Has(x, y))
                    button = r;
            };
            if (free) {
                for (int i = 0; i < 4; ++i)
                    test(l.Action(i));
                test(l.RemoveButton());
                for (int i = 0; i < 3; ++i) {
                    test(l.Filter(i));
                    if (info)
                        test(l.Category(i));
                }
                if (access)
                    test(permissionButton);
            } else if (s.popup != None && s.popup != Sort) {
                test(cancel);
                test(ok);
            }
            click = s.ButtonClick(button, id, click, f.down);
        }
        auto ask = [&](Popup type) {
            s.popup = type;
            s.target = id;
            s.requested = info->requested;
        };
        auto changeTab = [&](int tab) {
            CloseModEditor();
            s.Select(tab);
            offset = 0;
        };
        auto close = [&] {
            CloseModEditor();
            s.focused = false;
        };
        if (s.popup == Sort) {
            if (click) {
                if (sortHot >= 0) {
                    s.sort = sortHot;
                    s.reveal = true;
                    scroll = 0;
                }
                s.Dismiss();
                return;
            }
        } else if (s.popup != None) {
            if (click && cancel.Has(x, y)) {
                s.Dismiss();
                return;
            }
            if (click && ok.Has(x, y)) {
                auto action = s.popup;
                s.Dismiss();
                if (action == Remove) {
                    CloseModEditor();
                    if (std::string failure; !mm.RemoveMod(id, failure)) {
                        ask(Remove);
                        s.failure = std::move(failure);
                        return;
                    }
                    // A mod that comes back later starts like a new one.
                    std::erase(opts.favoriteMods, id);
                    std::erase(opts.disabledMods, id);
                    std::erase_if(opts.approvedMods, [&](const auto& a) {
                        return a.starts_with(id + "=");
                    });
                    mm.SetDisabled(opts.disabledMods);
                    mm.SetApproved(opts.approvedMods);
                    opts.Save();
                    optionsUi.signature.clear();
                    return;
                }
                if (action == Reset && editor)
                    mm.ResetSettings(id);
                if (action == Approve && info->needsApproval)
                    services.toggleMod(id);
                if (action == Revoke && !info->needsApproval) {
                    std::erase_if(opts.approvedMods, [&](const auto& a) {
                        return a.starts_with(id + "=");
                    });
                    if (std::ranges::find(opts.disabledMods, id) == opts.disabledMods.end())
                        opts.disabledMods.push_back(id);
                    mm.SetDisabled(opts.disabledMods);
                    mm.SetApproved(opts.approvedMods);
                    opts.Save();
                }
                optionsUi.signature.clear();
                return;
            }
        } else if (s.dropdown >= 0) {
            auto& row = rows[s.dropdown];
            int n = int(row.items.size());
            auto pop = settings::Popup::Place(body.y, body.y + body.h,
                                              v.RowY(s.dropdown) + v.Height(s.dropdown) / 2 - 10, 20, n,
                                              s.first - int(in.wheel / 10));
            v.dropX = v.ControlX();
            v.dropW = layout.control;
            v.dropY = pop.y;
            v.visible = pop.visible;
            s.first = pop.first;
            constexpr int step = settings::Popup::step;
            Rect menu{v.dropX, v.dropY, v.dropW, step * v.visible};
            auto bar =
                ui::MakeScrollbar(menu.x + menu.w - 6, menu.y, menu.h, step * n, s.first, n - v.visible, 4);
            if (menu.Has(x, y))
                v.hot = s.first + int(y - menu.y) / step;
            if (!packUi.scrollB.Update(bar, x, y, click, f.down, s.first) && click) {
                if (v.hot >= 0 && row.select)
                    row.select(v.hot);
                s.Dismiss();
                return;
            }
        } else if (click && !grabbed) {
            s.focused = searchBox.Has(x, y);
            if (s.focused && x >= l.end - 50 && !search.empty()) {
                search.clear();
                scroll = 0;
                return;
            }
            if (l.Action(0).Has(x, y))
                OpenPackFolder(mm.Directory().empty() ? paths::DataDir() + "/mods" : mm.Directory());
            if (l.Action(3).Has(x, y)) {
                close();
                LeavePackMenu(f);
                return;
            }
            if (sortBox.Has(x, y)) {
                s.popup = Sort;
                return;
            }
            for (int i = 0; i < 3; ++i) {
                if (l.Filter(i).Has(x, y)) {
                    s.filter = i;
                    s.reveal = true;
                    scroll = 0;
                    return;
                }
                if (info && i != s.tab && l.Category(i).Has(x, y)) {
                    changeTab(i);
                    return;
                }
            }
            if (hot >= 0 && hot < count) {
                const auto& key = shown[hot]->name;
                if (x >= l.margin + l.left - 29 && y - (l.list + hot * l.row - int(scroll)) < l.row / 2 + 4) {
                    if (favorite(key))
                        std::erase(opts.favoriteMods, key);
                    else
                        opts.favoriteMods.push_back(key);
                    opts.Save();
                } else if (key != id) {
                    changeTab(Settings);
                    id = key;
                }
                return;
            }
            if (info) {
                if (l.Action(1).Has(x, y) && editButton) {
                    close();
                    ui::TextEdit::Focused().Reset();
                    source.Open(id, info->path);
                    return;
                }
                if (l.Action(1).Has(x, y) && editor)
                    ask(Reset);
                if (l.RemoveButton().Has(x, y)) {
                    ask(Remove);
                    return;
                }
                if (l.Action(2).Has(x, y) && info->enabled) {
                    close();
                    mm.ReloadMod(id);
                    optionsUi.signature.clear();
                    return;
                }
                if (l.SwitchBox().Has(x, y)) {
                    if (info->needsApproval) {
                        if (permissions)
                            ask(Approve);
                        else
                            changeTab(Permissions);
                        return;
                    } else {
                        close();
                        services.toggleMod(id);
                        return;
                    }
                }
                if (access && permissionButton.Has(x, y))
                    ask(info->needsApproval ? Approve : Revoke);
            }
            if (v.hover >= 0 && editor && !(touch && v.Asks(rows, x, y))) {
                auto& r = rows[v.hover];
                if (!r.locked) {
                    s.control = r.keywords;
                    if (r.fraction >= 0) {
                        if (x >= v.ControlX() && x <= v.ControlX() + layout.slider) {
                            s.drag = v.hover;
                            s.dragX = -1;
                        }
                    } else if (r.select && !r.items.empty()) {
                        s.dropdown = v.hover;
                        auto found = std::ranges::find(r.items, r.value);
                        s.first = found == r.items.end() ? 0 : std::max(0, int(found - r.items.begin()) - 2);
                        return;
                    } else if (r.apply) {
                        r.apply(0, true);
                        return;
                    }
                }
            }
        }
        if (s.drag >= 0 && f.down && s.dragX != x) {
            s.dragX = x;
            auto& row = rows[s.drag];
            if (row.fraction >= 0 && row.apply) {
                row.fraction = v.Fraction(x);
                row.apply(row.fraction, click);
            }
        }
        const bool caret =
            s.focused &&
            (std::chrono::duration_cast<std::chrono::milliseconds>(f.now.time_since_epoch()).count() / 500) %
                    2 ==
                0;
        std::string sig = "mods|" + search + "|" + id + "|" + text + "|" + detail.author + "|" + detail.body +
                          "|" + s.control + "|" + s.failure;
        auto add = [&](auto n) {
            sig += '|';
            sig += std::to_string(n);
        };
        for (int n : {w,
                      h,
                      int(scroll),
                      int(offset),
                      hot,
                      v.hover,
                      v.hint,
                      v.pointer ? v.pointer->first : -1,
                      v.pointer ? v.pointer->second : -1,
                      v.hot,
                      s.filter,
                      s.sort,
                      int(s.popup),
                      s.tab,
                      s.dropdown,
                      s.first,
                      int(s.focused),
                      int(caret),
                      int(f.down),
                      int(editor),
                      int(info && info->needsApproval),
                      int(l.SwitchBox().Has(x, y)),
                      sortHot,
                      int(access),
                      int(detail.toggleEnabled)})
            add(n);
        for (int i = 0; i < count; i++) {
            sig += "|" + shown[i]->name + "|" + entries[i].name + "|" + entries[i].badge + "|" +
                   shown[i]->version + "|" + entries[i].icon;
            add(favorite(shown[i]->name));
        }
        for (auto& r : rows) {
            sig += "|" + r.label + "|" + r.value + "|" + r.description + "|" + r.note + "|" + r.icon;
            add(r.fraction);
            add(r.toggle);
            add(r.locked);
            add(r.action);
            add(r.header);
            for (auto& item : r.items)
                sig += "|" + item;
        }
        if (sig != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            Stars(services.uiAssets);
            optionsUi.signature = std::move(sig);
            ui::SceneDoc doc;
            doc.scene.theme = ui::Theme::Options;
            ui::SceneBuilder b(doc.scene.nodes);
            kit::Dim(b, w, h, 122);
            kit::Rect(b, l.margin, l.margin, searchBox.w, l.search, s.focused ? "#ffffff" : "#47494f");
            kit::Rect(b, l.margin + 1, l.margin + 1, searchBox.w - 2, l.search - 2, "#0c0e11f2");
            const bool prompt = search.empty() && !s.focused;
            const int sy = l.margin + l.search / 2 - 4, sx = l.pad + 2;
            Text(b, l.margin + sx, sy, searchBox.w - 58 - 2 * sx,
                 prompt ? "Search all mods..." : ui::TextFieldPlain(search, caret),
                 prompt ? "#c0c2c6" : "#ffffff");
            Text(b, l.end - 46 - sx, sy, 46, search.empty() ? "Ctrl + F" : "Clear", "#b5b9c1", false, true);
            FrameBox(b, {l.margin, l.top, l.left, l.bottom - l.top}, "#121418ee");
            FrameBox(b, {l.right, l.top, l.width, l.bottom - l.top}, "#191b20ee");
            const bool narrow = l.Filter(0).w < 50;
            const char* filters[] = {"All", narrow ? "On" : "Enabled", narrow ? "Off" : "Disabled"};
            const char* tabs[] = {"Settings", "Details", "Permissions"};
            for (int i = 0; i < 3; i++) {
                Button(b, l.Filter(i), "modFilter" + std::to_string(i), filters[i], false, s.filter == i);
                if (info)
                    Button(b, l.Category(i), "modTab" + std::to_string(i),
                           i == 2 && l.width < 200 ? "Access" : tabs[i], false, s.tab == i);
            }
            Text(b, l.margin + l.pad + 2, l.list - 15, sortBox.x - l.margin - l.pad - 5,
                 (l.left < 175     ? "Mods"
                  : search.empty() ? "Installed"
                                   : "Results") +
                     std::string(" (") + std::to_string(count) + ")",
                 "#c7cbd2", true);
            Text(b, sortBox.x, sortBox.y + 6, sortBox.w - 11,
                 s.sort == 0 && sortBox.w < 89 ? "Pinned" : orders[s.sort], "#c6c9ce", false, true);
            for (int j = 0; j < 4; ++j)
                kit::Rect(b, sortBox.x + sortBox.w - 8 + j, sortBox.y + 8 + j, 7 - j * 2, 1, "#c6c9ce");
            kit::Begin(b, list.x + 4, list.y, list.w - 12, list.h, "clip");
            if (count == 0)
                Text(b, 4, 8, list.w - 18,
                     search.empty() && !s.filter ? "No mods installed" : "No matching mods", "#bdc0c7");
            for (int i = std::max(0, int(scroll) / l.row); i < count; ++i) {
                const int cy = i * l.row - int(scroll), cw = list.w - 13;
                if (cy >= list.h)
                    break;
                const auto& entry = entries[i];
                const int mid = cy + (l.row - 2) / 2;
                if (i == selected || hot == i)
                    kit::Rect(b, 0, cy, cw, l.row - 2, i == selected ? "#34373e" : "#24262c");
                if (i == selected)
                    kit::Rect(b, 0, cy, 2, l.row - 2, "#ffffff");
                kit::Image(b, 6, mid - 14, 28, 28, entry.icon);
                auto& name =
                    kit::Label(b, 40, mid - 11, cw - 60, "clip nowrap ellipsis", kit::Formatted(entry.name));
                name.kind = ui::SceneNode::Text;
                name.h = 11;
                name.family = "minecraft-shadow";
                kit::Image(b, cw - 17, mid - 13, 12, 12,
                           favorite(shown[i]->name) ? "mchead:ward:gold" : "mchead:ward:gray");
                kit::Rect(b, 40, mid + 5, 4, 4,
                          entry.badgeColor == ui::mod_badge::kRunning     ? "#99dc94"
                          : entry.badgeColor == ui::mod_badge::kAttention ? "#ffc56e"
                                                                          : "#91969e");
                const bool version = cw > 148 && entry.badge.size() < 14;
                Text(b, 48, mid + 3, cw - 53 - (version ? 40 : 0), entry.badge, "#ccd0d6");
                if (version)
                    Text(b, cw - 45, mid + 3, 40, shown[i]->version, "#b4b7bf", false, true);
            }
            b.End();
            auto bar = [&](const ui::Scrollbar& a) {
                if (a.maxScroll > 0)
                    kit::Rect(b, a.x + 1, a.thumbY, a.w - 2, a.thumbH, "#858a92");
            };
            bar(listBar());
            if (info) {
                const auto sw = l.SwitchBox();
                const int mid = sw.y + 10;
                const int icon = h < 235 ? 23 : 34;
                kit::Image(b, l.right + l.pad, mid - icon / 2, icon, icon, detail.icon);
                int tx = l.right + l.pad + icon + 8;
                const bool full = l.width >= 300;
                int tw = sw.x - tx - (full ? 55 : 4);
                auto& title =
                    kit::Label(b, tx, mid - 11, tw, "clip nowrap ellipsis", kit::Formatted(detail.name));
                title.h = 11;
                title.kind = ui::SceneNode::Text;
                title.family = "minecraft-shadow";
                Text(b, tx, mid + 3, tw,
                     detail.author + (!detail.author.empty() && !detail.version.empty() ? "  /  " : "") +
                         detail.version,
                     "#b9bdc6");
                if (full)
                    Text(b, sw.x - 55, mid - 4, 50, info->enabled ? "Enabled" : "Disabled", "#ffffff", false,
                         true);
                settings::DrawSwitch(b, sw.x + 2, sw.y + 2, info->enabled, free && sw.Has(x, y), f.down);
                if (editor) {
                    settings::State drop;
                    drop.dropdown = s.dropdown;
                    drop.first = s.first;
                    settings::DrawRows(b, model, drop, v);
                } else {
                    kit::Begin(b, body.x, body.y, body.w - 7, body.h, "clip");
                    auto& label = kit::Label(b, l.pad + 5, 6 - int(offset), textWidth, "wrap open clip",
                                             ui::ParseFormatLines(text, ""));
                    label.h = content;
                    b.End();
                    bar(detailBar());
                    if (access)
                        Button(b, permissionButton, "modAccess",
                               info->needsApproval ? "Allow & Enable" : "Revoke Access");
                }
            } else {
                Text(b, l.right + 10, l.top + 12, l.width - 20, "Mods", "#ffffff", true);
                Text(b, l.right + 10, l.top + 30, l.width - 20, "Select a mod to see its settings.",
                     "#b4b7bf");
            }
            const bool tight = l.button < 75;
            Button(b, l.Action(0), "mdopen",
                   tight           ? "Folder"
                   : l.button < 94 ? "Mods Folder"
                                   : "Open Mods Folder");
            Button(b, l.RemoveButton(), "mddelete", tight ? "Delete" : "Delete Mod", !info);
            Button(b, l.Action(1), "mdreset",
                   editButton      ? (tight ? "Edit" : "Edit Script")
                   : l.button < 85 ? "Reset"
                                   : "Reset Settings",
                   !editor && !editButton);
            Button(b, l.Action(2), "mdreload", tight ? "Reload" : "Reload Mod",
                   !detail.toggleEnabled || !info);
            Button(b, l.Action(3), "mddone", i18n::TrOr("gui.done", "Done"));
            if (s.popup == Sort) {
                kit::Begin(b, choices.x, choices.y, choices.w, choices.h, "clip", "modOrder", "30");
                constexpr int step = settings::Popup::step;
                for (int i = 0; i < 4; i++) {
                    kit::Rect(b, 0, i * step, choices.w, step,
                              i == sortHot  ? "#41454e"
                              : i == s.sort ? "#30343b"
                                            : "#191b21");
                    Text(b, 6, i * step + 6, choices.w - 12, orders[i]);
                    if (i == s.sort)
                        kit::Rect(b, 0, i * step, 2, step, "#ffffff");
                }
                b.End();
            } else if (s.popup != None) {
                kit::Begin(b, 0, 0, w, h, "clip", "modConfirm", "40");
                kit::Dim(b, w, h, 162);
                FrameBox(b, modal, "#191b21");
                Text(b, modal.x + 8, modal.y + 8, dw - 16,
                     s.popup == Reset     ? "Reset settings?"
                     : s.popup == Remove  ? "Delete this mod?"
                     : s.popup == Approve ? "Allow requested access?"
                                          : "Revoke access?",
                     "#ffffff", true);
                Text(b, modal.x + 8, modal.y + 24, dw - 16, detail.name);
                Text(b, modal.x + 8, modal.y + 38, dw - 16,
                     !s.failure.empty()   ? s.failure
                     : s.popup == Reset   ? "Restore this mod's default settings."
                     : s.popup == Remove  ? "Deletes its files. Its settings are kept."
                     : s.popup == Approve ? "Enable this mod with the listed permissions."
                                          : "This will also disable the mod.",
                     "#c6c9d0");
                Button(b, cancel, "modCancel", "Cancel");
                Button(b, ok, "modConfirmAction",
                       s.popup == Reset     ? "Reset"
                       : s.popup == Remove  ? "Delete"
                       : s.popup == Approve ? "Allow & Enable"
                                            : "Revoke");
                b.End();
            }
            if (editor)
                settings::DrawHint(b, model, v, w, h);
            SubmitPackOverlay(hud, doc, "mods");
        }
        hud.Overlay().MouseMove(x, y);
        hud.UpdateOverlay(f.fbW, f.fbH, services.options.guiScale);
    }
}
