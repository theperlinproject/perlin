#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace perlin::ui {
    // Studio uses a desktop workspace, rather than the in-game HUD's 320x240 minimum.
    inline int ReplayEditorScale(int w, int h) {
        return std::clamp(static_cast<int>(std::lround(h / 450.0)), 1,
                          std::max(1, std::min(w / 600, h / 340)));
    }
    struct EditorLayoutPrefs {
        float dockFraction = 0.28f, inspectorFraction = 0.25f;
        bool inspector = true, advancedTracks = false, fitPreview = true;
    };
    struct EditorLayout {
        float guiW = 0, guiH = 0;
        float menuH = 26, dockY = 0, dockH = 0;
        float sideX = 0, sideW = 0, sideTop = 0, sideBottom = 0, rowH = 22, rowsTop = 0;
        float labelW = 76, tlX0 = 0, tlX1 = 0;
        float transportY = 0, rulerY = 0, rulerH = 18, tracksY = 0, trackH = 16, scrollY = 0, scrollH = 8;
        float previewX = 0, previewY = 0, previewW = 0, previewH = 0;
        float previewAreaX = 0, previewAreaY = 0, previewAreaW = 0, previewAreaH = 0;
        int sideVisibleRows = 0, trackCount = 0;
        std::array<int, 7> trackRows{-1, -1, -1, -1, -1, -1, -1};
        bool compact = false;
        float TrackY(int track) const {
            return tracksY + trackRows[track] * trackH;
        }
        float TracksEnd() const {
            return tracksY + trackCount * trackH;
        }
    };
    inline constexpr uint8_t kBasicEditorTracks = 0x09; // camera and markers; other tracks appear as needed
    inline constexpr uint8_t kAllEditorTracks = 0x7f;
    inline EditorLayout ComputeEditorLayout(int guiW, int guiH, const EditorLayoutPrefs& prefs = {},
                                            uint8_t tracks = kBasicEditorTracks) {
        EditorLayout l;
        l.guiW = static_cast<float>(std::max(1, guiW));
        l.guiH = static_cast<float>(std::max(1, guiH));
        l.compact = guiW < 600 || guiH < 340;
        l.menuH = guiW < 560 ? 48.0f : 27.0f;
        if (prefs.advancedTracks)
            tracks = kAllEditorTracks;
        tracks |= 1;
        for (int i = 0; i < 7; ++i)
            if (tracks & (1 << i))
                l.trackRows[i] = l.trackCount++;
        // Keep every visible track and scrollbar within the window, even on small displays.
        const float controls = 62.0f;
        const float minPreview = std::min(100.0f, l.guiH * 0.25f);
        const float maxDock = std::max(0.0f, l.guiH - l.menuH - minPreview);
        const float minDock = std::min(maxDock, controls + l.trackCount * 12.0f);
        l.dockH = std::clamp(l.guiH * std::clamp(prefs.dockFraction, 0.18f, 0.75f), minDock, maxDock);
        l.dockY = l.guiH - l.dockH;
        l.transportY = l.dockY + 6;
        l.rulerY = l.dockY + 30;
        l.rulerH = 16;
        l.tracksY = l.rulerY + l.rulerH;
        l.scrollY = std::max(l.tracksY, l.guiH - 12);
        l.trackH = std::max(0.0f, (l.scrollY - 3 - l.tracksY) / l.trackCount);
        l.labelW = std::min(l.guiW * .25f, l.compact ? 64.0f : 82.0f);
        l.tlX0 = l.labelW;
        l.tlX1 = std::max(l.tlX0 + 1, l.guiW - 7);
        l.sideTop = l.menuH;
        l.sideBottom = l.dockY;
        const bool showSide = prefs.inspector && guiW >= 320 && l.sideBottom - l.sideTop >= 54;
        l.sideW = showSide ? std::clamp(l.guiW * std::clamp(prefs.inspectorFraction, .19f, .48f),
                                        std::min(136.0f, l.guiW * .44f), l.guiW * .48f)
                           : 0;
        l.sideX = l.guiW - l.sideW;
        l.rowsTop = l.sideTop + 28;
        l.sideVisibleRows =
            showSide ? std::max(0, static_cast<int>((l.sideBottom - l.rowsTop - 5) / l.rowH)) : 0;
        l.previewAreaX = 4;
        l.previewAreaY = std::min(l.dockY, l.menuH + 22);
        l.previewAreaW = std::max(0.0f, l.sideX - 8);
        l.previewAreaH = std::max(0.0f, l.dockY - l.previewAreaY - 4);
        l.previewX = l.previewAreaX;
        l.previewY = l.previewAreaY;
        l.previewW = l.previewAreaW;
        l.previewH = l.previewAreaH;
        if (prefs.fitPreview && l.previewW > 0 && l.previewH > 0) {
            const float aspect = l.guiW / l.guiH;
            l.previewW = std::min(l.previewAreaW, l.previewAreaH * aspect);
            l.previewH = l.previewW / aspect;
            l.previewX += (l.previewAreaW - l.previewW) * .5f;
            l.previewY += (l.previewAreaH - l.previewH) * .5f;
        }
        return l;
    }
}
