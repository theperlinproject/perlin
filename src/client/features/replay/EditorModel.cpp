#include "client/features/replay/EditorFrame.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/replay/Timeline.hpp"
#include "client/systems/replay/TimelineEditor.hpp"
#include "client/ui/ReplayControls.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include "util/Log.hpp"

namespace perlin::replay {
    using replay::kCameraTrack;
    using replay::kSpeedTrack;
    using replay::kTimeOfDayTrack;

    namespace {
        using Row = ui::EditorRow;

        std::string Fmt(double v, int decimals = 0) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
            return buf;
        }

        constexpr const char* kTrackTitle[replay::kTrackCount] = {"Camera key", "Speed key", "Time key"};
        class SideRows {
        public:
            explicit SideRows(std::vector<Row>& rows) : rows(rows) {}

            void Header(const std::string& label) {
                Add(Row::Kind::Header, "", label);
            }
            void Info(const std::string& label) {
                Add(Row::Kind::Info, "", label);
            }
            void Cycle(const std::string& id, const std::string& label, const std::string& value) {
                Row& r = Add(Row::Kind::Cycle, id, label);
                r.value = value;
            }
            void Toggle(const std::string& id, const std::string& label, bool on) {
                Row& r = Add(Row::Kind::Toggle, id, label);
                r.on = on;
            }
            void Button(const std::string& id, const std::string& label, bool enabled = true) {
                Row& r = Add(Row::Kind::Button, id, label);
                r.enabled = enabled;
            }

        private:
            Row& Add(Row::Kind kind, const std::string& id, const std::string& label) {
                Row& r = rows.emplace_back();
                r.kind = kind;
                r.id = id;
                r.label = label;
                return r;
            }
            std::vector<Row>& rows;
        };

        struct SideVisuals {
            bool hideHud, players, entities, nametags;
            int speedIdx;
        };

        void AddKeyframeRows(SideRows& rows, const replay::Timeline& tl, const replay::TimelineEditor& ed) {
            rows.Header("Keyframe");
            if (!ed.Valid()) {
                rows.Info("Click a key to edit it.");
                rows.Info("K adds a camera key at");
                rows.Info("the playhead.");
                rows.Button("s_addspeed", "Add speed key here");
                rows.Button("s_addtime", "Add time-of-day key here");
                return;
            }
            const auto [track, index] = ed.Selection();
            rows.Info(std::string(kTrackTitle[track]) + " " + std::to_string(index + 1) + " of " +
                      std::to_string(ed.Count(track)));
            rows.Cycle("s_time", "Time", ui::FormatReplayTimeMs(ed.KeyTime(track, index)));
            rows.Cycle("s_interp", "Easing", replay::InterpName(ed.InterpOf(track, index)));
            if (track == kCameraTrack) {
                const replay::CamKey& ck = tl.camera[static_cast<size_t>(index)];
                rows.Cycle("s_fov", "FOV", Fmt(ck.fov));
                rows.Cycle("s_roll", "Roll", Fmt(ck.roll) + " deg");
                rows.Button("s_setview", "Set from current view");
                rows.Button("s_goview", "Go to this view");
            } else if (track == kSpeedTrack) {
                rows.Cycle("s_value", "Speed", Fmt(tl.speed[static_cast<size_t>(index)].value, 2) + "x");
            } else {
                rows.Cycle("s_value", "Ticks", Fmt(tl.timeOfDay[static_cast<size_t>(index)].value));
            }
            rows.Button("s_delete", "Delete key");
        }

        void AddVisualRows(SideRows& rows, const SideVisuals& v) {
            rows.Header("Visuals");
            rows.Toggle("v_hud", "Hide HUD", v.hideHud);
            rows.Toggle("v_players", "Render players", v.players);
            rows.Toggle("v_entities", "Render entities", v.entities);
            rows.Toggle("v_nametags", "Render nametags", v.nametags);
            rows.Header("Playback");
            rows.Cycle("p_speed", "Speed",
                       Fmt(kSpeedSteps[std::clamp(v.speedIdx, 0, kSpeedStepCount - 1)], 2) + "x");
        }

