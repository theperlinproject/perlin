#include "client/ui/ReplayEditorParts.hpp"
#include "client/ui/TextFieldRuns.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

namespace perlin::ui {
    using namespace studio;

    std::string FormatReplayTime(double ms) {
        if (ms < 0)
            ms = 0;
        const long long total = static_cast<long long>(ms / 1000.0);
        char buf[48];
        if (total >= 3600)
            std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", total / 3600, (total / 60) % 60, total % 60);
        else
            std::snprintf(buf, sizeof buf, "%lld:%02lld", total / 60, total % 60);
        return buf;
    }

    std::string FormatReplayTimeMs(double ms) {
        if (ms < 0)
            ms = 0;
        const long long total = static_cast<long long>(ms);
        char buf[48];
        std::snprintf(buf, sizeof buf, "%lld:%02lld.%03lld", total / 60000, (total / 1000) % 60,
                      total % 1000);
        return buf;
    }

    std::string FormatReplayTenths(double ms) {
        const long long total = std::llround(std::max(0.0, ms) / 100);
        char buf[48];
        std::snprintf(buf, sizeof buf, "%lld:%02lld.%lld", total / 600, (total / 10) % 60, total % 10);
        return buf;
    }

    float EditorRow::Height() const {
        switch (kind) {
        case Kind::Slider:
            return kSliderHeight;
        case Kind::Header:
            return 17;
        case Kind::Info:
            return 11;
        case Kind::Keys:
            return 15;
        default:
            return 18;
        }
    }

    float EditorRowHeight(const EditorLayout& l, const EditorRow& row) {
        using Kind = EditorRow::Kind;
        const bool pressed = row.kind != Kind::Header && row.kind != Kind::Info && row.kind != Kind::Keys;
        return row.Height() + (pressed ? l.grow : 0);
    }

    int EditorPanelMaxScroll(const EditorLayout& l, const std::vector<EditorRow>& rows) {
        float left = l.rowsBottom - l.rowsTop;
        int first = static_cast<int>(rows.size());
        while (first > 0 && EditorRowHeight(l, rows[static_cast<size_t>(first - 1)]) <= left)
            left -= EditorRowHeight(l, rows[static_cast<size_t>(--first)]);
        return std::min(first, std::max(0, static_cast<int>(rows.size()) - 1));
    }

    Scrollbar EditorSideScrollbar(const EditorLayout& l, const std::vector<EditorRow>& rows, int scroll) {
        float total = 0;
        for (const EditorRow& row : rows)
            total += EditorRowHeight(l, row);
        return MakeScrollbar(l.panelX + l.panelW - 6, l.rowsTop, l.rowsBottom - l.rowsTop, total,
                             static_cast<float>(scroll), static_cast<float>(EditorPanelMaxScroll(l, rows)), 8,
                             4);
    }

    const EditorHit* EditorBuilt::At(float x, float y, float reach) const {
        const auto wider = [&](const EditorHit& it) {
            const float dx = std::max(0.0f, reach - it.w / 2), dy = std::max(0.0f, reach - it.h / 2);
            return EditorHit{{}, it.x - dx, it.y - dy, it.w + 2 * dx, it.h + 2 * dy};
        };
        const auto hit = std::find_if(hits.rbegin(), hits.rend(), [&](const EditorHit& it) {
            return reach > 0 ? wider(it).Holds(x, y) : it.Holds(x, y);
        });
        return hit == hits.rend() ? nullptr : &*hit;
    }

    const Glyph* EditorGlyph(const std::string& id) {
        static constexpr std::pair<std::string_view, const Glyph*> glyphs[] = {
            {"add=shot", &icon::kShotsTile},
            {"add=speed", &icon::kSpeedTile},
            {"add=music", &icon::kMusicTile},
            {"add=picture", &icon::kPictureTile},
            {"add=video", &icon::kVideoTile},
            {"add=text", &icon::kTextTile},
            {"add=time", &icon::kDaylightTile},
            {"add=marker", &icon::kMarker},
            {"v_view=0", &icon::kFilm},
            {"v_view=1", &icon::kCamera},
            {"v_view=2", &icon::kPlayer},
            {"v_view=3", &icon::kEye},
            {"v_view=4", &icon::kGear},
            {"g_page=0", &icon::kFilmTile},
            {"g_page=1", &icon::kWorldTile},
            {"g_page=2", &icon::kFilesTile},
            {"g_page=3", &icon::kKeysTile},
            {"s_camera", &icon::kCamera},
            {"s_look", &icon::kEye},
            {"s_delete", &icon::kTrash},
            {"s_setview", &icon::kCamera},
            {"s_goview", &icon::kEye},
            {"c_split", &icon::kClip},
            {"p_split", &icon::kClip},
            {"d_split", &icon::kPlus},
            {"c_duplicate", &icon::kCopy},
            {"c_up", &icon::kUp},
            {"c_down", &icon::kLower},
            {"g_in", &icon::kBegin},
            {"g_out", &icon::kFinish},
            {"g_whole", &icon::kFilm},
            {"g_options", &icon::kGear},
            {"g_import", &icon::kFolder},
            {"m_save", &icon::kSave}};
        const auto* found = std::ranges::find(glyphs, id, &std::pair<std::string_view, const Glyph*>::first);
        return found == std::end(glyphs) ? nullptr : found->second;
    }

