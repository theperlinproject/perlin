#pragma once
#include "client/ui/Scene.hpp"

#include <span>
#include <string>
#include <vector>

// The screen a replay opens with: the world, and under it all one needs to watch it and save a clip.
namespace perlin::ui {
    namespace watch {
        inline constexpr const char* kBack = "w_back";
        inline constexpr const char* kEdit = "w_edit";
        inline constexpr const char* kPlay = "w_play";
        inline constexpr const char* kRewind = "w_rewind";
        inline constexpr const char* kForward = "w_forward";
        inline constexpr const char* kTrack = "w_track";
        inline constexpr const char* kStart = "w_start";
        inline constexpr const char* kEnd = "w_end";
        inline constexpr const char* kViews = "w_views"; // opens the list of kView
        inline constexpr const char* kView = "w_view";
        inline constexpr const char* kSpeed = "w_speed";
        inline constexpr const char* kSpeedChoice = "w_speeds";
        inline constexpr const char* kHud = "w_hud";
        inline constexpr const char* kAdd = "w_add";
        inline constexpr const char* kRemove = "w_remove";
        inline constexpr const char* kSave = "w_save";
        inline constexpr const char* kFolder = "w_folder";

        inline constexpr const char* kClipShape = "c_shape";
        inline constexpr const char* kClipQuality = "c_quality";
        inline constexpr const char* kClipRate = "c_rate";
        inline constexpr const char* kClipSound = "c_sound";
        inline constexpr const char* kClipHud = "c_hud";
        inline constexpr const char* kClipPlay = "c_play";
        inline constexpr const char* kClipCancel = "c_cancel";
        inline constexpr const char* kClipSave = "c_save";

        enum class View { Player, Behind, Free, Film };
    }

    // What a finger needs that a mouse does not: larger parts, and room for rounded corners.
    struct TouchFit {
        bool on = false;
        float left = 0, top = 0, right = 0, bottom = 0;
        float Grow() const {
            return on ? 8.0f : 0.0f;
        }
    };
    struct WatchModel {
        TouchFit touch;
        bool shown = true;
        bool paused = false, ended = false, seeking = false;
        bool hud = true;
        bool film = false;                  // the replay has a camera path of its own
        bool speeds = false, views = false; // which list is open
        bool clip = false;                  // a part of the replay is chosen
        bool folder = false;                // the status is about a finished video
        bool gallery = false;               // which the device shows among its own
        watch::View view = watch::View::Player;
        double timeMs = 0, durationMs = 0, startMs = 0, endMs = 0;
        double pointedMs = -1; // the time under the pointer
        double speed = 1;
        std::span<const double> speedSteps;
        std::string title, date, status, hover;
        struct Mark {
            double timeMs = 0;
            std::string name;
            bool Fight() const {
                return name == "Kill" || name == "Death";
            }
        };
        std::vector<Mark> marks;
    };

    struct WatchLayout {
        float x = 0, y = 0, w = 0, h = 0;
        float trackX = 0, trackY = 0, trackW = 0;
        float rowsY = 0;
        bool twoRows = false;
        double TimeAt(float mouseX, double durationMs) const;
        float XAt(double timeMs, double durationMs) const;
        bool Holds(float mouseX, float mouseY) const {
            return mouseX >= x && mouseX < x + w && mouseY >= y && mouseY < y + h;
        }
    };
    WatchLayout LayoutWatch(const WatchModel& m, int guiW, int guiH);
    void BuildWatch(SceneDoc& doc, const WatchModel& m, int guiW, int guiH);

    struct ClipModel {
        bool touch = false;
        int shape = 0, quality = 1, rate = 1;
        bool sound = true, hud = true;
        double lengthMs = 0, megabytes = 0;
        std::string picture, status;
        float pictureAspect = 16.0f / 9.0f;
    };
    void BuildClip(SceneDoc& doc, const ClipModel& m, int guiW, int guiH);

    std::string SpeedText(double speed);
}
