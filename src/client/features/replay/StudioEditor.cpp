#include "client/features/replay/EditorFrame.hpp"
#include "client/features/replay/PlaybackControls.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/replay/EditorSliders.hpp"
#include "client/systems/replay/TimelineEditor.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/ReplayKit.hpp"
#include "util/Log.hpp"
#include "util/TextMetrics.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

namespace perlin::replay {
    namespace {
        using Drag = ui::ReplayDrag;
        using Clock = std::chrono::steady_clock;
        constexpr double kMostScrubMs = 1500;
        constexpr float kDragSlack = 2;
        constexpr float kSliderSlowdown = 10;

        bool ChangesTimeline(Drag drag) {
            return drag == Drag::RangeStart || drag == Drag::RangeEnd || drag == Drag::Move ||
                   drag == Drag::TrimStart || drag == Drag::TrimEnd || drag == Drag::Slider;
        }

        struct TimelineScrollbar {
            double thumbWidth;
            double rangeMs;
            double travel;

            bool CanScroll() const {
                return rangeMs > 0 && travel > 0;
            }

            double StartMs(double thumbOffset) const {
                return std::clamp(thumbOffset / travel, 0.0, 1.0) * rangeMs;
            }
        };

        TimelineScrollbar MeasureScrollbar(const ui::EditorLayout& layout, double spanMs, double durationMs) {
            constexpr double minThumbWidth = 14.0;
            const double width = std::max(0.0f, layout.tlX1 - layout.tlX0);
            const double thumb =
                std::min(width, std::max(minThumbWidth, width * std::min(1.0, spanMs / durationMs)));
            return {thumb, std::max(0.0, durationMs - spanMs), width - thumb};
        }

        int TrackOf(std::string_view kind) {
            return kind == "shot"    ? kCameraTrack
                   : kind == "speed" ? kSpeedTrack
                   : kind == "day"   ? kTimeOfDayTrack
                                     : -1;
        }
    }

    uint8_t Studio::EditorTracks() const {
        using ui::EditorTrack;
        uint8_t tracks = 0;
        const auto show = [&](EditorTrack track, bool holdsSomething) {
            if (holdsSomething)
                tracks |= ui::EditorTrackBit(track);
        };
        show(EditorTrack::Speed, !timeline.speed.empty());
        show(EditorTrack::Daylight, !timeline.timeOfDay.empty());
        show(EditorTrack::Text, !timeline.texts.empty());
        for (const auto& clip : timeline.media)
            show(clip.kind == MediaKind::Audio   ? EditorTrack::Music
                 : clip.kind == MediaKind::Video ? EditorTrack::Video
                                                 : EditorTrack::Picture,
                 true);
        return tracks;
    }