    namespace {
        void DrawBar(EditorCanvas& c, const EditorModel& m, const EditorLayout& l) {
            constexpr float y = 3;
            const float h = l.barH - 6, text = (l.barH - 8) / 2;
            Fill(c.d, 0, 0, l.guiW, l.barH, kPanelColor, 2);
            Fill(c.d, 0, l.barH, l.guiW, 1, kEdgeColor, 3);
            c.Button("m_watch", 4, y, 20, h, "", {.icon = &icon::kBack});
            const bool wide = l.guiW >= 380;
            float x = l.guiW - (wide ? 72.0f : 50.0f);
            c.Button("m_export", x, y, wide ? 68.0f : 46.0f, h, "Export",
                     {.icon = wide ? &icon::kExport : nullptr, .primary = true});
            if (wide)
                c.Button("m_play_film", x -= 58, y, 54, h, "Watch", {.icon = &icon::kPlay});
            c.Button("m_redo", x -= wide ? 28.0f : 24.0f, y, 20, h, "",
                     {.icon = &icon::kRedo, .off = !m.canRedo});
            c.Button("m_undo", x -= 22, y, 20, h, "", {.icon = &icon::kUndo, .off = !m.canUndo});

            const std::string saved = m.dirty ? "Not saved" : "Saved";
            const float room = x - 36, savedWidth = EditorTextWidth(saved);
            const bool showSaved = room > savedWidth + 60;
            const std::string title =
                Fit(m.title.empty() ? "Replay" : m.title, room - (showSaved ? savedWidth + 9 : 0));
            const float titleWidth = EditorTextWidth(title);
            Text(c.d, 30, text, titleWidth + 4, title);
            if (!showSaved)
                return;
            Text(c.d, 37 + titleWidth, text, savedWidth + 4, saved, kDimColor);
            if (m.dirty)
                c.Hit("m_save", 35 + titleWidth, 3, savedWidth + 6, h);
        }

        // The world shows through the picture, so only what lies around it is painted.
        void DrawPicture(EditorCanvas& c, const EditorModel& m, const EditorLayout& l) {
            const float top = l.barH + 1, right = l.previewX + l.previewW, bottom = l.previewY + l.previewH;
            Fill(c.d, 0, top, l.guiW, l.previewY - top, kBackColor, 2);
            Fill(c.d, 0, l.previewY, l.previewX, l.previewH, kBackColor, 2);
            Fill(c.d, right, l.previewY, l.guiW - right, l.previewH, kBackColor, 2);
            Fill(c.d, 0, bottom, l.guiW, l.dockY - bottom, kBackColor, 2);
            if (l.previewH < 1)
                return;
            Fill(c.d, l.previewX - 1, l.previewY - 1, l.previewW + 2, 1, kEdgeColor, 4);
            Fill(c.d, l.previewX - 1, bottom, l.previewW + 2, 1, kEdgeColor, 4);
            Fill(c.d, l.previewX - 1, l.previewY, 1, l.previewH, kEdgeColor, 4);
            Fill(c.d, right, l.previewY, 1, l.previewH, kEdgeColor, 4);
            if (m.status.empty() || l.previewH < 24)
                return;
            const std::string shown = Fit(m.status, l.areaW - 18);
            const float w = EditorTextWidth(shown) + 11;
            const float x = std::floor(l.previewX + (l.previewW - w) / 2), y = bottom - 19;
            Panel(c.d, x, y, w, 16, 25, true);
            Text(c.d, x + 6, y + 4, w - 7, shown, kTextColor, "left", 26);
        }

