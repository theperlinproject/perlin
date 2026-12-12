#pragma once
#include <string>
#include <vector>

namespace perlin::replay {
    enum class Interp { Smooth = 0, Linear = 1, Hold = 2, EaseIn = 3, EaseOut = 4, EaseInOut = 5 };
    const char* InterpName(Interp i);

    struct CamKey {
        double tMs = 0;
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, roll = 0, fov = 70;
        Interp interp = Interp::Smooth;
        bool operator==(const CamKey&) const = default;
    };
    struct ValueKey {
        double tMs = 0;
        float value = 1;
        Interp interp = Interp::Linear;
        bool operator==(const ValueKey&) const = default;
    };
    struct CamPose {
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, roll = 0, fov = 70;
    };

    enum class MediaKind { Image, Video, Audio };
    struct MediaClip {
        MediaKind kind = MediaKind::Image;
        std::string file, label;
        double startMs = 0, endMs = 5000, offsetMs = 0;
        float x = 0.05f, y = 0.05f, width = 0.3f, height = 0.3f, volume = 1.0f;
        bool operator==(const MediaClip&) const = default;
    };
    struct SceneSettings {
        bool hideHud = true, showPlayers = true, showEntities = true, showNametags = true;
        int fog = 0, fogColor = 0, weather = 0; // recorded, custom; recorded, clear, rain, storm
        float fogDistance = 96.0f;
        bool operator==(const SceneSettings&) const = default;
    };
    bool SafeMediaName(const std::string& name);
    bool ClassifyMedia(const std::string& extension, MediaKind& kind);
    struct Timeline {
        std::vector<CamKey> camera;
        std::vector<ValueKey> speed;
        std::vector<ValueKey> timeOfDay;
        bool freezeTimeOfDay = false;
        SceneSettings scene;
        std::vector<MediaClip> media;
        double inMs = -1, outMs = -1;
        bool operator==(const Timeline&) const = default;

        bool Empty() const {
            return camera.empty() && speed.empty() && timeOfDay.empty() && media.empty() &&
                   scene == SceneSettings{} && !freezeTimeOfDay && inMs < 0 && outMs < 0;
        }
        bool EvaluateCamera(double tMs, CamPose& out) const;
        float SpeedAt(double tMs, float fallback = 1.0f) const;
        bool TimeOfDayAt(double tMs, float& ticks) const;

        void SetCamera(const CamKey& k);
        void SetSpeed(const ValueKey& k);
        void SetTimeOfDay(const ValueKey& k);
        bool RemoveNear(int track, double tMs, double toleranceMs = 150);
        void Clear();

        std::string ToJson() const;
        static bool FromJson(const std::string& text, Timeline& out);
    };

    // Map sorted replay-time boundaries onto the exact exported frame clock.
    // Returned seconds are relative to the selected export range.
    std::vector<double> ExportTimes(const Timeline& tl, double startMs, double endMs, double fps,
                                    const std::vector<double>& boundaries);
    long long CountExportFrames(const Timeline& tl, double startMs, double endMs, double fps);
}
