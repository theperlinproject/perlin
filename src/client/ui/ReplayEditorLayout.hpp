#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace perlin::ui {
    // The pages of the settings that show while nothing is chosen.
    enum class ReplayInspector : int { Keys = 0, Scene = 1, Media = 2, Help = 3 };
    enum class ReplayDrag {
        Idle,
        Scrub,
        ScrollTimeline,
        RangeStart,
        RangeEnd,
        Move,
        TrimStart,
        TrimEnd,
        Slider,
    };
    enum class EditorTrack { Speed, Music, Text, Daylight, Video, Picture };
    inline constexpr int kEditorTrackCount = 6;
    inline constexpr uint8_t kAllEditorTracks = (1 << kEditorTrackCount) - 1;
    constexpr uint8_t EditorTrackBit(EditorTrack track) {
        return static_cast<uint8_t>(1 << static_cast<int>(track));
    }

    // The chosen GUI scale, or the largest one with room for the editor. Only small windows go down to the
    // size of the game's menus.
    inline int ReplayEditorScale(int w, int h, int option = 0) {
        const int roomy = std::min(w / 427, h / 240);
        const int tight = std::min({w / 320, h / 240, 2});
        const int largest = std::max({1, roomy, tight});
        return option > 0 ? std::min(option, largest) : largest;
    }

    struct EditorLayoutPrefs {
        bool inspector = true;
        bool touch = false;
    };
    struct EditorLayout {
        float guiW = 0, guiH = 0;
        float grow = 0; // how much higher than for a mouse everything is that a finger presses
        float barH = 22;
        float previewX = 0, previewY = 0, previewW = 0, previewH = 0;
        float areaW = 0; // left of the settings
        float panelX = 0, panelY = 25, panelW = 0, panelH = 0, rowsTop = 0, rowsBottom = 0;
        float transportY = 0, transportH = 15;
        float dockY = 0, dockH = 0;
        float stripY = 0, stripH = 11; // markers and the head of the playhead
        float cardsY = 0, cardH = 0;
        float tracksY = 0, trackPitch = 14, trackH = 12;
        float scrollY = 0, scrollH = 4;
        float tlX0 = 74, tlX1 = 0;
        int trackCount = 0;
        std::array<int, kEditorTrackCount> trackRows{};

        bool Shows(EditorTrack track) const {
            return trackRows[static_cast<size_t>(track)] >= 0;
        }
        float TrackY(EditorTrack track) const {
            return tracksY + static_cast<float>(trackRows[static_cast<size_t>(track)]) * trackPitch;
        }
        bool InPreview(float x, float y) const {
            return x >= previewX && x < previewX + previewW && y >= previewY && y < previewY + previewH;
        }
        bool InPanel(float x, float y) const {
            return panelW > 0 && x >= panelX && x < panelX + panelW && y >= panelY && y < panelY + panelH;
        }
    };

    inline EditorLayout ComputeEditorLayout(int guiW, int guiH, const EditorLayoutPrefs& prefs = {},
                                            uint8_t tracks = 0) {
        EditorLayout l;
        l.guiW = static_cast<float>(std::max(1, guiW));
        l.guiH = static_cast<float>(std::max(1, guiH));
        for (int i = 0; i < kEditorTrackCount; ++i)
            l.trackRows[static_cast<size_t>(i)] = tracks & (1 << i) ? l.trackCount++ : -1;

        constexpr float gap = 5, bottom = 7;
        if (prefs.touch) {
            l.grow = 6;
            l.barH += l.grow;
            l.panelY += l.grow;
            l.transportH += l.grow;
            l.stripH += 3;
            // The rows only grow as far as the picture keeps its place.
            const float room = std::floor(l.guiH * 0.42f) - l.stripH - 2 - gap - bottom - 24;
            const float each = std::floor(room / static_cast<float>(std::max(1, l.trackCount)));
            l.trackPitch = std::clamp(each, l.trackPitch, l.trackPitch + l.grow);
            l.trackH = l.trackPitch - 2;
        }
        const float rows = static_cast<float>(l.trackCount) * l.trackPitch;
        const float around = l.stripH + 2 + gap + rows + bottom;
        const float roomForCards = std::floor(l.guiH * 0.42f) - around;
        l.cardH =
            std::max(24.0f, std::min(std::round(std::clamp(l.guiH * 0.13f, 24.0f, 72.0f)), roomForCards));
        l.dockH = std::min(l.guiH, around + l.cardH);
        l.dockY = l.guiH - l.dockH;
        l.stripY = l.dockY + 1;
        l.cardsY = l.stripY + l.stripH + 1;
        l.tracksY = l.cardsY + l.cardH + gap;
        l.scrollY = l.guiH - bottom + 2;
        l.tlX1 = std::max(l.tlX0 + 1, l.guiW - 8);
        l.transportY = l.dockY - l.transportH - 3;

        if (prefs.inspector) {
            l.panelW = std::round(std::clamp(l.guiW * 0.256f, 123.0f, 176.0f));
            l.panelX = l.guiW - l.panelW - 3;
            l.panelH = std::max(0.0f, l.dockY - 3 - l.panelY);
            l.rowsTop = l.panelY + 20;
            l.rowsBottom = l.panelY + l.panelH - 4;
        }
        l.areaW = prefs.inspector ? l.panelX - 3 : l.guiW;

        constexpr float side = 4;
        const float top = l.barH + 5;
        const float aspect = l.guiW / l.guiH;
        const float room = std::max(0.0f, l.transportY - 4 - top);
        l.previewW = std::floor(std::max(0.0f, std::min(l.areaW - 2 * side, room * aspect)));
        l.previewH = std::floor(l.previewW / aspect);
        l.previewX = std::floor((l.areaW - l.previewW) / 2);
        l.previewY = top + std::floor((room - l.previewH) / 2);
        return l;
    }
}