        void DrawTransport(EditorCanvas& c, const EditorModel& m, const EditorLayout& l) {
            const float viewW = 66, stepW = 20 + l.grow, playW = 26 + l.grow, zoomW = 15 + l.grow;
            const float buttons = stepW * 2 + playW + 4;
            const float y = l.transportY, h = l.transportH, text = y + std::floor((h - 8) / 2);
            const Glyph& view = m.flying ? icon::kCamera : m.view == "Film" ? icon::kFilm : icon::kPlayer;
            c.Field("v_view", 6, y, viewW, h, m.view, m.menu.owner == "v_view", &view);
            const std::string now = FormatReplayTime(m.timeMs), all = "/ " + FormatReplayTime(m.durationMs);
            const float nowW = EditorTextWidth(now) + 4, allW = EditorTextWidth(all) + 2;
            const float from = 6 + viewW + 6;
            float till = l.areaW - 4;
            if (till - from >= buttons + 8 + nowW + allW + 2 * zoomW + 8) {
                c.Button("t_zoomin", till -= zoomW, y, zoomW, h, "", {.icon = &icon::kPlus});
                c.Button("t_zoomout", till -= zoomW + 1, y, zoomW, h, "", {.icon = &icon::kMinus});
                till -= 6;
            }
            const bool whole = till - from >= buttons + 8 + nowW + allW;
            const float width = buttons + 8 + nowW + (whole ? allW : 0);
            // The buttons stand in the middle of the picture, the time beside them.
            const float middle = l.previewX + (l.previewW - buttons) / 2;
            float x = std::floor(std::clamp(middle, from, std::max(from, till - width)));
            c.Button("t_back", x, y, stepW, h, "", {.icon = &icon::kRewind});
            c.Button("t_play", x += stepW + 2, y, playW, h, "",
                     {.icon = m.paused || m.ended ? &icon::kPlay : &icon::kPause});
            c.Button("t_fwd", x += playW + 2, y, stepW, h, "", {.icon = &icon::kForward});
            x += stepW + 8;
            Text(c.d, x, text, nowW, now, m.seeking ? kDimColor : kTextColor);
            if (whole)
                Text(c.d, x + nowW, text, allW, all, kDimColor);
        }

        void DrawInput(EditorCanvas& c, const EditorModel& m, const EditorRow& row, float x, float y, float w,
                       float grow) {
            Fill(c.d, x, y + 1, w, 16 + grow, row.on ? kTextColor : kFieldRim, 12);
            Fill(c.d, x + 1, y + 2, w - 2, 14 + grow, kBackColor, 12);
            c.Hit(row.id, x, y, w, 18 + grow);
            y += grow / 2;
            if (!row.on) {
                Text(c.d, x + 4, y + 5, w - 6, Fit(row.value, w - 9), kTextColor, "left", 13);
                return;
            }
            std::string tail = row.value;
            while (!tail.empty() && EditorTextWidth(tail) > w - 14) {
                size_t cut = 1;
                while (cut < tail.size() && (static_cast<unsigned char>(tail[cut]) & 0xC0) == 0x80)
                    ++cut;
                tail.erase(0, cut);
            }
            if (tail.size() == row.value.size())
                kit::Label(c.d, x + 4, y + 5, w - 6, "txt studio_text left",
                           TextFieldRuns(row.value, m.caret), "13");
            else
                Text(c.d, x + 4, y + 5, w - 6, tail + (m.caret ? "_" : ""), kTextColor, "left", 13);
        }

        void DrawRow(EditorCanvas& c, const EditorModel& m, const EditorRow& row, float x, float y, float w,
                     float grow) {
            using Kind = EditorRow::Kind;
            constexpr float labelW = 44;
            const float h = 16 + grow, stepW = 13 + grow / 2, text = y + 5 + grow / 2;
            switch (row.kind) {
            case Kind::Header:
                Heading(c.d, x, y + 6, w, row.label);
                break;
            case Kind::Keys: {
                const float after = Keys(c.d, x, y + 1, row.value) + 5;
                Text(c.d, std::max(after, x + m.keysWidth), y + 3, x + w - std::max(after, x + m.keysWidth),
                     row.label, kDimColor);
                break;
            }
            case Kind::Info:
                Text(c.d, x, y + 2, w, Fit(row.label, w), kDimColor);
                break;
            case Kind::Choice:
                Text(c.d, x, text, labelW - 2, row.label, kDimColor);
                c.Field(row.id, x + labelW, y + 1, w - labelW, h, row.value, m.menu.owner == row.id,
                        EditorGlyph(row.id.starts_with("g_page") ? row.id + "=" + std::to_string(m.page)
                                                                 : row.id));
                break;
            case Kind::Step:
                Text(c.d, x, text, labelW - 2, row.label, kDimColor);
                c.Button(row.id + ":-", x + labelW, y + 1, stepW, h, "", {.icon = &icon::kMinus});
                Text(c.d, x + labelW + stepW, text, w - labelW - 2 * stepW, row.value, kTextColor, "center");
                c.Button(row.id + ":+", x + w - stepW, y + 1, stepW, h, "", {.icon = &icon::kPlus});
                break;
            case Kind::Toggle:
                Toggle(c.d, row.id, x, y + 1 + grow / 2, w, row.label, row.on);
                c.Hit(row.id, x, y + 1, w, 16 + grow);
                break;
            case Kind::Button: {
                const Glyph* glyph = EditorGlyph(row.id);
                c.Button(row.id, x, y + 1, w, h, Fit(row.label, w - (glyph ? 21.0f : 6.0f)),
                         {.icon = glyph, .on = row.on, .off = !row.enabled});
                break;
            }
            case Kind::Slider:
                Slider(c.d, row.id, x, y + grow / 2, w, row.label, row.value, row.fraction);
                c.Hit(row.id, x, y + 12 - grow / 2, w, 13 + grow);
                break;
            case Kind::Input:
                DrawInput(c, m, row, x, y, w, grow);
                break;
            }
        }