        void AddShortcutRows(SideRows& rows) {
            rows.Header("Shortcuts");
            for (const char* line : {"Space   play / pause", "K       camera key", "Del     delete key",
                                     "I / O   in / out point", "M       marker", "J / L   seek -/+ 5s",
                                     "F       fit timeline", "Wheel   zoom timeline", "MMB     pan timeline",
                                     "Arrows  step 1 tick", "Tab/RMB mouse look"})
                rows.Info(line);
        }

        const char* CameraLabel(replay::CameraMode mode) {
            return mode == replay::CameraMode::Free     ? "Cam: Free"
                   : mode == replay::CameraMode::Follow ? "Cam: Player"
                                                        : "Cam: Path";
        }
    }

    void Studio::EditorFillModel(EditorFrame& f) {
        EditorUi& e = editorUi;
        ui::EditorModel& m = f.model;
        const replay::TimelineEditor keys(timeline, e.sel);
        m.timeMs = e.scrubTarget >= 0 ? e.scrubTarget : replayCtl.SeekTargetMs();
        m.dirty = timelineDirty || replayUi.dirty;
        m.canUndo = e.history.CanUndo();
        m.canRedo = e.history.CanRedo();
        m.hasRange = replayUi.inMs >= 0 || replayUi.outMs >= 0;
        m.showAdvanced = e.layout.advancedTracks;
        m.fitPreview = e.layout.fitPreview;
        m.inspector = e.layout.inspector;
        m.durationMs = f.dur;
        m.viewStartMs = e.view.start;
        m.viewSpanMs = e.view.span;
        m.inMs = replayUi.inMs;
        m.outMs = replayUi.outMs;
        m.paused = replayCtl.Paused();
        m.ended = replayCtl.AtEnd();
        m.catching = replayCtl.CatchingUp();
        m.hideHud = replayUi.hideHud;
        m.cameraLabel = CameraLabel(replayCtl.cameraMode);
        m.status = e.scrubTarget >= 0 && e.scrubTarget != replayCtl.SeekTargetMs() ? "Release to seek"
                                                                                   : replayUi.status;
        m.title = replayCtl.Meta().name;
        for (const replay::CamKey& k : timeline.camera)
            m.keyMs[kCameraTrack].push_back(k.tMs);
        for (const replay::ValueKey& k : timeline.speed)
            m.keyMs[kSpeedTrack].push_back(k.tMs);
        for (const replay::ValueKey& k : timeline.timeOfDay)
            m.keyMs[kTimeOfDayTrack].push_back(k.tMs);
        for (const replay::Marker& mk : replayCtl.Markers())
            m.markerMs.push_back(static_cast<double>(mk.timeMs));
        m.selTrack = e.sel.track;
        m.selIndex = e.sel.index;
        m.dragKind = e.drag;

        SideRows rows(m.rows);
        m.inspectorTab = e.inspectorTab;
        m.mediaSelection = e.mediaSelection;
        for (const auto& c : timeline.media)
            m.clips.push_back({static_cast<int>(c.kind), c.startMs, c.endMs, c.label});
        if (e.inspectorTab == 0) {
            AddKeyframeRows(rows, timeline, keys);
            rows.Header("Camera & time");
            rows.Button("g_free", "Free camera");
            rows.Button("g_path", "Play camera path", timeline.camera.size() >= 2);
            rows.Button("g_follow", "Follow recorded player");
            rows.Cycle("s_newtime", "Day ticks", Fmt(kfUi.timeTicks));
            rows.Button("s_addtime", "Set time at playhead");
            rows.Toggle("s_freeze", "Freeze time of day", timeline.freezeTimeOfDay);
            rows.Cycle("s_newfov", "Camera FOV", Fmt(kfUi.fov));
            rows.Cycle("s_newroll", "Camera roll", Fmt(kfUi.roll));
            rows.Button("s_addcam", "Add camera key");
            AddShortcutRows(rows);
        } else if (e.inspectorTab == 1) {
            AddVisualRows(rows, {replayUi.hideHud, replayUi.showPlayers, replayUi.showEntities,
                                 replayUi.showNametags, replayUi.speedIdx});
            static const char* fog[] = {"Recorded", "Off", "Custom"};
            static const char* color[] = {"Recorded", "Cool", "Sunset", "Blue", "Forest", "Purple"};
            static const char* weather[] = {"Recorded", "Clear", "Rain", "Storm"};
            rows.Header("Environment");
            rows.Cycle("v_fog", "Fog", fog[timeline.scene.fog]);
            rows.Cycle("v_fogdist", "Distance", Fmt(timeline.scene.fogDistance));
            rows.Cycle("v_fogcolor", "Fog color", color[timeline.scene.fogColor]);
            rows.Cycle("v_weather", "Weather", weather[timeline.scene.weather]);
            rows.Cycle("s_newtime", "Day ticks", Fmt(kfUi.timeTicks));
            rows.Button("s_addtime", "Set time at playhead");
            rows.Toggle("s_freeze", "Freeze time of day", timeline.freezeTimeOfDay);
        } else if (e.inspectorTab == 2) {
            rows.Header("Media library");
            rows.Button("g_import", "Import media...");
            rows.Info("Drop images, audio or video");
            rows.Info("into the editor to import.");
            rows.Info("Media is mixed on export.");
            for (int i = 0; i < static_cast<int>(timeline.media.size()); ++i) {
                const auto& c = timeline.media[static_cast<size_t>(i)];
                rows.Button("media_select_" + std::to_string(i),
                            (i == e.mediaSelection ? "> " : "") + c.label.substr(0, 23));
            }
            if (e.mediaSelection >= 0 && e.mediaSelection < static_cast<int>(timeline.media.size())) {
                const auto& c = timeline.media[static_cast<size_t>(e.mediaSelection)];
                rows.Header("Clip properties");
                rows.Cycle("c_start", "Start", ui::FormatReplayTimeMs(c.startMs));
                rows.Cycle("c_end", "End", ui::FormatReplayTimeMs(c.endMs));
                if (c.kind != MediaKind::Image) {
                    rows.Cycle("c_offset", "Trim", ui::FormatReplayTimeMs(c.offsetMs));
                    rows.Cycle("c_volume", "Volume", Fmt(c.volume * 100) + "%");
                }
                if (c.kind != MediaKind::Audio) {
                    rows.Cycle("c_x", "X", Fmt(c.x * 100) + "%");
                    rows.Cycle("c_y", "Y", Fmt(c.y * 100) + "%");
                    rows.Cycle("c_w", "Width", Fmt(c.width * 100) + "%");
                    rows.Cycle("c_h", "Height", Fmt(c.height * 100) + "%");
                    rows.Button("c_up", "Bring forward");
                    rows.Button("c_down", "Send backward");
                }
                rows.Button("c_split", "Split at playhead", f.t > c.startMs && f.t < c.endMs);
                rows.Button("c_duplicate", "Duplicate clip", timeline.media.size() < 128);
                rows.Button("c_remove", "Remove clip");
            }
        } else {
            rows.Header("Replay controls");
            rows.Info("Drag the timeline to seek.");
            rows.Info("Hold RMB in view to fly.");
            rows.Button("g_free", "Free camera");
            rows.Button("g_follow", "Recorded player");
            rows.Button("s_addcam", "Add camera key [K]");
            rows.Button("g_path", "Play camera path", timeline.camera.size() >= 2);
            rows.Button("g_import", "Import media...");
            rows.Button("g_scene", "Adjust scene and HUD");
            rows.Button("g_export", "Export your video");
            rows.Button("m_options", "Game settings");
            rows.Header("Timeline tools");
            rows.Button("g_marker", "Add marker [M]");
            rows.Button("t_in", "Set export start [I]");
            rows.Button("t_out", "Set export end [O]");
            rows.Button("t_reset_range", "Clear export range", m.hasRange);
            AddShortcutRows(rows);
            rows.Info("Ctrl+S save, Ctrl+Z undo");
            rows.Info("Shift disables snapping");
            rows.Info("Drag panel edges to resize");
        }
        e.sideScroll =
            std::clamp(e.sideScroll, 0, std::max(0, static_cast<int>(m.rows.size()) - f.lay.sideVisibleRows));
        m.sideScroll = e.sideScroll;
    }

}