    std::pair<ui::EditorLayout, ui::TouchFit> Studio::EditorPlace(int guiW, int guiH, int scale) const {
        ui::TouchFit room = TouchRoom(static_cast<float>(scale));
        for (float* edge : {&room.left, &room.right, &room.bottom})
            *edge = room.on ? std::ceil(*edge) : 0;
        auto prefs = editorUi.layout;
        prefs.touch = room.on;
        return {ui::ComputeEditorLayout(guiW - static_cast<int>(room.left + room.right),
                                        guiH - static_cast<int>(room.bottom), prefs, EditorTracks()),
                room};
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
        if (!force && e.drag == Drag::Scrub) {
            e.scrubTarget = ms;
            // Do not repeatedly rebuild the world while dragging backwards.
            // Forward preview is bounded to small, completed seeks; release commits exactly.
            if (ms < replayCtl.TimeMs() || ms - replayCtl.TimeMs() > kMostScrubMs || replayCtl.SeekPending())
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

    void Studio::EditorGoToView(const replay::CamKey& ck) {
        replayCtl.cameraMode = CameraMode::Free;
        camera.x = static_cast<float>(ck.x);
        camera.y = static_cast<float>(ck.y);
        camera.z = static_cast<float>(ck.z);
        camera.yaw = ck.yaw;
        camera.pitch = ck.pitch;
        replayUi.camInit = true;
    }

    void Studio::EditorSetView(CameraMode mode) {
        if (mode == CameraMode::Keyframes && timeline.camera.empty())
            return;
        if (mode == CameraMode::Free && Touching()) {
            StartFlying();
            return;
        }
        using ui::watch::View;
        SetView(mode == CameraMode::Keyframes ? View::Film
                : mode == CameraMode::Free    ? View::Free
                                              : View::Player);
    }

    // Playing shows the film, not the place where the last shot was looked for.
    void Studio::EditorPlay() {
        TogglePlayback();
        if (!replayCtl.Paused() && replayCtl.cameraMode == CameraMode::Free)
            EditorSetView(CameraMode::Keyframes);
    }

    void Studio::EditorFullScreen() {
        auto& e = editorUi;
        EditorFinishDrag();
        e.menu.clear();
        e.cleanPreview = !e.cleanPreview;
        e.fullScreenAt = Clock::now();
        e.leftDown = true;
        e.openedAt = e.fullScreenAt;
        ReleaseCameraInput();
        e.signature.clear();
        if (hud)
            hud->Overlay().ClearOverlay();
    }

    bool Studio::EditorLeave(bool playFilm) {
        editorUi.menu.clear();
        EditorFinishDrag();
        if (timelineDirty || replayUi.dirty)
            SaveEditorProject();
        if (playFilm) {
            EditorSetView(CameraMode::Keyframes);
            replayCtl.Seek(std::max(0.0, replayUi.inMs));
            replayCtl.SetPaused(false);
        }
        OpenWatch();
        return true;
    }

    void Studio::EditorFinishDrag() {
        auto& e = editorUi;
        EditorFinishTyping();
        if (e.drag == Drag::Scrub && e.scrubTarget >= 0 && e.scrubTarget != replayCtl.SeekTargetMs())
            replayCtl.Seek(e.scrubTarget);
        e.scrubTarget = -1;
        const auto before = std::exchange(e.dragStart, std::nullopt);
        if (before)
            EditorRecord(*before);
        e.trimStart.reset();
        e.drag = Drag::Idle;
        e.dragMoved = false;
        e.lastSeekMs = -1e9;
        e.signature.clear();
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
        double distance = perPx * 4;
        const auto consider = [&](double t) {
            if (std::fabs(t - time) < distance) {
                result = t;
                distance = std::fabs(t - time);
            }
        };
        consider(0);
        consider(f.dur);
        consider(f.t);
        for (const auto& mark : f.model.marks)
            consider(mark.timeMs);
        const int moved =
            editorUi.mediaSelection < 0 && editorUi.textSelection < 0 && editorUi.sel.track == kCameraTrack
                ? editorUi.sel.index
                : -1;
        for (int i = 0; i < static_cast<int>(timeline.camera.size()); ++i)
            if (i != moved)
                consider(timeline.camera[static_cast<size_t>(i)].tMs);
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

    // Returns true when the editor is no longer on the screen.
    bool Studio::EditorShortcuts(const EditorFrame& f) {
        EditorUi& e = editorUi;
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
        std::optional<Shot> shot;
        for (int n = 0; n < kShotCount; ++n)
            if (EditorKeyEdge('1' + n))
                shot = static_cast<Shot>(n);
        if (e.typing)
            return false;
        if (PressedBack()) {
            if (replayUi.cameraInput.requested || replayUi.grab || replayUi.startFlying) {
                ReleaseCameraInput();
                if (Touching() && e.cleanPreview)
                    EditorFullScreen();
            } else if (e.drag != Drag::Idle || e.sideDrag.active || e.panning) {
                EditorFinishDrag();
                e.sideDrag.Reset();
                e.panning = false;
                e.leftDown = input.IsMouseDown(Mouse::Left);
            } else if (e.cleanPreview)
                EditorFullScreen();
            else if (!e.menu.empty())
                e.menu.clear();
            else if (EditorHasSelection())
                EditorSelect(-1, -1);
            else
                return EditorLeave(false);
            return false;
        }
        if (!replayUi.focused || input.TextMode() || e.drag != Drag::Idle || e.sideDrag.active || e.panning ||
            input.IsMouseDown(Mouse::Left))
            return false;
        if (tab) {
            if (replayUi.grab)
                ReleaseCameraInput();
            else
                replayUi.grab = true;
            SetStatus(replayUi.grab ? "Look around, Tab or Esc to stop" : "The mouse is free again");
        }
        if (preview) {
            EditorFullScreen();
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
            EditorPlay();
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
        if (shot || k || del || backspace || i || o) {
            e.menu.clear();
            Timeline before = EditorState();
            if (shot)
                EditorAddShot(*shot);
            else if (k && f.shift)
                timelineDirty |= timeline.RemoveNear(kCameraTrack, replayCtl.TimeMs(), kRemoveKeyToleranceMs);
            else if (k)
                EditorAddCameraKey();
            if (del || backspace)
                EditorDeleteSelected();
            if (i) {
                EditorSetRange(true, f.t, f.dur);
                SetStatus("The video starts here");
            }
            if (o) {
                EditorSetRange(false, f.t, f.dur);
                SetStatus("The video ends here");
            }
            EditorRecord(std::move(before));
        }
        if (m)
            EditorAddMarker(f.t);
        if (fit)
            e.view.Fit();
        return false;
    }

    void Studio::EditorSyncPointer(EditorFrame& f) {
        f.captured = replayUi.cameraInput.requested;
        if (!f.captured) {
            f.mx = input.MouseX() / static_cast<float>(f.scale) - f.left;
            f.my = input.MouseY() / static_cast<float>(f.scale);
            f.hud.Overlay().MouseMove(f.mx + f.left, f.my);
        }
        f.hud.UpdateOverlay(f.fbW, f.fbH, f.scale);
        f.inDock = f.my >= f.lay.dockY;
        f.inPanel = f.lay.InPanel(f.mx, f.my);
    }

    void Studio::EditorOpenOptions(const EditorFrame& f) {
        ReleaseCameraInput();
        EditorFinishDrag();
        replayCtl.SetPaused(true);
        host.OpenPauseOptions(f.now);
        f.hud.Overlay().ClearOverlay();
    }

    // Returns true when the editor is no longer on the screen.
    bool Studio::EditorBarHit(const EditorFrame& f, const std::string& id) {
        if (id == "m_watch" || id == "m_play_film")
            return EditorLeave(id == "m_play_film");
        if (id == "m_export") {
            if (!SaveEditorProject())
                return false;
            ExportOpenMenu();
            return true;
        }
        if (id == "g_options") {
            EditorOpenOptions(f);
            return true;
        }
        if (id == "m_save")
            SaveEditorProject();
        else if (id == "m_undo" || id == "m_redo")
            EditorUndo(id == "m_redo");
        return false;
    }

    bool Studio::EditorTransportHit(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        if (id == "t_back")
            EditorSeek(f, f.t - kJumpMs, true);
        else if (id == "t_play")
            EditorPlay();
        else if (id == "t_fwd")
            EditorSeek(f, f.t + kJumpMs, true);
        else if (id == "t_zoomin" || id == "t_zoomout")
            e.view.ZoomAroundCentre(id == "t_zoomin" ? 0.6 : 1.6, f.dur);
        else
            return false;
        return true;
    }

    // A press on "bar:", "from:" or "till:" with the kind and the number of what lies there.
    bool Studio::EditorTimeBarHit(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        const size_t first = id.find(':'), second = id.rfind(':');
        if (first == std::string::npos || second == first)
            return false;
        const std::string part = id.substr(0, first), kind = id.substr(first + 1, second - first - 1);
        const int index = std::atoi(id.c_str() + second + 1);
        const double pressed = ui::EditorTimeAtX(f.lay, f.model, f.mx);
        const Drag drag = part == "from" ? Drag::TrimStart : part == "till" ? Drag::TrimEnd : Drag::Move;
        if (const int track = TrackOf(kind); track >= 0) {
            EditorSelect(track, index);
            replayCtl.SetPaused(true);
            if (drag == Drag::TrimStart) {
                e.drag = drag;
                e.dragOffset = pressed - KeySpan(track, index).first;
                return true;
            }
            if (track == kCameraTrack)
                EditorSetView(CameraMode::Keyframes);
            e.drag = Drag::Scrub;
            EditorSeek(f, pressed, false);
            return true;
        }
        if (kind == "text")
            EditorSelectText(index);
        else if (kind == "clip")
            EditorSelectMedia(index);
        else
            return false;
        if (const MediaClip* clip = SelectedMedia()) {
            e.trimStart = *clip;
            e.dragOffset = pressed - (drag == Drag::TrimEnd ? clip->endMs : clip->startMs);
        } else if (const TextClip* text = SelectedText())
            e.dragOffset = pressed - (drag == Drag::TrimEnd ? text->endMs : text->startMs);
        e.drag = drag;
        replayCtl.SetPaused(true);
        return true;
    }

    bool Studio::EditorTimelineHit(const EditorFrame& f, const std::string& id) {
        EditorUi& e = editorUi;
        if (id == "range_in" || id == "range_out") {
            e.drag = id == "range_in" ? Drag::RangeStart : Drag::RangeEnd;
            e.dragOffset = ui::EditorTimeAtX(f.lay, f.model, f.mx) -
                           (e.drag == Drag::RangeStart ? replayUi.inMs : replayUi.outMs);
        } else if (id == "ruler" || id == "cards" || id == "row") {
            if (id != "ruler")
                EditorSelect(-1, -1);
            e.drag = Drag::Scrub;
            replayCtl.SetPaused(true);
            EditorSeek(f, ui::EditorTimeAtX(f.lay, f.model, f.mx), false);
        } else if (id == "thumb" || id == "scroll") {
            const auto bar = MeasureScrollbar(f.lay, e.view.span, f.dur);
            if (bar.CanScroll()) {
                const double thumbLeft =
                    f.lay.tlX0 + bar.travel * std::clamp(e.view.start / bar.rangeMs, 0.0, 1.0);
                e.drag = Drag::ScrollTimeline;
                e.dragOffset =
                    id == "thumb" ? std::clamp(f.mx - thumbLeft, 0.0, bar.thumbWidth) : bar.thumbWidth * 0.5;
                e.view.start = bar.StartMs(f.mx - e.dragOffset - f.lay.tlX0);
            }
        } else
            return EditorTimeBarHit(f, id);
        return true;
    }

    // Returns true when the editor is no longer on the screen.
    bool Studio::EditorPress(const EditorFrame& f, const ui::EditorHit& hit) {
        auto& e = editorUi;
        const std::string& id = hit.id;
        const std::string openMenu = std::exchange(e.menu, {});
        e.signature.clear();
        if (e.typing && id != "x_text")
            EditorFinishTyping();
        if (id == "menu_shade")
            return false;
        if (id.starts_with("m_") || id == "g_options")
            return EditorBarHit(f, id);
        if (!EditorMenuFor(id).items.empty()) {
            if (openMenu != id)
                e.menu = id;
            return false;
        }

        Timeline before = EditorState();
        bool leave = false;
        const auto row = std::ranges::find(f.model.rows, id, &ui::EditorRow::id);
        if (row != f.model.rows.end() && row->kind == ui::EditorRow::Kind::Slider) {
            e.drag = Drag::Slider;
            e.slider = hit;
            e.dragOffset = row->fraction;
        } else if (const size_t choice = id.find('='); choice != std::string::npos && !id.starts_with("add="))
            leave = EditorPick(f, id.substr(0, choice), std::atoi(id.c_str() + choice + 1));
        else if (!EditorTransportHit(f, id) && !EditorTimelineHit(f, id))
            EditorSettingHit(f, id);
        if (e.drag != Drag::Idle) {
            e.dragMouseX = f.mx;
            e.dragMouseY = f.my;
            e.dragMoved = false;
        }
        if (ChangesTimeline(e.drag))
            e.dragStart = std::move(before);
        else if (!e.typing)
            EditorRecord(std::move(before));
        return leave;
    }

    void Studio::EditorWheel(const EditorFrame& f) {
        EditorUi& e = editorUi;
        const float wheel = inputManager.Scroll();
        if (wheel == 0.0f || e.drag != Drag::Idle)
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
        } else if (f.inPanel) {
            e.menu.clear();
            e.sideScroll = std::max(0, e.sideScroll - static_cast<int>(std::lround(wheel)));
        }
    }

    void Studio::EditorDrag(const EditorFrame& f) {
        EditorUi& e = editorUi;
        if (!f.down) {
            if (e.drag == Drag::Scrub)
                e.scrubTarget = std::clamp(ui::EditorTimeAtX(f.lay, f.model, f.mx), 0.0, f.dur);
            EditorFinishDrag();
            return;
        }
        const bool atOnce = e.drag == Drag::Scrub || e.drag == Drag::ScrollTimeline || e.drag == Drag::Slider;
        if (!e.dragMoved && !atOnce) {
            if (std::abs(f.mx - e.dragMouseX) < kDragSlack && std::abs(f.my - e.dragMouseY) < kDragSlack)
                return;
            e.dragMoved = true;
        }
        if (e.drag == Drag::Scrub) {
            EditorSeek(f, ui::EditorTimeAtX(f.lay, f.model, f.mx), false);
            return;
        }
        if (e.drag == Drag::ScrollTimeline) {
            const auto bar = MeasureScrollbar(f.lay, e.view.span, f.dur);
            if (bar.CanScroll())
                e.view.start = bar.StartMs(f.mx - e.dragOffset - f.lay.tlX0);
            return;
        }
        if (e.drag == Drag::Slider) {
            constexpr float inset = ui::studio::kSliderInset;
            const double width = std::max(1.0f, e.slider.w - 2 * inset);
            const double fraction = f.shift ? e.dragOffset + (f.mx - e.dragMouseX) / width / kSliderSlowdown
                                            : (f.mx - e.slider.x - inset) / width;
            const bool ladder = e.slider.id == "s_speed" || e.slider.id == "p_value";
            EditorSetValue(f, e.slider.id, ladder ? fraction : ScaleOf(e.slider.id).Value(fraction, f.shift));
            return;
        }
        const double time = EditorSnap(f, ui::EditorTimeAtX(f.lay, f.model, f.mx) - e.dragOffset);
        const auto place = [&](double& start, double& end) {
            if (e.drag == Drag::Move) {
                const double length = std::min(f.dur, end - start);
                start = std::clamp(time, 0.0, std::max(0.0, f.dur - length));
                end = start + length;
            } else if (e.drag == Drag::TrimStart)
                start = std::clamp(time, 0.0, std::max(0.0, end - 1));
            else
                end = std::clamp(time, std::min(f.dur, start + 1), f.dur);
        };
        timelineDirty = true;
        if (e.drag == Drag::RangeStart) {
            const double last = replayUi.outMs >= 0 ? std::max(0.0, replayUi.outMs - 1) : f.dur;
            EditorSetRange(true, std::min(time, last), f.dur);
        } else if (e.drag == Drag::RangeEnd)
            EditorSetRange(false, std::max(time, replayUi.inMs >= 0 ? replayUi.inMs + 1 : 0.0), f.dur);
        else if (MediaClip* clip = SelectedMedia()) {
            if (e.drag == Drag::TrimStart && e.trimStart)
                EditorTrimStart(*clip, *e.trimStart, time, f.dur);
            else
                place(clip->startMs, clip->endMs);
        } else if (TextClip* text = SelectedText())
            place(text->startMs, text->endMs);
        else
            TimelineEditor(timeline, e.sel).MoveSelectedBetween(time, f.dur);
    }

    bool Studio::UpdateEditor(ui::Hud& h, int fbW, int fbH) {
        EditorUi& e = editorUi;
        const auto now = Clock::now();
        const int scale = ui::ReplayEditorScale(fbW, fbH, options.guiScale);
        const int guiW = fbW / scale, guiH = fbH / scale;
        EditorFrame f{h,
                      fbW,
                      fbH,
                      now,
                      scale,
                      guiW,
                      guiH,
                      {},
                      std::max(1.0, static_cast<double>(replayCtl.DurationMs())),
                      replayCtl.TimeMs(),
                      input.IsKeyDown(Key::Shift),
                      {},
                      {}};

        e.view.Normalize(f.dur);
        if (EditorShortcuts(f))
            return true;
        if (e.typing)
            EditorTyped();
        if (e.cleanPreview) {
            EditorFullScreenFrame(f);
            return true;
        }
        if (e.drag == Drag::Idle && !e.panning && !replayCtl.Paused())
            e.view.Follow(f.t, f.dur);
        if (!replayUi.status.empty() && now > replayUi.statusUntil)
            replayUi.status.clear();

        EditorDropInvalidSelection();
        const auto [place, room] = EditorPlace(guiW, guiH, scale);
        f.lay = place;
        f.left = room.left;
        EditorFillModel(f);
        f.built = ui::BuildEditor(f.model, f.lay);
        if (room.on)
            EditorFillEdges(f, room);
        EditorForgetHiddenPictures(f);
        if (const std::string dump = ui::DumpScene(f.built.doc);
            dump != e.signature || !h.Overlay().HasOverlay()) {
            e.signature = dump;
            std::string error;
            if (!h.Overlay().SetOverlay(f.built.doc, error))
                Log("ui", "editor: {}", error);
        }

        EditorSyncPointer(f);
        if (renderer && f.lay.previewW > 1 && f.lay.previewH > 1)
            renderer->SetReplayEditorPreview(static_cast<int>(std::lround((f.lay.previewX + f.left) * scale)),
                                             static_cast<int>(std::lround(f.lay.previewY * scale)),
                                             static_cast<int>(std::lround(f.lay.previewW * scale)),
                                             static_cast<int>(std::lround(f.lay.previewH * scale)));
        f.down = input.IsMouseDown(Mouse::Left);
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
            e.menu.clear();
            if (e.drag != Drag::Idle)
                EditorFinishDrag();
            e.leftDown = f.down;
            return true;
        }
        const bool middle = input.IsMouseDown(Mouse::Middle);
        if (middle && !e.middleDown && f.inDock && f.mx >= f.lay.tlX0 && !f.down && e.drag == Drag::Idle) {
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
        const bool touch = room.on;
        if (!f.down) {
            e.restX = f.mx;
            e.restY = f.my;
        } else if (pressed && touch && e.restX >= 0 && e.restY >= 0) {
            // A finger presses only once it moved or stayed, but means where it came down.
            f.mx = e.restX;
            f.my = e.restY;
        }
        const auto sideBar = ui::EditorSideScrollbar(f.lay, f.model.rows, e.sideScroll);
        if (e.menu.empty() &&
            e.sideDrag.Update(sideBar, f.mx, f.my, pressed && e.drag == Drag::Idle, f.down, e.sideScroll)) {
            e.leftDown = f.down;
            return true;
        }
        if (pressed) {
            constexpr float fingerReach = 9;
            const auto* hit = f.built.At(f.mx, f.my, touch ? fingerReach : 0);
            if (!hit && e.typing)
                EditorFinishTyping();
            if (hit && EditorPress(f, *hit)) {
                e.leftDown = f.down;
                return true;
            }
            if (!hit && touch && f.lay.InPreview(f.mx, f.my)) {
                StartFlying();
                return true;
            }
        }
        if (e.drag != Drag::Idle)
            EditorDrag(f);
        e.leftDown = f.down;
        return true;
    }

    // Moves the editor out of rounded corners and paints what it leaves free.
    void Studio::EditorFillEdges(EditorFrame& f, const ui::TouchFit& room) {
        auto& nodes = f.built.doc.scene.nodes;
        for (auto& node : nodes)
            node.x += room.left;
        const float w = f.lay.guiW, h = f.lay.guiH;
        const size_t before = nodes.size();
        ui::SceneBuilder d(nodes);
        const float all = static_cast<float>(f.guiH), wide = static_cast<float>(f.guiW);
        ui::studio::Fill(d, 0, 0, room.left, all, ui::studio::kPanelColor, 1);
        ui::studio::Fill(d, room.left + w, 0, wide - room.left - w, all, ui::studio::kPanelColor, 1);
        ui::studio::Fill(d, 0, h, wide, all - h, ui::studio::kPanelColor, 1);
        for (size_t i = before; i < nodes.size(); ++i)
            nodes[i].layer = "top";
    }

    // Only the picture, and for a moment how to come back.
    void Studio::EditorFullScreenFrame(const EditorFrame& f) {
        constexpr auto noteTime = std::chrono::milliseconds(2500);
        EditorUi& e = editorUi;
        if (e.drag != Drag::Idle)
            EditorFinishDrag();
        const bool touch = Touching();
        if (f.now - e.fullScreenAt < noteTime && (touch || !replayUi.cameraInput.requested)) {
            const auto [scale, guiW, guiH] = ui::OverlayViewport(f.hud, f.fbW, f.fbH);
            const bool flying = replayUi.startFlying || replayUi.grab;
            const std::string note = !touch   ? "Click or press Esc to come back"
                                     : flying ? "The pause button brings the editor back"
                                              : "Tap to come back";
            const float w = static_cast<float>(text::DefaultTextWidth(note)) + 10;
            ui::SceneDoc doc;
            doc.scene.theme = ui::Theme::Replay;
            ui::SceneBuilder d(doc.scene.nodes);
            const float x = std::floor((static_cast<float>(guiW) - w) / 2), y = static_cast<float>(guiH) - 24;
            ui::studio::Panel(d, x, y, w, 14, 2, true);
            ui::studio::Text(d, x + 5, y + 3, w - 6, note, ui::studio::kTextColor, "left", 3);
            for (auto& node : doc.scene.nodes)
                node.layer = "top";
            std::string error;
            if (!f.hud.Overlay().HasOverlay() && !f.hud.Overlay().SetOverlay(doc, error))
                Log("ui", "editor: {}", error);
            f.hud.UpdateOverlay(f.fbW, f.fbH, options.guiScale);
        } else if (f.hud.Overlay().HasOverlay())
            f.hud.Overlay().ClearOverlay();
        const bool down = input.IsMouseDown(Mouse::Left);
        const bool pressed = down && !e.leftDown && f.now - e.openedAt > kClickGrace;
        e.leftDown = down;
        if (pressed && replayUi.focused && !replayUi.cameraInput.requested && !replayUi.startFlying)
            EditorFullScreen();
    }
}