        void DrawSettings(EditorCanvas& c, const EditorModel& m, const EditorLayout& l) {
            if (l.panelW <= 0 || l.panelH < 24)
                return;
            Panel(c.d, l.panelX, l.panelY, l.panelW, l.panelH, 5);
            const float x = l.panelX + 7, w = l.panelW - 13;
            const float detailW = m.detail.empty() ? 0 : EditorTextWidth(m.detail) + 2;
            const float headingW = w - detailW - (m.detail.empty() ? 0.0f : 5.0f);
            // Names of files keep their letters.
            if (HeadingWidth(m.heading) <= headingW)
                Heading(c.d, x, l.panelY + 7, headingW, m.heading);
            else
                Text(c.d, x, l.panelY + 6, headingW + 2, Fit(m.heading, headingW));
            Text(c.d, x + w - detailW, l.panelY + 6, detailW, m.detail, kDimColor, "right");

            const bool scrolls = EditorPanelMaxScroll(l, m.rows) > 0;
            const float rowW = scrolls ? w - 5 : w;
            float y = l.rowsTop;
            for (size_t i = static_cast<size_t>(std::max(0, m.sideScroll)); i < m.rows.size(); ++i) {
                const EditorRow& row = m.rows[i];
                const float height = EditorRowHeight(l, row);
                if (y + height > l.rowsBottom)
                    break;
                DrawRow(c, m, row, x, y, rowW, l.grow);
                y += height;
            }
            if (!scrolls)
                return;
            const Scrollbar bar = EditorSideScrollbar(l, m.rows, m.sideScroll);
            Fill(c.d, bar.x, bar.top, bar.w, bar.h, "#101114", 12);
            Fill(c.d, bar.x + 1, bar.thumbY, bar.w - 2, bar.thumbH, "#858a92", 13);
        }

        void DrawMenu(EditorCanvas& c, const EditorModel& m, const EditorLayout& l) {
            if (m.menu.items.empty())
                return;
            const auto owner = std::ranges::find(c.hits, m.menu.owner, &EditorHit::id);
            if (owner == c.hits.end())
                return;
            const float pitch = 15 + l.grow;
            const bool pictures = std::ranges::any_of(m.menu.items, [](const EditorMenu::Item& item) {
                return EditorGlyph(item.id) != nullptr;
            });
            float w = owner->w;
            for (const auto& item : m.menu.items)
                w = std::max(w, EditorTextWidth(item.label) + (pictures ? 27.0f : 12.0f));
            const float h = static_cast<float>(m.menu.items.size()) * pitch + 1;
            const float below = owner->y + owner->h;
            const bool right = owner->x + owner->w / 2 > l.guiW / 2;
            const float x =
                std::clamp(right ? owner->x + owner->w - w : owner->x, 2.0f, std::max(2.0f, l.guiW - w - 2));
            float y = below + h <= l.guiH - 2 ? below : std::max(2.0f, owner->y - h);
            c.Hit("menu_shade", 0, 0, l.guiW, l.guiH);
            for (const auto& item : m.menu.items) {
                c.Button(item.id, x, y, w, pitch + 1, item.label,
                         {.icon = EditorGlyph(item.id),
                          .on = item.on,
                          .off = !item.enabled,
                          .left = true,
                          .z = 40});
                y += pitch;
            }
        }
    }

    EditorBuilt BuildEditor(const EditorModel& m, const EditorLayout& l) {
        EditorBuilt out;
        out.doc.scene.theme = Theme::Replay;
        EditorCanvas c{SceneBuilder(out.doc.scene.nodes), out.hits};
        DrawPicture(c, m, l);
        DrawBar(c, m, l);
        DrawTransport(c, m, l);
        DrawSettings(c, m, l);
        DrawEditorDock(c, m, l);
        DrawMenu(c, m, l);
        // The top layer is neither part of the picture nor of a video.
        for (auto& node : out.doc.scene.nodes)
            node.layer = "top";
        return out;
    }
}
