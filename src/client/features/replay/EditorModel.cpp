#include "client/features/replay/EditorFrame.hpp"
#include "client/features/replay/EditorWords.hpp"
#include "client/features/replay/PlaybackControls.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/systems/replay/EditorSliders.hpp"
#include "client/systems/replay/TimelineEditor.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/ReplayKit.hpp"
#include "util/TextMetrics.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace perlin::replay {
    namespace {
        using Row = ui::EditorRow;

        std::string Fmt(double v, int decimals = 0) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
            return buf;
        }
        std::string Percent(double part) {
            return Fmt(part * 100) + "%";
        }
        std::string TimeOfDay(double ticks) {
            const int minutes = static_cast<int>(std::lround(std::fmod(ticks + 6000, 24000) * 0.06)) % 1440;
            char buf[16];
            std::snprintf(buf, sizeof buf, "%d:%02d", minutes / 60, minutes % 60);
            return buf;
        }
        std::string Length(double ms) {
            return ms < 1000 ? ui::FormatReplayTenths(ms) : ui::FormatReplayTime(ms);
        }

        class SettingRows {
        public:
            explicit SettingRows(std::vector<Row>& rows) : rows(rows) {}

            void Header(const std::string& label) {
                Add(Row::Kind::Header, "", label);
            }
            void Info(const std::string& label) {
                Add(Row::Kind::Info, "", label);
            }
            void Keys(const std::string& keys, const std::string& what) {
                Add(Row::Kind::Keys, "", what).value = keys;
            }
            void Choice(const std::string& id, const std::string& label, const std::string& value) {
                Add(Row::Kind::Choice, id, label).value = value;
            }
            void Step(const std::string& id, const std::string& label, const std::string& value) {
                Add(Row::Kind::Step, id, label).value = value;
            }
            void Time(const std::string& id, const std::string& label, double ms) {
                Step(id, label, ui::FormatReplayTenths(ms));
            }
            void Slider(const std::string& id, const std::string& label, const std::string& value,
                        double fraction) {
                Row& row = Add(Row::Kind::Slider, id, label);
                row.value = value;
                row.fraction = static_cast<float>(fraction);
            }
            void Slider(const std::string& id, const std::string& label, double amount,
                        const std::string& value) {
                Slider(id, label, value, ScaleOf(id).Fraction(amount));
            }
            void Toggle(const std::string& id, const std::string& label, bool on) {
                Add(Row::Kind::Toggle, id, label).on = on;
            }
            void Button(const std::string& id, const std::string& label, bool enabled = true) {
                Add(Row::Kind::Button, id, label).enabled = enabled;
            }
            void Input(const std::string& id, const std::string& value, bool typing) {
                Row& row = Add(Row::Kind::Input, id, "");
                row.value = value;
                row.on = typing;
            }

        private:
            Row& Add(Row::Kind kind, const std::string& id, const std::string& label) {
                Row& row = rows.emplace_back();
                row.kind = kind;
                row.id = id;
                row.label = label;
                return row;
            }
            std::vector<Row>& rows;
        };

        void AddSpeedSlider(SettingRows& rows, const std::string& id, float speed) {
            rows.Slider(id, "Speed", Percent(speed), SpeedFraction(speed));
        }

        void AddShotRows(SettingRows& rows, const Timeline& timeline, int index, bool filmShown,
                         double startMs) {
            const CamKey& key = timeline.camera[static_cast<size_t>(index)];
            const bool last = index + 1 == static_cast<int>(timeline.camera.size());
            const bool moves =
                key.shot == Shot::Circle || (key.shot == Shot::Fly && !last && !key.CutsToNext());
            rows.Choice("s_camera", "Camera", ShotName(key.shot));
            if (key.shot != Shot::Follow && key.shot != Shot::Player)
                rows.Choice("s_look", "Look at", LookName(key));
            if (!last)
                rows.Choice("s_next", "Next", key.CutsToNext() ? "Cut" : "Smooth");
            if (key.shot == Shot::Fly && last)
                rows.Info("Add a shot to fly to");
            AddSpeedSlider(rows, "s_speed", timeline.SpeedAt(startMs));
            const double zoom = ZoomOf(key.fov);
            rows.Slider("s_zoom", "Zoom", zoom, Fmt(zoom, zoom < 0.995 ? 2 : 1) + "x");
            if (key.shot == Shot::Circle || key.shot == Shot::Follow) {
                rows.Slider("s_distance", "Distance", key.distance, Fmt(key.distance, 1));
                rows.Slider("s_height", "Height", key.height, Fmt(key.height, 1));
            }
            if (key.shot == Shot::Circle)
                rows.Slider("s_turn", "Turn", key.turn, Fmt(key.turn));
            if (moves)
                rows.Choice("s_ease", "Move", EaseWord(key.interp).name);
            rows.Slider("s_roll", "Tilt", key.roll, Fmt(key.roll));
            rows.Time("s_start", "Start", key.tMs);
            if (key.shot != Shot::Follow && key.shot != Shot::Player) {
                rows.Button("s_setview", "Use this view", !filmShown);
                rows.Button("s_goview", "Go to its view");
            }
            rows.Button("s_delete", "Remove shot");
        }

        void AddMediaRows(SettingRows& rows, const Timeline& timeline, const MediaClip& clip, double timeMs) {
            const bool full = timeline.media.size() >= 128;
            if (clip.kind != MediaKind::Image)
                rows.Slider("c_volume", "Volume", clip.volume, Percent(clip.volume));
            rows.Time("c_start", "Start", clip.startMs);
            rows.Time("c_end", "End", clip.endMs);
            if (clip.kind != MediaKind::Image)
                rows.Time("c_offset", "Skip", clip.offsetMs);
            if (clip.kind != MediaKind::Audio) {
                rows.Slider("c_x", "From the left", clip.x, Percent(clip.x));
                rows.Slider("c_y", "From the top", clip.y, Percent(clip.y));
                rows.Slider("c_w", "Width", clip.width, Percent(clip.width));
                rows.Slider("c_h", "Height", clip.height, Percent(clip.height));
                rows.Button("c_up", "Move to front");
                rows.Button("c_down", "Move to back");
            }
            rows.Button("c_split", "Split here", !full && timeMs > clip.startMs && timeMs < clip.endMs);
            rows.Button("c_duplicate", "Copy", !full);
            rows.Button("s_delete", "Remove");
            rows.Info(clip.kind == MediaKind::Audio ? "You hear it once the" : "You see it once the");
            rows.Info("video is saved.");
        }

        void AddTextRows(SettingRows& rows, const TextClip& clip, bool typing) {
            rows.Input("x_text", clip.text, typing);
            rows.Choice("x_place", "Place", TextPlaceName(clip.y));
            rows.Choice("x_color", "Color", kTextColors[static_cast<size_t>(clip.color)].name);
            rows.Slider("x_size", "Size", clip.size, Percent(clip.size));
            rows.Time("x_start", "Start", clip.startMs);
            rows.Time("x_end", "End", clip.endMs);
            rows.Button("s_delete", "Remove text");
        }

        void AddKeyRows(SettingRows& rows, bool touch) {
            if (touch) {
                for (const char* line :
                     {"Tap the picture: fly", "Pause button: stop", "Drag a shot: go there",
                      "Drag an edge: longer,", "or shorter", "Swipe up on the shots:", "zoom time"})
                    rows.Info(line);
                return;
            }
            constexpr std::pair<const char*, const char*> keys[] = {
                {"Space", "Play, stop"}, {"J\nL", "5 s back, on"}, {"Arrows", "One step"},
                {"Home\nEnd", "Ends"},   {"WASD", "Fly"},          {"Right click", "Look"},
                {"Tab", "Look around"},  {"1-5", "Add a shot"},    {"K", "Shot from view"},
                {"Del", "Remove"},       {"I\nO", "Start, end"},   {"M", "Marker"},
                {"P", "Full screen"},    {"Wheel", "Zoom time"},   {"F", "All of it"},
                {"Ctrl\nZ", "Undo"},     {"Ctrl\nY", "Redo"},      {"Ctrl\nS", "Save"},
                {"Shift", "No snapping"}};
            for (const auto& [key, what] : keys)
                rows.Keys(key, what);
        }

        // Where the texts beside the keys begin, 0 when they have no room to line up.
        float KeyColumn(const std::vector<Row>& rows, float w) {
            float keys = 0, texts = 0;
            for (const Row& row : rows) {
                if (row.kind != Row::Kind::Keys)
                    continue;
                keys = std::max(keys, ui::studio::KeysWidth(row.value) + 5);
                texts = std::max(texts, static_cast<float>(text::DefaultTextWidth(row.label)));
            }
            return keys + texts <= w ? keys : 0;
        }
    }

    std::pair<double, double> Studio::KeySpan(int track, int index) const {
        const double duration = std::max(1.0, static_cast<double>(replayCtl.DurationMs()));
        const auto span = [&](const auto& keys) -> std::pair<double, double> {
            const auto at = static_cast<size_t>(index);
            return {at > 0 ? keys[at].tMs : 0.0, at + 1 < keys.size() ? keys[at + 1].tMs : duration};
        };
        return track == kCameraTrack  ? span(timeline.camera)
               : track == kSpeedTrack ? span(timeline.speed)
                                      : span(timeline.timeOfDay);
    }

    void Studio::EditorFillModel(EditorFrame& f) {
        EditorUi& e = editorUi;
        ui::EditorModel& m = f.model;
        const TimelineEditor keys(timeline, e.sel);
        const bool filmShown = replayCtl.cameraMode == CameraMode::Keyframes;
        m.touch = Touching();
        m.timeMs = e.scrubTarget >= 0 ? e.scrubTarget : replayCtl.SeekTargetMs();
        m.dirty = timelineDirty || replayUi.dirty;
        m.canUndo = e.history.CanUndo();
        m.canRedo = e.history.CanRedo();
        m.durationMs = f.dur;
        m.viewStartMs = e.view.start;
        m.viewSpanMs = e.view.span;
        m.inMs = replayUi.inMs;
        m.outMs = replayUi.outMs;
        m.paused = replayCtl.Paused();
        m.ended = replayCtl.AtEnd();
        m.seeking = replayCtl.CatchingUp();
        m.flying = replayCtl.cameraMode == CameraMode::Free;
        m.view = filmShown ? "Film" : m.flying ? "Free" : "Player";
        m.status = replayUi.status;
        m.title = replayCtl.Meta().name;
        m.caret = f.now.time_since_epoch() / std::chrono::milliseconds(500) % 2 == 0;
        for (const Marker& mark : replayCtl.Markers())
            m.marks.push_back({static_cast<double>(mark.timeMs), mark.name});

        const bool keyChosen = e.mediaSelection < 0 && e.textSelection < 0;
        const auto chosen = [&](int track, int index) {
            return keyChosen && e.sel.track == track && e.sel.index == index;
        };
        for (int i = 0; i < keys.Count(kCameraTrack); ++i) {
            const auto [start, end] = KeySpan(kCameraTrack, i);
            m.shots.push_back({start,
                               end,
                               ShotName(timeline.camera[static_cast<size_t>(i)].shot),
                               {},
                               chosen(kCameraTrack, i)});
        }
        for (int i = 0; i < keys.Count(kSpeedTrack); ++i) {
            const auto [start, end] = KeySpan(kSpeedTrack, i);
            const ValueKey& key = timeline.speed[static_cast<size_t>(i)];
            std::string label = Percent(key.value);
            if (key.interp != Interp::Hold && i + 1 < keys.Count(kSpeedTrack))
                label += " > " + Percent(timeline.speed[static_cast<size_t>(i) + 1].value);
            m.Track(ui::EditorTrack::Speed)
                .push_back({"speed:" + std::to_string(i), start, end, label,
                            key.value < 1   ? "#8a6420"
                            : key.value > 1 ? "#2f6a72"
                                            : "#4a4d55",
                            chosen(kSpeedTrack, i), i > 0});
        }
        for (int i = 0; i < keys.Count(kTimeOfDayTrack); ++i) {
            const auto [start, end] = KeySpan(kTimeOfDayTrack, i);
            m.Track(ui::EditorTrack::Daylight)
                .push_back({"day:" + std::to_string(i), start, end,
                            TimeOfDay(timeline.timeOfDay[static_cast<size_t>(i)].value), "#756428",
                            chosen(kTimeOfDayTrack, i), i > 0});
        }
        for (size_t i = 0; i < timeline.media.size(); ++i) {
            const MediaClip& clip = timeline.media[i];
            const auto track = clip.kind == MediaKind::Audio   ? ui::EditorTrack::Music
                               : clip.kind == MediaKind::Video ? ui::EditorTrack::Video
                                                               : ui::EditorTrack::Picture;
            const char* color = clip.kind == MediaKind::Audio   ? "#2f5f8f"
                                : clip.kind == MediaKind::Video ? "#265e4d"
                                                                : "#80483a";
            m.Track(track).push_back({"clip:" + std::to_string(i), clip.startMs, clip.endMs, clip.label,
                                      color, e.mediaSelection == static_cast<int>(i), true, true});
        }
        for (size_t i = 0; i < timeline.texts.size(); ++i) {
            const TextClip& clip = timeline.texts[i];
            m.Track(ui::EditorTrack::Text)
                .push_back({"text:" + std::to_string(i), clip.startMs, clip.endMs, clip.text, "#6d3f86",
                            e.mediaSelection < 0 && e.textSelection == static_cast<int>(i), true, true});
        }

        SettingRows rows(m.rows);
        m.chosen = EditorHasSelection();
        if (const MediaClip* clip = SelectedMedia()) {
            m.heading = clip->label.empty() ? "File" : clip->label;
            m.detail = Length(clip->endMs - clip->startMs);
            AddMediaRows(rows, timeline, *clip, f.t);
        } else if (const TextClip* text = SelectedText()) {
            m.heading = "Text";
            m.detail = Length(text->endMs - text->startMs);
            AddTextRows(rows, *text, e.typing);
        } else if (keys.Valid()) {
            const auto [track, index] = e.sel;
            const auto [start, end] = KeySpan(track, index);
            m.detail = Length(end - start);
            const bool changes = index + 1 < keys.Count(track);
            if (track == kCameraTrack) {
                m.heading = "Shot " + std::to_string(index + 1);
                AddShotRows(rows, timeline, index, filmShown, start);
            } else if (track == kSpeedTrack) {
                m.heading = "Speed";
                AddSpeedSlider(rows, "p_value", timeline.speed[static_cast<size_t>(index)].value);
                if (changes)
                    rows.Choice("p_ease", "Change", EaseWord(keys.InterpOf(track, index)).name);
                rows.Time("p_start", "Start", keys.KeyTime(track, index));
                rows.Button("p_split", "Split here", f.t > start + kKeyMergeMs && f.t < end - kKeyMergeMs);
                rows.Button("s_delete", "Remove");
            } else {
                const float ticks = timeline.timeOfDay[static_cast<size_t>(index)].value;
                m.heading = "Time of day";
                rows.Slider("d_time", "Clock", ticks, TimeOfDay(ticks));
                if (changes)
                    rows.Choice("d_ease", "Change", EaseWord(keys.InterpOf(track, index)).name);
                rows.Time("d_start", "Start", keys.KeyTime(track, index));
                rows.Toggle("v_freeze", "Stop the sun", timeline.freezeTimeOfDay);
                rows.Button("d_split", "Change it here", f.t > keys.KeyTime(track, index) + kKeyMergeMs);
                rows.Button("s_delete", "Remove");
            }
        } else {
            m.heading = "Settings";
            const auto page = static_cast<size_t>(e.inspectorTab);
            m.page = static_cast<int>(page);
            rows.Choice("g_page", "Show", kPageNames[page].name);
            switch (e.inspectorTab) {
            case ui::ReplayInspector::Keys:
                rows.Choice("g_play", "Play at",
                            Fmt(kSpeedSteps[std::clamp(replayUi.speedIdx, 0, kSpeedStepCount - 1)] * 100) +
                                "%");
                rows.Header("Part to save");
                rows.Step("g_from", "Start", ui::FormatReplayTenths(std::max(0.0, replayUi.inMs)));
                rows.Step("g_to", "End",
                          ui::FormatReplayTenths(replayUi.outMs >= 0 ? replayUi.outMs : f.dur));
                rows.Button("g_in", "Start here");
                rows.Button("g_out", "End here");
                rows.Button("g_whole", "Whole replay", replayUi.inMs >= 0 || replayUi.outMs >= 0);
                rows.Header("Project");
                rows.Button("m_save", "Save", m.dirty);
                rows.Button("g_options", "Game settings");
                break;
            case ui::ReplayInspector::Scene:
                rows.Toggle("v_hud", "Show the HUD", !replayUi.hideHud);
                rows.Toggle("v_players", "Show players", replayUi.showPlayers);
                rows.Toggle("v_entities", "Show mobs, items", replayUi.showEntities);
                rows.Toggle("v_nametags", "Show names", replayUi.showNametags);
                rows.Choice("v_weather", "Weather", kWeatherNames[timeline.scene.weather]);
                rows.Choice("v_fog", "Fog", kFogNames[timeline.scene.fog]);
                if (timeline.scene.fog == 2)
                    rows.Slider("v_fogdist", "Fog distance", timeline.scene.fogDistance,
                                Fmt(timeline.scene.fogDistance));
                rows.Choice("v_fogcolor", "Fog tint", kFogColorNames[timeline.scene.fogColor]);
                rows.Button("add=time", "Time of day here");
                rows.Toggle("v_freeze", "Stop the sun", timeline.freezeTimeOfDay);
                break;
            case ui::ReplayInspector::Media:
                rows.Button("g_import", "Add a file");
                if (!m.touch) {
                    rows.Info("Or drop it into the");
                    rows.Info("window.");
                }
                for (size_t i = 0; i < timeline.media.size(); ++i)
                    rows.Button("media:" + std::to_string(i), timeline.media[i].label);
                break;
            case ui::ReplayInspector::Help:
                AddKeyRows(rows, m.touch);
                m.keysWidth = KeyColumn(m.rows, f.lay.panelW - 18);
                break;
            }
        }
        e.sideScroll = std::clamp(e.sideScroll, 0, ui::EditorPanelMaxScroll(f.lay, m.rows));
        m.sideScroll = e.sideScroll;
        if (!e.menu.empty())
            m.menu = EditorMenuFor(e.menu);
        EditorShotPictures(f);
    }
}
