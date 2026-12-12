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
        using Clock = std::chrono::steady_clock;
        constexpr double kSeekDragMinMs = 40.0;
        constexpr auto kSeekDragMinInterval = std::chrono::milliseconds(70);
        constexpr auto kClickGrace = std::chrono::milliseconds(150);
        constexpr double kJumpMs = 5000.0, kFineJumpMs = 1000.0;
        constexpr double kRemoveKeyToleranceMs = 400.0;

        struct SideAction {
            std::string base;
            int direction = 0;

            static SideAction Parse(const std::string& id) {
                SideAction a{id, 0};
                if (id.size() > 2 && id[id.size() - 2] == ':') {
                    a.direction = id.back() == '+' ? 1 : -1;
                    a.base = id.substr(0, id.size() - 2);
                }
                return a;
            }
        };

    }
    uint8_t Studio::EditorTracks() const {
        uint8_t tracks = ui::kBasicEditorTracks;
        if (!timeline.speed.empty())
            tracks |= 1 << kSpeedTrack;
        if (!timeline.timeOfDay.empty())
            tracks |= 1 << kTimeOfDayTrack;
        for (const auto& clip : timeline.media)
            tracks |= 1 << (4 + std::clamp(static_cast<int>(clip.kind), 0, 2));
        if (editorUi.inspectorTab == 2 && editorUi.layout.inspector)
            tracks |= 0x70;
        return tracks;
    }

    bool Studio::EditorKeyEdge(int code) {
        EditorUi& e = editorUi;
        const bool down = input.IsKeyDown(code);
        const bool edge = down && !e.keyPrev[code & 255];
        e.keyPrev[code & 255] = down;
        return edge;
    }

    void Studio::EditorSeek(const EditorFrame& f, double ms, bool force) {
        EditorUi& e = editorUi;
        ms = std::clamp(ms, 0.0, f.dur);
        if (!force && e.drag == 1) {
            e.scrubTarget = ms;
            // Do not repeatedly rebuild the world while dragging backwards.
            // Forward preview is bounded to small, completed seeks; release commits exactly.
            if (ms < replayCtl.TimeMs() || ms - replayCtl.TimeMs() > 1500.0 || replayCtl.SeekPending())
                return;
        }
        if (ms == replayCtl.SeekTargetMs() && !replayCtl.AtEnd())
            return;
        if (force ||
            (std::fabs(ms - e.lastSeekMs) > kSeekDragMinMs && f.now - e.lastSeekAt > kSeekDragMinInterval)) {
            replayCtl.Seek(ms);
            e.lastSeekMs = ms;
            e.lastSeekAt = f.now;
        }
    }

    void Studio::EditorTogglePlay() {
        if (replayCtl.AtEnd() || replayCtl.TimeMs() >= replayCtl.DurationMs() - 1) {
            replayCtl.Seek(0);
            replayCtl.SetPaused(false);
        } else {
            replayCtl.SetPaused(!replayCtl.Paused());
        }
    }

    void Studio::EditorGoToView(const replay::CamKey& ck) {
        replayCtl.cameraMode = CameraMode::Free;
        camera.x = static_cast<float>(ck.x);
        camera.y = static_cast<float>(ck.y);
        camera.z = static_cast<float>(ck.z);
        camera.yaw = ck.yaw;
        camera.pitch = ck.pitch;
        replayUi.camInit = true;
    }

    Timeline Studio::EditorState() const {
        Timeline state = timeline;
        state.scene.hideHud = replayUi.hideHud;
        state.scene.showPlayers = replayUi.showPlayers;
        state.scene.showEntities = replayUi.showEntities;
        state.scene.showNametags = replayUi.showNametags;
        state.inMs = replayUi.inMs;
        state.outMs = replayUi.outMs;
        return state;
    }

    void Studio::EditorRecord(Timeline before) {
        if (editorUi.history.Record(std::move(before), EditorState()))
            timelineDirty = true;
    }

    void Studio::EditorRestore(Timeline state) {
        timeline = std::move(state);
        replayUi.hideHud = timeline.scene.hideHud;
        replayUi.showPlayers = timeline.scene.showPlayers;
        replayUi.showEntities = timeline.scene.showEntities;
        replayUi.showNametags = timeline.scene.showNametags;
        replayUi.inMs = timeline.inMs;
        replayUi.outMs = timeline.outMs;
        editorUi.sel = {};
        editorUi.mediaSelection = -1;
        editorUi.sideScroll = 0;
        if (timeline.camera.empty() && replayCtl.cameraMode == CameraMode::Keyframes)
            replayCtl.cameraMode = CameraMode::Free;
        timelineDirty = true;
    }

    void Studio::EditorFinishDrag() {
        auto& e = editorUi;
        if (e.drag == 1 && e.scrubTarget >= 0 && e.scrubTarget != replayCtl.SeekTargetMs())
            replayCtl.Seek(e.scrubTarget);
        e.scrubTarget = -1;
        if (e.dragStart)
            EditorRecord(std::move(*e.dragStart));
        e.dragStart.reset();
        e.trimStart.reset();
        e.drag = 0;
        if (e.dragMoved)
            e.lastKeyClick.clear();
        e.dragMoved = false;
        e.lastSeekMs = -1e9;
        e.signature.clear();
    }

    void Studio::EditorUndo(bool redo) {
        EditorFinishDrag();
        auto state = redo ? editorUi.history.Redo(EditorState()) : editorUi.history.Undo(EditorState());
        if (state) {
            EditorRestore(std::move(*state));
            SetStatus(redo ? "Redone" : "Undone");
        }
    }

    bool Studio::SaveEditorProject() {
        EditorFinishDrag();
        SaveTimeline();
        if (timelineDirty)
            return false;
        if (replayUi.dirty) {
            std::string error;
            if (!replayCtl.SaveMarkers(error)) {
                SetStatus("Could not save markers: " + error);
                return false;
            }
            replayUi.dirty = false;
        }
        SetStatus("Project saved");
        return true;
    }

    void Studio::EditorSetRange(bool in, double time, double duration) {
        time = std::clamp(time, 0.0, duration);
        if (in) {
            replayUi.inMs = std::min(time, std::max(0.0, duration - 1));
            if (replayUi.outMs >= 0 && replayUi.outMs <= replayUi.inMs)
                replayUi.outMs = -1;
        } else {
            replayUi.outMs = std::max(std::min(1.0, duration), time);
            if (replayUi.inMs >= replayUi.outMs)
                replayUi.inMs = -1;
        }
        timelineDirty = true;
    }

    double Studio::EditorSnap(const EditorFrame& f, double time) const {
        if (f.shift)
            return std::clamp(time, 0.0, f.dur);
        const double perPx = f.model.viewSpanMs / std::max(1.0f, f.lay.tlX1 - f.lay.tlX0);
        const double grid = perPx < 4 ? 10 : perPx < 40 ? 100 : perPx < 200 ? 500 : 1000;
        double result = std::round(time / grid) * grid;
        double distance = perPx * 6;
        const auto consider = [&](double t) {
            if (t >= 0 && std::fabs(t - time) < distance) {
                result = t;
                distance = std::fabs(t - time);
            }
        };
        consider(0);
        consider(f.dur);
        consider(f.t);
        for (double t : f.model.markerMs)
            consider(t);
        return std::clamp(result, 0.0, f.dur);
    }

    void Studio::EditorTrimStart(MediaClip& clip, const MediaClip& original, double time, double duration) {
        time = std::clamp(time, 0.0, std::min(duration, std::max(0.0, original.endMs - 1)));
        if (original.kind == MediaKind::Image) {
            clip.startMs = time;
            return;
        }
        if (original.offsetMs <= 0 && time < original.startMs)
            time = original.startMs;
        // Media offsets are on the exported clock, which may differ from the replay clock.
        const auto delta = [&](double t) {
            if (t >= original.startMs)
                return ExportTimes(timeline, original.startMs, t, 60, {t})[0] * 1000;
            return -ExportTimes(timeline, t, original.startMs, 60, {original.startMs})[0] * 1000;
        };
        double offset = original.offsetMs + delta(time);
        if (offset < 0) {
            double lo = time, hi = original.startMs;
            for (int i = 0; i < 14; ++i) {
                const double mid = (lo + hi) * .5;
                if (original.offsetMs + delta(mid) < 0)
                    lo = mid;
                else
                    hi = mid;
            }
            time = hi;
            offset = original.offsetMs + delta(time);
        }
        clip.startMs = time;
        clip.offsetMs = std::max(0.0, offset);
    }

    void Studio::EditorAddCameraKey() {
        if (replayCtl.CatchingUp()) {
            SetStatus("Seeking - add the camera key when ready");
            return;
        }
        replay::CamKey ck;
        ck.tMs = replayCtl.TimeMs();
        ck.x = camera.x;
        ck.y = camera.y;
        ck.z = camera.z;
        ck.yaw = camera.yaw;
        ck.pitch = camera.pitch;
        ck.roll = kfUi.roll;
        ck.fov = kfUi.fov;
        ck.interp = static_cast<replay::Interp>(kfUi.interp);
        replay::TimelineEditor(timeline, editorUi.sel).AddCamera(ck);
        editorUi.mediaSelection = -1;
        editorUi.inspectorTab = 0;
        editorUi.layout.inspector = true;
        editorUi.sideScroll = 0;
        timelineDirty = true;

        SetStatus("Camera key " + std::to_string(timeline.camera.size()) + " at " +
                  ui::FormatReplayTimeMs(ck.tMs));
    }

    void Studio::EditorAddMarker(double tMs, bool announce) {
        replayCtl.AddPlaybackMarker("Marker " + std::to_string(replayCtl.Markers().size() + 1),
                                    static_cast<uint32_t>(tMs));
        replayUi.dirty = true;
        if (announce)
            SetStatus("Marker added at " + ui::FormatReplayTimeMs(tMs));
    }

    bool Studio::EditorShortcuts(const EditorFrame& f) {
        EditorUi& e = editorUi;
        replay::TimelineEditor keys(timeline, e.sel);
        const bool tab = EditorKeyEdge(Key::Tab), space = EditorKeyEdge(Key::Space),
                   preview = EditorKeyEdge('P');
        const bool j = EditorKeyEdge('J'), l = EditorKeyEdge('L'), home = EditorKeyEdge(Key::Home),
                   end = EditorKeyEdge(Key::End);
        const bool prevTick = EditorKeyEdge(Key::Left), nextTick = EditorKeyEdge(Key::Right);
        const bool k = EditorKeyEdge('K'), del = EditorKeyEdge(Key::Delete),
                   backspace = EditorKeyEdge(Key::Backspace);
        const bool i = EditorKeyEdge('I'), o = EditorKeyEdge('O'), m = EditorKeyEdge('M'),
                   fit = EditorKeyEdge('F');
        const bool z = EditorKeyEdge('Z'), y = EditorKeyEdge('Y'), save = EditorKeyEdge('S');
        const bool ctrl = input.IsKeyDown(Key::Control);
        const auto togglePreview = [&] {
            EditorFinishDrag();
            e.cleanPreview = !e.cleanPreview;
            ReleaseCameraInput();
            e.signature.clear();
            f.hud.Overlay().ClearOverlay();
        };
        if (inputManager.Pressed(Action::Pause)) {
            if (replayUi.cameraInput.requested || replayUi.grab)
                ReleaseCameraInput();
            else if (e.drag || e.sideDrag.active || e.panning) {
                EditorFinishDrag();
                e.sideDrag.Reset();
                e.panning = false;
                e.leftDown = input.IsMouseDown(Mouse::Left);
            } else
                togglePreview();
            return false;
        }
        if (!replayUi.focused || input.TextMode() || e.drag || e.sideDrag.active || e.panning ||
            input.IsMouseDown(Mouse::Left))
            return false;
        if (tab) {
            if (replayUi.grab)
                ReleaseCameraInput();
            else
                replayUi.grab = true;
            SetStatus(replayUi.grab ? "Camera controls active - Tab or Esc to release"
                                    : "Camera controls released");
        }
        if (preview) {
            togglePreview();
            return false;
        }
        // Space, WASD and modifier keys must remain camera controls while flying.
        if (replayUi.cameraInput.requested || replayUi.grab)
            return false;
        if (ctrl) {
            if (z)
                EditorUndo(f.shift);
            else if (y)
                EditorUndo(true);
            else if (save)
                SaveEditorProject();
            return false;
        }
        if (space)
            EditorTogglePlay();
        const double jump = f.shift ? kFineJumpMs : kJumpMs;
        if (j)
            EditorSeek(f, replayCtl.SeekTargetMs() - jump, true);
        if (l)
            EditorSeek(f, replayCtl.SeekTargetMs() + jump, true);
        if (prevTick || nextTick) {
            replayCtl.SetPaused(true);
            EditorSeek(f, replayCtl.SeekTargetMs() + (nextTick ? 1 : -1) * (f.shift ? 500.0 : 50.0), true);
        }
        if (home)
            EditorSeek(f, 0, true);
        if (end)
            EditorSeek(f, f.dur, true);
        if (e.cleanPreview)
            return false;
        if (k || del || backspace || i || o) {
            Timeline before = EditorState();
            if (k) {
                if (f.shift)
                    timelineDirty |=
                        timeline.RemoveNear(kCameraTrack, replayCtl.TimeMs(), kRemoveKeyToleranceMs);
                else
                    EditorAddCameraKey();
            }
            if (del || backspace) {
                if (e.mediaSelection >= 0 && e.mediaSelection < static_cast<int>(timeline.media.size())) {
                    timeline.media.erase(timeline.media.begin() + e.mediaSelection);
                    e.mediaSelection = -1;
                    timelineDirty = true;
                } else
                    timelineDirty |= keys.DeleteSelected();
            }
            if (i) {
                EditorSetRange(true, f.t, f.dur);
                SetStatus("Export start set");
            }
            if (o) {
                EditorSetRange(false, f.t, f.dur);
                SetStatus("Export end set");
            }
            EditorRecord(std::move(before));
        }
        if (m)
            EditorAddMarker(f.t, true);
        if (fit)
            e.view.Fit();
        return false;
    }

    void Studio::EditorSyncPointer(EditorFrame& f) {
        const bool captured = replayUi.cameraInput.requested;
        f.captured = captured;
        if (!captured) {
            f.mx = input.MouseX() / static_cast<float>(f.scale);
            f.my = input.MouseY() / static_cast<float>(f.scale);
            f.hud.Overlay().MouseMove(f.mx, f.my);
        }
        f.hud.UpdateOverlay(f.fbW, f.fbH, f.scale);
        const ui::EditorLayout& lay = f.lay;
        f.inMenu = f.my >= 0 && f.my < lay.previewY;
        f.inDock = f.my >= lay.dockY;
        f.inSide = lay.sideW > 0 && f.mx >= lay.sideX && f.my >= lay.sideTop && f.my < lay.sideBottom;
    }

    void Studio::EditorSideAction(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        replay::TimelineEditor keys(timeline, e.sel);
        const auto [base, dir] = SideAction::Parse(id);
        const bool fine = f.shift;
        const auto cycle = [dir](int v, int count) {
            return (v + dir + count) % count;
        };
        if (base.starts_with("inspector_")) {
            e.inspectorTab = std::clamp(base.back() - '0', 0, 3);
            e.sideScroll = 0;
            return;
        }
        if (base.starts_with("media_select_")) {
            e.mediaSelection = std::atoi(base.c_str() + 13);
            keys.Deselect();
            return;
        }
        if (base.starts_with("c_") && e.mediaSelection >= 0 &&
            e.mediaSelection < static_cast<int>(timeline.media.size())) {
            const size_t index = static_cast<size_t>(e.mediaSelection);
            auto& c = timeline.media[index];
            const double step = dir * (fine ? 100.0 : 1000.0);
            const float delta = dir * (fine ? 0.01f : 0.05f);
            if (base == "c_start") {
                const MediaClip original = c;
                EditorTrimStart(c, original, c.startMs + step, f.dur);
            } else if (base == "c_end")
                c.endMs = std::clamp(c.endMs + step, std::min(f.dur, c.startMs + 1), f.dur);
            else if (base == "c_offset")
                c.offsetMs = std::max(0.0, c.offsetMs + step);
            else if (base == "c_volume")
                c.volume = std::clamp(c.volume + delta, 0.0f, 2.0f);
            else if (base == "c_x")
                c.x = std::clamp(c.x + delta, 0.0f, 1 - c.width);
            else if (base == "c_y")
                c.y = std::clamp(c.y + delta, 0.0f, 1 - c.height);
            else if (base == "c_w")
                c.width = std::clamp(c.width + delta, 0.02f, std::max(0.02f, 1 - c.x));
            else if (base == "c_h")
                c.height = std::clamp(c.height + delta, 0.02f, std::max(0.02f, 1 - c.y));
            else if (base == "c_up" && index + 1 < timeline.media.size()) {
                std::swap(c, timeline.media[index + 1]);
                ++e.mediaSelection;
            } else if (base == "c_down" && index > 0) {
                std::swap(c, timeline.media[index - 1]);
                --e.mediaSelection;
            } else if (base == "c_duplicate" && timeline.media.size() < 128) {
                MediaClip copy = c;
                timeline.media.insert(timeline.media.begin() + index + 1, std::move(copy));
                ++e.mediaSelection;
            } else if (base == "c_remove") {
                timeline.media.erase(timeline.media.begin() + index);
                e.mediaSelection = -1;
            } else if (base == "c_split" && f.t > c.startMs && f.t < c.endMs && timeline.media.size() < 128) {
                MediaClip right = c;
                if (c.kind != MediaKind::Image)
                    right.offsetMs += ExportTimes(timeline, c.startMs, f.t, 60.0, {f.t})[0] * 1000.0;
                right.startMs = f.t;
                c.endMs = f.t;
                timeline.media.insert(timeline.media.begin() + index + 1, std::move(right));
                ++e.mediaSelection;
            }
            timelineDirty = true;
            return;
        }
        if (base == "v_fog") {
            timeline.scene.fog = cycle(timeline.scene.fog, 3);
            timelineDirty = true;
            return;
        }
        if (base == "v_fogcolor") {
            timeline.scene.fogColor = cycle(timeline.scene.fogColor, 6);
            timelineDirty = true;
            return;
        }
        if (base == "v_weather") {
            timeline.scene.weather = cycle(timeline.scene.weather, 4);
            timelineDirty = true;
            return;
        }
        if (base == "v_fogdist") {
            timeline.scene.fogDistance =
                std::clamp(timeline.scene.fogDistance + dir * (fine ? 4.0f : 32.0f), 4.0f, 16384.0f);
            timeline.scene.fog = 2;
            timelineDirty = true;
            return;
        }
        if (base == "g_free") {
            replayCtl.cameraMode = CameraMode::Free;
            SetStatus("Hold right mouse button, use WASD to fly");
            return;
        }
        if (base == "g_follow") {
            replayCtl.cameraMode = CameraMode::Follow;
            return;
        }
        if (base == "g_path" && timeline.camera.size() >= 2) {
            replayCtl.cameraMode = CameraMode::Keyframes;
            EditorSeek(f, timeline.camera.front().tMs, true);
            replayCtl.SetPaused(false);
            return;
        }
        if (base == "g_scene") {
            e.inspectorTab = 1;
            e.sideScroll = 0;
            return;
        }
        if (base == "g_marker") {
            EditorAddMarker(f.t, true);
            return;
        }
        if (base == "g_import") {
            if (!host.PickMediaFile())
                SetStatus("Drop a media file into the window");
            return;
        }
        if (base == "s_newtime") {
            kfUi.timeTicks = std::fmod(kfUi.timeTicks + dir * (fine ? 100.0f : 1000.0f) + 24000.0f, 24000.0f);
            return;
        }
        if (base == "s_newfov") {
            kfUi.fov = std::clamp(kfUi.fov + dir * (fine ? 1.0f : 5.0f), 1.0f, 170.0f);
            return;
        }
        if (base == "s_newroll") {
            kfUi.roll = std::clamp(kfUi.roll + dir * (fine ? 1.0f : 5.0f), -180.0f, 180.0f);
            return;
        }
        if (base == "s_freeze") {
            timeline.freezeTimeOfDay = !timeline.freezeTimeOfDay;
            timelineDirty = true;
            return;
        }
        if (base == "s_addcam") {
            EditorAddCameraKey();
            return;
        }
        const bool edited = [&] {
            if (base == "s_time")
                return keys.NudgeTime(dir, fine, f.dur);
            if (base == "s_interp")
                return keys.CycleInterp(dir);
            if (base == "s_fov")
                return keys.NudgeFov(dir, fine);
            if (base == "s_roll")
                return keys.NudgeRoll(dir, fine);
            if (base == "s_value")
                return keys.StepSpeed(dir) || keys.NudgeTimeOfDay(dir, fine);
            if (base == "s_setview") {
                const bool done = keys.SetPose(camera.x, camera.y, camera.z, camera.yaw, camera.pitch);
                if (done)
                    SetStatus("Key updated from the current view");
                return done;
            }
            if (base == "s_delete")
                return keys.DeleteSelected();
            if (base == "s_addspeed") {
                keys.AddSpeed(f.t, 1.0f);
                e.layout.advancedTracks = true;
                e.inspectorTab = 0;
                e.sideScroll = 0;
                return true;
            }
            if (base == "s_addtime") {
                keys.AddTimeOfDay(f.t, kfUi.timeTicks);
                e.layout.advancedTracks = true;
                e.inspectorTab = 0;
                e.sideScroll = 0;
                return true;
            }
            return false;
        }();
        timelineDirty |= edited;
        if (base == "s_goview") {
            if (const replay::CamKey* ck = keys.SelectedCamera()) {
                EditorGoToView(*ck);
                if (replayCtl.cameraMode == replay::CameraMode::Keyframes)
                    replayCtl.cameraMode = replay::CameraMode::Free;
            }
        } else if (base == "v_hud") {
            timelineDirty = true;
            replayUi.hideHud = !replayUi.hideHud;
        } else if (base == "v_players") {
            replayUi.showPlayers = !replayUi.showPlayers;
            timelineDirty = true;
        } else if (base == "v_entities") {
            replayUi.showEntities = !replayUi.showEntities;
            timelineDirty = true;
        } else if (base == "v_nametags") {
            replayUi.showNametags = !replayUi.showNametags;
            timelineDirty = true;
        } else if (base == "p_speed") {
            replayUi.speedIdx = std::clamp(replayUi.speedIdx + dir, 0, kSpeedStepCount - 1);
            replayCtl.SetSpeed(replayUi.baseSpeed = kSpeedSteps[replayUi.speedIdx]);
        }
    }

    void Studio::EditorOpenOptions(const EditorFrame& f) {
        ReleaseCameraInput();
        EditorFinishDrag();
        replayCtl.SetPaused(true);
        host.OpenPauseOptions(f.now);
        f.hud.Overlay().ClearOverlay();
    }

    bool Studio::EditorMenuHit(const EditorFrame& f, const std::string& id) {
        if (id == "m_exit") {
            if (SaveEditorProject()) {
                ExitPlayback(f.hud);
                return true;
            }
            return false;
        }
        if (id == "m_export" || id == "g_export") {
            if (!SaveEditorProject())
                return false;
            ExportOpenMenu();
            return true;
        }
        if (id == "m_options") {
            EditorOpenOptions(f);
            return true;
        }
        if (id == "m_save") {
            SaveEditorProject();
            return false;
        }
        if (id == "m_undo" || id == "m_redo") {
            EditorUndo(id == "m_redo");
            return false;
        }
        if (id == "m_panel") {
            editorUi.layout.inspector = !editorUi.layout.inspector;
            editorUi.sideScroll = 0;
            return false;
        }
        if (id == "m_fitpreview") {
            editorUi.layout.fitPreview = !editorUi.layout.fitPreview;
            return false;
        }
        if (id == "m_camera") {
            int mode = (static_cast<int>(replayCtl.cameraMode) + 1) % 3;
            if (mode == static_cast<int>(CameraMode::Keyframes) && timeline.camera.empty())
                mode = 0;
            replayCtl.cameraMode = static_cast<CameraMode>(mode);
        } else if (id == "m_hud") {
            replayUi.hideHud = !replayUi.hideHud;
            timelineDirty = true;
        } else if (id == "m_preview") {
            editorUi.cleanPreview = !editorUi.cleanPreview;
            ReleaseCameraInput();
            f.hud.Overlay().ClearOverlay();
        } else if (id == "m_marker")
            EditorAddMarker(f.t, false);
        return false;
    }

    bool Studio::EditorTransportHit(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        if (id == "t_start")
            EditorSeek(f, 0, true);
        else if (id == "t_back")
            EditorSeek(f, f.t - kJumpMs, true);
        else if (id == "t_play")
            EditorTogglePlay();
        else if (id == "t_fwd")
            EditorSeek(f, f.t + kJumpMs, true);
        else if (id == "t_end")
            EditorSeek(f, f.dur, true);
        else if (id == "t_zoomin" || id == "t_zoomout")
            e.view.ZoomAroundCentre(id == "t_zoomin" ? 0.6 : 1.6, f.dur);
        else if (id == "t_fit")
            e.view.Fit();
        else if (id == "t_tracks")
            e.layout.advancedTracks = !e.layout.advancedTracks;
        else if (id == "t_in")
            EditorSetRange(true, f.t, f.dur);
        else if (id == "t_out")
            EditorSetRange(false, f.t, f.dur);
        else if (id == "t_reset_range") {
            replayUi.inMs = replayUi.outMs = -1;
            timelineDirty = true;
        } else if (id == "t_addkey")
            EditorAddCameraKey();
        else if (id == "t_delkey")
            timelineDirty |= replay::TimelineEditor(timeline, e.sel).DeleteSelected();
        else
            return false;
        return true;
    }

    bool Studio::EditorTimelineHit(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        replay::TimelineEditor keys(timeline, e.sel);
        if (id == "resize_side" || id == "resize_dock") {
            e.drag = id == "resize_side" ? 7 : 8;
        } else if (id == "range_in" || id == "range_out") {
            e.drag = id == "range_in" ? 9 : 10;
            e.dragOffset =
                ui::EditorTimeAtX(f.lay, f.model, f.mx) - (e.drag == 9 ? replayUi.inMs : replayUi.outMs);
        } else if (id.starts_with("clip:") || id.starts_with("trim_start:") || id.starts_with("trim_end:")) {
            const int index = std::atoi(id.c_str() + id.find(':') + 1);
            if (index < 0 || index >= static_cast<int>(timeline.media.size()))
                return false;
            keys.Deselect();
            e.inspectorTab = 2;
            e.sideScroll = 0;
            e.mediaSelection = index;
            e.layout.inspector = true;
            auto& c = timeline.media[static_cast<size_t>(index)];
            e.drag = id.starts_with("trim_start:") ? 5 : id.starts_with("trim_end:") ? 6 : 4;
            e.trimStart = c;
            e.dragOffset = ui::EditorTimeAtX(f.lay, f.model, f.mx) - (e.drag == 6 ? c.endMs : c.startMs);
            replayCtl.SetPaused(true);
        } else if (id == "ruler" || id.starts_with("track")) {
            e.drag = 1;
            replayCtl.SetPaused(true);
            if (id.starts_with("track")) {
                keys.Deselect();
                e.mediaSelection = -1;
            }
            EditorSeek(f, ui::EditorTimeAtX(f.lay, f.model, f.mx), false);
        } else if (id.starts_with("key:")) {
            int track = 0, index = 0;
            std::sscanf(id.c_str(), "key:%d:%d", &track, &index);
            keys.Select(track, index);
            e.mediaSelection = -1;
            e.inspectorTab = 0;
            e.sideScroll = 0;
            e.layout.inspector = true;
            if (keys.Valid()) {
                replayCtl.SetPaused(true);
                e.drag = 2;
                e.dragTrack = track;
                e.dragOffset = ui::EditorTimeAtX(f.lay, f.model, f.mx) - keys.KeyTime(track, index);
                // Single click selects without changing the free-camera pose or playhead.
                // A deliberate double click jumps to the selected shot.
                const bool doubleClick =
                    e.lastKeyClick == id && f.now - e.lastKeyClickAt < std::chrono::milliseconds(350);
                e.lastKeyClick = id;
                e.lastKeyClickAt = f.now;
                if (doubleClick) {
                    EditorSeek(f, keys.KeyTime(track, index), true);
                    if (track == kCameraTrack) {
                        replayCtl.cameraMode = CameraMode::Free;
                        AdoptCameraKey(timeline.camera[static_cast<size_t>(index)]);
                    }
                    e.lastKeyClick.clear();
                }
            }
        } else if (id == "thumb" || id == "scroll") {
            const double width = std::max(0.0f, f.lay.tlX1 - f.lay.tlX0);
            const double thumb = std::min(width, std::max(14.0, width * std::min(1.0, e.view.span / f.dur)));
            const double range = std::max(0.0, f.dur - e.view.span), travel = width - thumb;
            if (range > 0 && travel > 0) {
                const double tx = f.lay.tlX0 + travel * std::clamp(e.view.start / range, 0.0, 1.0);
                e.drag = 3;
                e.dragOffset = id == "thumb" ? std::clamp(f.mx - tx, 0.0, thumb) : thumb * 0.5;
                e.view.start = std::clamp((f.mx - e.dragOffset - f.lay.tlX0) / travel, 0.0, 1.0) * range;
            }
        } else {
            return false;
        }
        return true;
    }

    void Studio::AdoptCameraKey(const replay::CamKey& ck) {
        kfUi.fov = ck.fov;
        kfUi.roll = ck.roll;
        kfUi.interp = static_cast<int>(ck.interp);
        if (replayCtl.cameraMode != replay::CameraMode::Keyframes)
            EditorGoToView(ck);
    }

    bool Studio::EditorPress(const EditorFrame& f, const std::string& id) {
        if (!id.starts_with("key:"))
            editorUi.lastKeyClick.clear();
        if (id == "m_undo" || id == "m_redo" || id == "m_save" || id == "m_exit" || id == "m_export" ||
            id == "g_export")
            return EditorMenuHit(f, id);
        Timeline before = EditorState();
        bool leave = false;
        if (id.starts_with("m_"))
            leave = EditorMenuHit(f, id);
        else if (!EditorTransportHit(f, id) && !EditorTimelineHit(f, id))
            EditorSideAction(f, id);
        auto& e = editorUi;
        if (e.drag) {
            e.dragMouseX = f.mx;
            e.dragMouseY = f.my;
            e.dragMoved = false;
        }
        if (e.drag == 2 || (e.drag >= 4 && e.drag <= 6) || e.drag == 9 || e.drag == 10)
            e.dragStart = std::move(before);
        else
            EditorRecord(std::move(before));
        if (!leave)
            e.signature.clear();
        return leave;
    }

    void Studio::EditorWheel(const EditorFrame& f) {
        EditorUi& e = editorUi;
        const float wheel = inputManager.Scroll();
        if (wheel == 0.0f || e.drag != 0)
            return;
        if (f.inDock && f.mx >= f.lay.tlX0) {
            replayCtl.SetPaused(true);
            if (f.shift) {
                e.view.Pan(static_cast<double>(wheel), f.dur);
            } else {
                const double anchor = ui::EditorTimeAtX(f.lay, f.model, f.mx);
                const double fraction = (f.mx - f.lay.tlX0) / std::max(1.0f, f.lay.tlX1 - f.lay.tlX0);
                e.view.ZoomAt(anchor, fraction, static_cast<double>(wheel), f.dur);
            }
        } else if (f.inSide) {
            e.sideScroll = std::max(0, e.sideScroll - static_cast<int>(std::lround(wheel)));
        }
    }

    void Studio::EditorDrag(const EditorFrame& f) {
        EditorUi& e = editorUi;
        replay::TimelineEditor keys(timeline, e.sel);
        if (f.down) {
            if (!e.dragMoved && e.drag != 1 && e.drag != 3) {
                if (std::abs(f.mx - e.dragMouseX) < 2 && std::abs(f.my - e.dragMouseY) < 2)
                    return;
                e.dragMoved = true;
            }
            if (e.drag == 1) {
                EditorSeek(f, ui::EditorTimeAtX(f.lay, f.model, f.mx), false);
            } else if (e.drag == 2 && keys.Valid() && e.sel.track == e.dragTrack) {
                double nt = ui::EditorTimeAtX(f.lay, f.model, f.mx) - e.dragOffset;
                nt = EditorSnap(f, nt);
                if (std::fabs(nt - keys.KeyTime(e.sel.track, e.sel.index)) > 0.01)
                    timelineDirty |= keys.MoveSelectedTo(nt);
            } else if (e.drag == 4 && e.mediaSelection >= 0 &&
                       e.mediaSelection < static_cast<int>(timeline.media.size())) {
                auto& c = timeline.media[static_cast<size_t>(e.mediaSelection)];
                const double length = std::min(f.dur, c.endMs - c.startMs);
                const double nt = ui::EditorTimeAtX(f.lay, f.model, f.mx) - e.dragOffset;
                c.startMs = std::clamp(EditorSnap(f, nt), 0.0, std::max(0.0, f.dur - length));
                c.endMs = c.startMs + length;
                timelineDirty = true;
            } else if ((e.drag == 5 || e.drag == 6) && e.trimStart && e.mediaSelection >= 0 &&
                       e.mediaSelection < static_cast<int>(timeline.media.size())) {
                auto& c = timeline.media[static_cast<size_t>(e.mediaSelection)];
                const double nt = EditorSnap(f, ui::EditorTimeAtX(f.lay, f.model, f.mx) - e.dragOffset);
                if (e.drag == 5)
                    EditorTrimStart(c, *e.trimStart, nt, f.dur);
                else
                    c.endMs = std::clamp(nt, std::min(f.dur, c.startMs + 1), f.dur);
                timelineDirty = true;
            } else if (e.drag == 7) {
                e.layout.inspectorFraction = std::clamp((f.lay.guiW - f.mx) / f.lay.guiW, .19f, .48f);
            } else if (e.drag == 8) {
                e.layout.dockFraction = std::clamp((f.lay.guiH - f.my) / f.lay.guiH, .18f, .75f);
            } else if (e.drag == 9 || e.drag == 10) {
                const double nt = EditorSnap(f, ui::EditorTimeAtX(f.lay, f.model, f.mx) - e.dragOffset);
                if (e.drag == 9)
                    EditorSetRange(
                        true, std::min(nt, replayUi.outMs >= 0 ? std::max(0.0, replayUi.outMs - 1) : f.dur),
                        f.dur);
                else
                    EditorSetRange(false, std::max(nt, replayUi.inMs >= 0 ? replayUi.inMs + 1 : 0.0), f.dur);
            } else if (e.drag == 3) {
                const double width = std::max(0.0f, f.lay.tlX1 - f.lay.tlX0);
                const double thumb =
                    std::min(width, std::max(14.0, width * std::min(1.0, e.view.span / f.dur)));
                const double range = std::max(0.0, f.dur - e.view.span), travel = width - thumb;
                if (range > 0 && travel > 0)
                    e.view.start = std::clamp((f.mx - e.dragOffset - f.lay.tlX0) / travel, 0.0, 1.0) * range;
            }
            return;
        }
        if (e.drag == 1)
            e.scrubTarget = std::clamp(ui::EditorTimeAtX(f.lay, f.model, f.mx), 0.0, f.dur);
        EditorFinishDrag();
    }

    bool Studio::UpdateEditor(ui::Hud& h, int fbW, int fbH) {
        EditorUi& e = editorUi;
        const auto now = Clock::now();
        const int scale = ui::ReplayEditorScale(fbW, fbH);
        const int guiW = fbW / scale, guiH = fbH / scale;
        const uint8_t tracks = EditorTracks();
        EditorFrame f{h,
                      fbW,
                      fbH,
                      now,
                      scale,
                      guiW,
                      guiH,
                      ui::ComputeEditorLayout(guiW, guiH, e.layout, tracks),
                      std::max(1.0, static_cast<double>(replayCtl.DurationMs())),
                      replayCtl.TimeMs(),
                      input.IsKeyDown(Key::Shift),
                      {},
                      {}};

        e.view.Normalize(f.dur);
        if (EditorShortcuts(f))
            return true;
        if (e.cleanPreview) {
            h.Overlay().ClearOverlay();
            EditorFinishDrag();
            e.leftDown = input.IsMouseDown(0);
            return true;
        }
        if (e.drag == 0 && !e.panning && !replayCtl.Paused())
            e.view.Follow(f.t, f.dur);
        if (!replayUi.status.empty() && now > replayUi.statusUntil)
            replayUi.status.clear();

        replay::TimelineEditor(timeline, e.sel).DropInvalidSelection();
        EditorFillModel(f);
        f.built = ui::BuildEditor(f.model, f.lay);
        if (const std::string dump = ui::DumpScene(f.built.doc);
            dump != e.signature || !h.Overlay().HasOverlay()) {
            e.signature = dump;
            std::string error;
            if (!h.Overlay().SetOverlay(f.built.doc, error))
                Log("ui", "editor: {}", error);
        }

        EditorSyncPointer(f);
        if (renderer && e.layout.fitPreview && f.lay.previewW > 1 && f.lay.previewH > 1)
            renderer->SetReplayEditorPreview(static_cast<int>(std::lround(f.lay.previewX * scale)),
                                             static_cast<int>(std::lround(f.lay.previewY * scale)),
                                             static_cast<int>(std::lround(f.lay.previewW * scale)),
                                             static_cast<int>(std::lround(f.lay.previewH * scale)));
        f.down = input.IsMouseDown(0);
        if (!replayUi.focused) {
            EditorFinishDrag();
            e.sideDrag.Reset();
            e.panning = false;
            e.leftDown = f.down;
            e.middleDown = input.IsMouseDown(Mouse::Middle);
            return true;
        }
        if (f.captured) {
            e.sideDrag.Reset();
            if (e.drag)
                EditorFinishDrag();
            e.leftDown = f.down;
            return true;
        }
        const bool middle = input.IsMouseDown(Mouse::Middle);
        if (middle && !e.middleDown && f.inDock && f.mx >= f.lay.tlX0 && !f.down && !e.drag) {
            e.panning = true;
            replayCtl.SetPaused(true);
            e.panMouseX = f.mx;
        }
        e.middleDown = middle;
        if (e.panning) {
            if (!middle || f.down)
                e.panning = false;
            else {
                const double dx = f.mx - e.panMouseX;
                e.view.start -= dx * e.view.span / std::max(1.0f, f.lay.tlX1 - f.lay.tlX0);
                e.view.Normalize(f.dur);
                e.panMouseX = f.mx;
            }
            e.leftDown = f.down;
            return true;
        }
        EditorWheel(f);
        const bool pressed = f.down && !e.leftDown && now - e.openedAt > kClickGrace;
        const auto sideBar =
            ui::EditorSideScrollbar(f.lay, static_cast<int>(f.model.rows.size()), e.sideScroll);
        if (e.sideDrag.Update(sideBar, f.mx, f.my, pressed && e.drag == 0, f.down, e.sideScroll)) {
            e.leftDown = f.down;
            return true;
        }
        if (pressed) {
            const auto hit = std::ranges::find_if(
                f.built.hits.rbegin(), f.built.hits.rend(), [&](const ui::EditorHit& it) {
                    return f.mx >= it.x && f.mx < it.x + it.w && f.my >= it.y && f.my < it.y + it.h;
                });
            if (hit != f.built.hits.rend() && EditorPress(f, hit->id)) {
                e.leftDown = f.down;
                return true;
            }
        }
        if (e.drag)
            EditorDrag(f);
        e.leftDown = f.down;
        return true;
    }
}
