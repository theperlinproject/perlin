#include "client/ui/ReplayControls.hpp"
#include "client/ui/SceneKit.hpp"
#include "util/TextMetrics.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace perlin::ui {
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

    EditorBuilt BuildEditor(const EditorModel& m, const EditorLayout& l) {
        EditorBuilt out;
        out.doc.scene.theme = Theme::Replay;
        SceneBuilder d(out.doc.scene.nodes);
        const auto Rect = [](SceneBuilder& builder, float x, float y, float w, float h,
                             const std::string& color, int z) {
            kit::Rect(builder, x, y, std::max(0.0f, w), std::max(0.0f, h), color, std::to_string(z));
        };
        const auto hit = [&](const std::string& id, float x, float y, float w, float h) {
            if (w > 0 && h > 0)
                out.hits.push_back({id, x, y, w, h});
        };
        const auto button = [&](const std::string& id, float x, float y, float w, const std::string& label,
                                bool on = false, bool off = false, bool primary = false) {
            if (w < 8)
                return;
            auto& node = kit::Button(d, id, x, y, w, kit::Plain(label), off);
            node.h = 20;
            if (on || primary)
                node.cls += " on";
            if (!off)
                hit(id, x, y, w, 20);
        };
        const auto label = [&](float x, float y, float w, const std::string& text,
                               const std::string& cls = "", const std::string& align = "left") {
            if (w <= 1)
                return;
            kit::Label(d, x, y, w, "txt studio_text " + cls + " " + align, kit::Plain(text), "11");
        };
        const auto hline = [&](float x, float y, float w) {
            Rect(d, x, y, w, 1, "#555555", 4);
        };
        const std::string title = m.title.empty() ? "Untitled replay" : m.title;
        const bool narrow = l.menuH > 30;
        Rect(d, 0, 0, l.guiW, l.menuH, "#191919", 2);
        hline(0, l.menuH - 1, l.guiW);
        button("m_exit", 5, 4, 44, "Library");
        struct Tool {
            const char* id;
            const char* label;
            float w;
            bool on, off, primary;
        };
        const Tool tools[] = {{"m_save", "Save", 34, false, !m.dirty, false},
                              {"m_undo", "Undo", 34, false, !m.canUndo, false},
                              {"m_redo", "Redo", 34, false, !m.canRedo, false},
                              {"m_panel", "Tools", 39, m.inspector, false, false},
                              {"m_options", "Settings", 48, false, false, false},
                              {"m_preview", "Preview", 48, false, false, false},
                              {"m_export", "Export", 48, false, false, true}};
        float total = 0;
        for (const auto& t : tools)
            total += t.w + 3;
        const float k = std::min(1.0f, (l.guiW - (narrow ? 10.0f : 160.0f)) / total);
        float bx = l.guiW - 5 - total * k;
        const float titleW = narrow ? l.guiW - 62 : bx - 61;
        label(56, narrow ? 10 : 4, titleW, "Replay Studio", "accent");
        if (!narrow)
            label(56, 15, titleW, title + (m.dirty ? " *" : ""), "gray");
        else if (titleW > 140)
            label(139, 10, titleW - 83, title + (m.dirty ? " *" : ""), "gray");
        for (const auto& t : tools) {
            button(t.id, bx, narrow ? 26 : 3, t.w * k, t.label, t.on, t.off, t.primary);
            bx += (t.w + 3) * k;
        }

        // A separate preview surface; the renderer composites the scene into this rectangle.
        // Leave the preview area transparent instead of covering the rendered world.
        // The chrome consists only of the four surrounding strips.
        Rect(d, 0, l.menuH, l.sideX, l.previewY - l.menuH, "#191919", 2);
        Rect(d, 0, l.previewY, l.previewX, l.previewH, "#111111", 2);
        Rect(d, l.previewX + l.previewW, l.previewY, l.sideX - l.previewX - l.previewW, l.previewH, "#111111",
             2);
        Rect(d, 0, l.previewY + l.previewH, l.sideX, l.dockY - l.previewY - l.previewH, "#111111", 2);
        const float headerY = l.menuH + 2;
        label(8, headerY + 6, std::max(0.0f, l.sideX - 158), "Hold RMB to fly", "gray");
        float rx = l.sideX - 5;
        const auto previewButton = [&](const char* id, const std::string& text, float w, bool on = false) {
            rx -= w;
            if (rx >= 4)
                button(id, rx, headerY, w, text, on);
            rx -= 3;
        };
        previewButton("m_fitpreview", m.fitPreview ? "Fit" : "Crop", 30, m.fitPreview);
        previewButton("m_hud", "HUD", 34, !m.hideHud);
        previewButton("m_camera", m.cameraLabel, 78);
        if (l.previewW > 1 && l.previewH > 1) {
            hline(l.previewX, l.previewY - 1, l.previewW);
            hline(l.previewX, l.previewY + l.previewH, l.previewW);
            Rect(d, l.previewX - 1, l.previewY, 1, l.previewH, "#555555", 4);
            Rect(d, l.previewX + l.previewW, l.previewY, 1, l.previewH, "#555555", 4);
        }

        if (l.sideW > 0) {
            Rect(d, l.sideX, l.sideTop, l.sideW, l.sideBottom - l.sideTop, "#262626", 2);
            Rect(d, l.sideX, l.sideTop, 1, l.sideBottom - l.sideTop, "#555555", 3);
            hit("resize_side", l.sideX - 3, l.sideTop, 6, l.sideBottom - l.sideTop);
            const float lx = l.sideX + 7, rw = l.sideW - 16;
            const float tabW = (l.sideW - 17) / 4;
            const char* tabs[] = {"Keys", "Scene", "Media", "Help"};
            for (int i = 0; i < 4; ++i)
                button("inspector_" + std::to_string(i), lx + i * tabW, l.sideTop + 5, tabW - 2, tabs[i],
                       m.inspectorTab == i);
            hline(l.sideX + 3, l.rowsTop - 3, l.sideW - 6);
            float y = l.rowsTop;
            const int totalRows = static_cast<int>(m.rows.size());
            for (int i = m.sideScroll; i < totalRows && i < m.sideScroll + l.sideVisibleRows;
                 ++i, y += l.rowH) {
                const EditorRow& r = m.rows[static_cast<size_t>(i)];
                const std::string cls = r.enabled ? "" : "gray";
                switch (r.kind) {
                case EditorRow::Kind::Header:
                    label(lx, y + 4, rw, r.label, "accent");
                    hline(lx, y + 18, rw);
                    break;
                case EditorRow::Kind::Info:
                    label(lx, y + 5, rw, r.label, "gray");
                    break;
                case EditorRow::Kind::Cycle: {
                    const float labelW = rw * .39f;
                    label(lx, y + 5, labelW - 2, r.label, cls);
                    const float b = lx + labelW, valueW = std::max(0.0f, rw - labelW - 32);
                    Rect(d, b, y + 1, rw - labelW, 20, "#111111", 3);
                    button(r.id + ":-", b, y + 1, 14, "-", false, !r.enabled);
                    label(b + 15, y + 5, valueW, r.value, cls, "center");
                    button(r.id + ":+", b + 16 + valueW, y + 1, 14, "+", false, !r.enabled);
                    break;
                }
                case EditorRow::Kind::Toggle:
                    label(lx, y + 6, rw - 43, r.label, cls);
                    button(r.id, lx + rw - 40, y + 1, 40, r.on ? "On" : "Off", r.on, !r.enabled);
                    break;
                case EditorRow::Kind::Button:
                    button(r.id, lx, y + 1, rw, r.label, false, !r.enabled);
                    break;
                }
            }
            if (totalRows > l.sideVisibleRows && l.sideVisibleRows > 0) {
                const auto bar = EditorSideScrollbar(l, totalRows, m.sideScroll);
                Rect(d, bar.x, bar.top, bar.w, bar.h, "#111111", 12);
                Rect(d, bar.x, bar.thumbY, bar.w, bar.thumbH, "#aaaaaa", 13);
            }
        }

        Rect(d, 0, l.dockY, l.guiW, l.dockH, "#191919", 2);
        hline(0, l.dockY, l.guiW);
        Rect(d, l.guiW * .5f - 14, l.dockY + 1, 28, 2, "#aaaaaa", 4);
        hit("resize_dock", 0, l.dockY - 3, l.guiW, 8);
        {
            float x = 5;
            float right = l.guiW - 5;
            const float zoomW = l.guiW < 400 ? 24.0f : 30.0f;
            const auto rb = [&](const char* id, const char* text, float w, bool on = false) {
                right -= w;
                button(id, right, l.transportY, w, text, on);
                right -= 3;
            };
            rb("t_fit", "Fit", zoomW);
            rb("t_zoomin", "+", 20);
            rb("t_zoomout", "-", 20);
            rb("t_tracks", "Tracks", 39, m.showAdvanced);
            const auto tb = [&](const char* id, const std::string& text, float w, bool on = false,
                                bool primary = false) {
                if (x + w > right)
                    return;
                button(id, x, l.transportY, w, text, on, false, primary);
                x += w + 3;
            };
            tb("t_play", m.paused || m.ended ? "Play" : "Pause", 38, false, true);
            tb("t_back", "-5s", 28);
            tb("t_fwd", "+5s", 28);
            if (l.guiW >= 640) {
                tb("t_start", "|<", 20);
                tb("t_end", ">|", 20);
            }
            tb("t_addkey", "+ Key", 40);
            tb("t_in", "In", 22, m.inMs >= 0);
            tb("t_out", "Out", 26, m.outMs >= 0);
            if (m.hasRange)
                tb("t_reset_range", "Clear", 35);
            if (l.guiW >= 610)
                tb("m_marker", "+ Mark", 46);
            const std::string shown = FormatReplayTimeMs(m.timeMs) + " / " + FormatReplayTime(m.durationMs);
            if (right - x > 48)
                label(x + 2, l.transportY + 5, right - x - 2, m.catching ? "Seeking..." : shown, "accent");
        }
        const float tlW = l.tlX1 - l.tlX0;
        const auto xAt = [&](double t) {
            return EditorXAtTime(l, m, t);
        };
        const auto visible = [&](float x) {
            return x >= l.tlX0 && x <= l.tlX1;
        };
        Rect(d, 0, l.rulerY, l.guiW, l.rulerH, "#343434", 3);
        label(6, l.rulerY + 4, l.labelW - 9, FormatReplayTimeMs(m.timeMs), "accent");
        hit("ruler", l.tlX0, l.rulerY, tlW, l.rulerH);
        static const char* const names[] = {"Camera", "Speed", "Daylight", "Markers",
                                            "Images", "Video", "Audio"};
        static const char* const colors[] = {"#ffd84d", "#4dc3ff", "#ff9b4d", "#9be3ad",
                                             "#ae92e8", "#78a8ef", "#56c697"};
        for (int tr = 0; tr < 7; ++tr) {
            if (l.trackRows[tr] < 0)
                continue;
            const float y = l.TrackY(tr);
            Rect(d, 0, y, l.guiW, std::max(0.0f, l.trackH - 1), l.trackRows[tr] % 2 ? "#202020" : "#2b2b2b",
                 3);
            Rect(d, 4, y + 2, 2, std::max(0.0f, l.trackH - 5), colors[tr], 4);
            if (l.trackH >= 10)
                label(10, y + std::max(0.0f, (l.trackH - 9) * .5f), l.labelW - 13, names[tr]);
            hit("track" + std::to_string(tr), l.tlX0, y, tlW, l.trackH);
        }
        Rect(d, l.tlX0 - 1, l.rulerY, 1, l.TracksEnd() - l.rulerY, "#555555", 4);
        const double pxPerMs = tlW / std::max(1.0, m.viewSpanMs);
        static constexpr double steps[] = {50,    100,   200,   500,    1000,   2000,   5000,    10000,
                                           15000, 30000, 60000, 120000, 300000, 600000, 1800000, 3600000};
        double step = steps[15];
        for (double s : steps)
            if (s * pxPerMs >= 60) {
                step = s;
                break;
            }
        for (int i = 0; i < 32 && step * pxPerMs < 60; ++i)
            step *= 2;
        const double first = std::floor(m.viewStartMs / step) * step;
        for (double t = first; t <= m.viewStartMs + m.viewSpanMs; t += step) {
            const float x = xAt(t);
            if (!visible(x))
                continue;
            Rect(d, x, l.rulerY + 11, 1, l.TracksEnd() - l.rulerY - 11, "#444444", 4);
            label(x + 3, l.rulerY + 1, std::min(58.0f, l.tlX1 - x - 3),
                  step >= 1000 ? FormatReplayTime(t) : FormatReplayTimeMs(t), "gray");
        }
        if (m.hasRange) {
            const float a = std::clamp(xAt(m.inMs >= 0 ? m.inMs : 0), l.tlX0, l.tlX1);
            const float b = std::clamp(xAt(m.outMs >= 0 ? m.outMs : m.durationMs), l.tlX0, l.tlX1);
            if (b > a)
                Rect(d, a, l.rulerY, b - a, l.TracksEnd() - l.rulerY, "#6b8f4e44", 4);
        }
        for (int tr = 0; tr < 3; ++tr) {
            if (l.trackRows[tr] < 0)
                continue;
            const auto& keys = m.keyMs[tr];
            const float y = l.TrackY(tr), middle = y + l.trackH * .5f;
            for (size_t i = 1; i < keys.size(); ++i) {
                const float a = std::clamp(xAt(keys[i - 1]), l.tlX0, l.tlX1),
                            b = std::clamp(xAt(keys[i]), l.tlX0, l.tlX1);
                if (b > a)
                    Rect(d, a, middle - 2, b - a, 4, tr == 0 ? "#7a6b30" : "#3d5a7a", 5);
            }
            for (size_t i = 0; i < keys.size(); ++i) {
                const float x = xAt(keys[i]);
                if (!visible(x))
                    continue;
                const bool selected = m.selTrack == tr && m.selIndex == static_cast<int>(i);
                if (selected)
                    Rect(d, x - 5, middle - 5, 10, 10, "#ffffff", 7);
                Rect(d, x - 3, middle - 4, 7, 8, colors[tr], 8);
                hit("key:" + std::to_string(tr) + ":" + std::to_string(static_cast<int>(i)),
                    std::max(l.tlX0, x - 6), y, std::min(12.0f, l.tlX1 - std::max(l.tlX0, x - 6)), l.trackH);
            }
        }
        if (l.trackRows[3] >= 0)
            for (double t : m.markerMs) {
                const float x = xAt(t), y = l.TrackY(3);
                if (visible(x))
                    Rect(d, x - 1, y + 2, 3, std::max(1.0f, l.trackH - 4), colors[3], 7);
            }
        const auto drawClip = [&](size_t i) {
            const auto& c = m.clips[i];
            const int tr = 4 + std::clamp(c.kind, 0, 2);
            if (l.trackRows[tr] < 0)
                return;
            const float y = l.TrackY(tr), rawA = xAt(c.start), rawB = xAt(c.end);
            const float a = std::clamp(rawA, l.tlX0, l.tlX1), b = std::clamp(rawB, l.tlX0, l.tlX1);
            if (b <= a)
                return;
            const bool selected = m.mediaSelection == static_cast<int>(i);
            static const char* backgrounds[] = {"#513c78", "#294c7b", "#265e4d"};
            Rect(d, a, y + 1, b - a, std::max(1.0f, l.trackH - 2), selected ? "#607b8f" : backgrounds[tr - 4],
                 6);
            Rect(d, a, y + 1, b - a, 2, selected ? "#ffffff" : colors[tr], 7);
            if (b - a > 20 && l.trackH >= 11)
                label(a + 5, y + std::max(3.0f, (l.trackH - 9) * .5f), b - a - 10, c.label);
            hit("clip:" + std::to_string(static_cast<int>(i)), a, y, b - a, l.trackH);
            if (b - a >= 16) {
                if (visible(rawA)) {
                    Rect(d, a + 1, y + 3, 2, std::max(1.0f, l.trackH - 6), colors[tr], 8);
                    hit("trim_start:" + std::to_string(static_cast<int>(i)), a, y, 5, l.trackH);
                }
                if (visible(rawB)) {
                    Rect(d, b - 3, y + 3, 2, std::max(1.0f, l.trackH - 6), colors[tr], 8);
                    hit("trim_end:" + std::to_string(static_cast<int>(i)), b - 5, y, 5, l.trackH);
                }
            }
        };
        for (size_t i = 0; i < m.clips.size(); ++i)
            if (m.mediaSelection != static_cast<int>(i))
                drawClip(i);
        if (m.mediaSelection >= 0 && m.mediaSelection < static_cast<int>(m.clips.size()))
            drawClip(static_cast<size_t>(m.mediaSelection));
        const float play = xAt(m.timeMs);
        if (visible(play)) {
            Rect(d, play, l.rulerY, 1, l.TracksEnd() - l.rulerY, "#f3f7fb", 9);
            Rect(d, play - 3, l.rulerY, 7, 5, "#f3f7fb", 9);
        }
        const auto rangeHandle = [&](double t, const char* id, const char* text) {
            const float x = xAt(t);
            if (t < 0 || !visible(x))
                return;
            const float hx = std::clamp(x - 5, l.tlX0, std::max(l.tlX0, l.tlX1 - 10));
            Rect(d, x, l.rulerY + 1, 1, l.TracksEnd() - l.rulerY, "#56c697", 8);
            Rect(d, hx, l.rulerY, 10, 10, "#4c7a2f", 10);
            label(hx, l.rulerY, 10, text, "", "center");
            hit(id, hx, l.rulerY, 10, l.rulerH);
        };
        rangeHandle(m.inMs, "range_in", "I");
        rangeHandle(m.outMs, "range_out", "O");
        const double dur = std::max(1.0, m.durationMs);
        Rect(d, l.tlX0, l.scrollY, tlW, l.scrollH, "#333333", 3);
        const float tw =
            std::min(tlW, std::max(14.0f, tlW * static_cast<float>(std::min(1.0, m.viewSpanMs / dur))));
        const float tx =
            l.tlX0 + (tlW - tw) * static_cast<float>(std::clamp(
                                      m.viewStartMs / std::max(1.0, dur - m.viewSpanMs), 0.0, 1.0));
        Rect(d, tx, l.scrollY, tw, l.scrollH, m.dragKind == 3 ? "#eeeeee" : "#aaaaaa", 4);
        hit("scroll", l.tlX0, l.scrollY - 1, tlW, l.scrollH + 2);
        hit("thumb", tx, l.scrollY - 1, tw, l.scrollH + 2);
        label(5, l.scrollY - 1, l.labelW - 8,
              m.catching ? "Seeking..."
              : m.dirty  ? "Unsaved"
                         : "Saved",
              "gray");
        if (!m.status.empty()) {
            const float w = std::min(
                l.sideX - 8, std::max(80.0f, static_cast<float>(text::DefaultTextWidth(m.status) + 12)));
            if (w > 10 && l.previewH >= 24) {
                Rect(d, l.previewX + 3, l.previewY + 3, std::min(w, l.previewW - 6), 16, "#000000d8", 10);
                label(l.previewX + 7, l.previewY + 7, std::min(w - 8, l.previewW - 14), m.status, "accent");
            }
        }
        // The editor chrome is not part of the video preview or capture.
        for (auto& node : out.doc.scene.nodes)
            node.layer = "top";
        return out;
    }
}
