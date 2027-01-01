#include "client/features/replay/PlaybackControls.hpp"
#include "client/features/replay/Studio.hpp"

#include "client/systems/bindings/Keys.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/ReplayKit.hpp"
#include "client/ui/ReplayWatch.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <utility>

namespace perlin::replay {
    using ui::watch::View;

    struct Studio::ClipPicture {
        std::mutex mutex;
        Texture frame;
    };

    namespace {
        constexpr double kShortestClipMs = 500;
        constexpr int kPictureWidth = 384;

        std::string DateLabel(int64_t unixTime) {
            if (unixTime <= 0)
                return {};
            const std::time_t time = static_cast<std::time_t>(unixTime);
            std::tm local{};
#ifdef _WIN32
            localtime_s(&local, &time);
#else
            localtime_r(&time, &local);
#endif
            char text[48];
            std::strftime(text, sizeof text, "%b %d, %Y  %H:%M", &local);
            return text;
        }

        Texture Shrink(uint32_t w, uint32_t h, uint32_t pitch, const uint8_t* bgra, bool flip) {
            Texture out;
            out.width = std::min(kPictureWidth, static_cast<int>(w));
            out.height = std::max(
                1, static_cast<int>(static_cast<uint64_t>(h) * static_cast<uint32_t>(out.width) / w));
            out.pixels.resize(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4);
            constexpr uint32_t samples = 4;
            const auto place = [](int cell, uint32_t sample, int cells, uint32_t length) {
                const uint64_t steps = static_cast<uint64_t>(cell) * samples + sample;
                return static_cast<uint32_t>(steps * length / (static_cast<uint64_t>(cells) * samples));
            };
            size_t at = 0;
            for (int y = 0; y < out.height; ++y)
                for (int x = 0; x < out.width; ++x) {
                    uint32_t sum[3] = {};
                    for (uint32_t j = 0; j < samples; ++j) {
                        const uint32_t row = place(y, j, out.height, h);
                        const uint8_t* line = bgra + static_cast<size_t>(flip ? h - 1 - row : row) * pitch;
                        for (uint32_t i = 0; i < samples; ++i) {
                            const uint8_t* pixel = line + static_cast<size_t>(place(x, i, out.width, w)) * 4;
                            for (int c = 0; c < 3; ++c)
                                sum[c] += pixel[2 - c];
                        }
                    }
                    for (const uint32_t channel : sum)
                        out.pixels[at++] = static_cast<unsigned char>(channel / (samples * samples));
                    out.pixels[at++] = 255;
                }
            return out;
        }

        // The middle of the picture, as an export with that shape shows it.
        Texture Crop(const Texture& full, float aspect) {
            Texture out;
            out.width = std::min(full.width, static_cast<int>(static_cast<float>(full.height) * aspect));
            out.height = std::min(full.height, static_cast<int>(static_cast<float>(full.width) / aspect));
            if (out.width < 1 || out.height < 1)
                return {};
            const auto lineBytes = static_cast<ptrdiff_t>(out.width) * 4;
            const int left = (full.width - out.width) / 2, top = (full.height - out.height) / 2;
            for (int y = 0; y < out.height; ++y) {
                const auto line =
                    full.pixels.begin() + (static_cast<ptrdiff_t>(top + y) * full.width + left) * 4;
                out.pixels.insert(out.pixels.end(), line, line + lineBytes);
            }
            return out;
        }

        std::string ClipSettingsPath() {
            return ReplayDirectory() + "/clip_settings.json";
        }

        float Aspect(const ClipOptions& options) {
            return static_cast<float>(options.Width()) / static_cast<float>(options.Height());
        }
    }

    double Studio::ClipStart() const {
        return std::max(0.0, replayUi.inMs);
    }

    double Studio::ClipEnd() const {
        return replayUi.outMs >= 0 ? replayUi.outMs : replayCtl.DurationMs();
    }

    // The whole replay is the same as no choice at all.
    void Studio::SetClip(double startMs, double endMs) {
        const double duration = replayCtl.DurationMs();
        replayUi.inMs = startMs <= 0 ? -1 : startMs;
        replayUi.outMs = endMs >= duration ? -1 : endMs;
        watchUi.clip = true;
        timelineDirty = true;
    }

    bool Studio::HasClip() const {
        return watchUi.clip || replayUi.inMs >= 0 || replayUi.outMs >= 0;
    }

    void Studio::AddClip() {
        constexpr double length = 10'000;
        const double duration = replayCtl.DurationMs();
        const double start = std::max(0.0, std::min(replayCtl.TimeMs(), duration - length));
        SetClip(start, start + length);
    }

    void Studio::RemoveClip() {
        SetClip(0, replayCtl.DurationMs());
        watchUi.clip = false;
    }

    View Studio::CurrentView() const {
        if (replayCtl.cameraMode == CameraMode::Keyframes)
            return View::Film;
        if (replayCtl.cameraMode == CameraMode::Free)
            return View::Free;
        return replayUi.behind ? View::Behind : View::Player;
    }

    void Studio::SetView(View view) {
        if (view == View::Film && timeline.camera.empty())
            view = View::Player;
        if (view == View::Free && CurrentView() == View::Behind) {
            const glm::vec3 eye = camera.EyePosition();
            camera.x = eye.x;
            camera.y = eye.y;
            camera.z = eye.z;
        }
        replayUi.behind = view == View::Behind;
        replayCtl.cameraMode = view == View::Film   ? CameraMode::Keyframes
                               : view == View::Free ? CameraMode::Free
                                                    : CameraMode::Follow;
        camera.mode = Perspective();
    }

    bool Studio::PressedBack() {
        if (inputManager.Pressed(Action::Pause))
            return true;
        // While a finger points, keys arrive as text.
        if (!Touching() || !input.TextMode() || exportUi.open || editorUi.typing)
            return false;
        return std::ranges::any_of(inputManager.TakeTyped(), [](const auto& typed) {
            return !typed.character && typed.key == Key::Escape;
        });
    }

    void Studio::StartFlying() {
        if (editorUi.open && !editorUi.cleanPreview)
            EditorFullScreen();
        SetView(View::Free);
        replayUi.startFlying = true;
        SetStatus("The pause button brings the controls back");
    }

    ui::TouchFit Studio::TouchRoom(int scale) const {
        const auto edges = input.SafeInsets();
        const float size = static_cast<float>(std::max(1, scale));
        return {Touching(), edges.left / size, edges.top / size, edges.right / size, edges.bottom / size};
    }

    void Studio::ShowControls(TimePoint now) {
        replayUi.menuOpen = true;
        watchUi.usedAt = now;
    }

    void Studio::OpenWatch() {
        ReleaseCameraInput();
        const auto now = Clock::now();
        editorUi.open = false;
        watchUi.drag = WatchUi::Drag::Idle;
        watchUi.speeds = watchUi.views = false;
        watchUi.previewEndMs = -1;
        ShowControls(now);
        replayUi.openedAt = now;
        replayUi.leftDown = true;
        replayUi.signature.clear();
        if (hud)
            hud->Overlay().ClearOverlay();
    }

    void Studio::OpenEditor() {
        ReleaseCameraInput();
        CloseClip();
        replayCtl.SetPaused(true);
        SetView(timeline.camera.empty() ? View::Free : View::Film);
        editorUi.open = true;
        editorUi.leftDown = true;
        editorUi.openedAt = Clock::now();
        editorUi.signature.clear();
        if (hud)
            hud->Overlay().ClearOverlay();
    }

    void Studio::OpenClip() {
        if (!HasClip() || ClipEnd() - ClipStart() < 1)
            return;
        if (!clipUi.loaded) {
            clipUi.loaded = true;
            std::string text;
            if (file::Read(ClipSettingsPath(), text))
                clipUi.options = ClipOptions::FromJson(text);
        }
        ReleaseCameraInput();
        replayCtl.SetPaused(true);
        watchUi.speeds = watchUi.views = false;
        watchUi.previewEndMs = -1;
        clipUi.open = true;
        clipUi.status.clear();
        clipUi.picture.clear();
        clipUi.capture = std::make_shared<ClipPicture>();
        if (renderer)
            renderer->RequestWorldCapture([capture = clipUi.capture](uint32_t w, uint32_t h, uint32_t pitch,
                                                                     const uint8_t* bgra, bool flip) {
                if (!w || !h || !bgra)
                    return;
                Texture frame = Shrink(w, h, pitch, bgra, flip);
                std::lock_guard lock(capture->mutex);
                capture->frame = std::move(frame);
            });
    }

    void Studio::CloseClip() {
        clipUi.open = false;
        clipUi.capture.reset();
        clipUi.picture.clear();
    }

    void Studio::SaveClip() {
        std::error_code ec;
        std::filesystem::create_directories(ReplayDirectory(), ec);
        if (std::ofstream out(ClipSettingsPath(), std::ios::binary | std::ios::trunc); out)
            out << clipUi.options.ToJson();
        LoadExportConfig();
        if (!exportUi.catQueried) {
            exportUi.catQueried = true;
            exportUi.cat = ffmpeg::QueryPreferred();
        }
        ExportRequest request;
        request.cfg = clipUi.options.Export(exportUi.cfg);
        request.keepsView = CurrentView() != View::Film;
        UsePlayableCodec(request.cfg);
        exportUi.status.clear();
        if (ExportStart(request))
            CloseClip();
        else
            clipUi.status = exportUi.status;
    }

    bool Studio::ClipHit(const std::string& id) {
        ClipOptions& options = clipUi.options;
        if (const int shape = ui::studio::ChosenOf(id, ui::watch::kClipShape); shape >= 0) {
            options.shape = static_cast<ClipOptions::Shape>(shape);
            clipUi.picture.clear();
        } else if (const int quality = ui::studio::ChosenOf(id, ui::watch::kClipQuality); quality >= 0) {
            options.quality = static_cast<ClipOptions::Quality>(quality);
        } else if (const int rate = ui::studio::ChosenOf(id, ui::watch::kClipRate); rate >= 0) {
            options.rate = rate;
        } else if (id == ui::watch::kClipSound) {
            options.sound = !options.sound;
        } else if (id == ui::watch::kClipHud) {
            options.hud = !options.hud;
        } else if (id == ui::watch::kClipCancel) {
            CloseClip();
        } else if (id == ui::watch::kClipSave) {
            SaveClip();
        } else if (id == ui::watch::kClipPlay) {
            CloseClip();
            watchUi.previewEndMs = ClipEnd();
            replayCtl.Seek(ClipStart());
            replayCtl.SetPaused(false);
        } else {
            return false;
        }
        return true;
    }

    void Studio::DrawClip(ui::Hud& h, ui::SceneDoc& doc, int guiW, int guiH) {
        const ClipOptions& options = clipUi.options;
        if (clipUi.picture.empty() && clipUi.capture) {
            std::lock_guard lock(clipUi.capture->mutex);
            if (!clipUi.capture->frame.pixels.empty())
                clipUi.picture = h.Overlay().AddGalleryImage(Crop(clipUi.capture->frame, Aspect(options)));
        }
        ui::ClipModel model;
        model.touch = Touching();
        model.shape = static_cast<int>(options.shape);
        model.quality = static_cast<int>(options.quality);
        model.rate = options.rate;
        model.sound = options.sound;
        model.hud = options.hud;
        model.lengthMs = ClipEnd() - ClipStart();
        model.megabytes = options.Megabytes(model.lengthMs / 1000.0);
        model.picture = clipUi.picture;
        model.pictureAspect = Aspect(options);
        model.status = clipUi.status;
        ui::BuildClip(doc, model, guiW, guiH);
    }

    void Studio::SetPlaySpeed(int index) {
        replayUi.speedIdx = std::clamp(index, 0, kSpeedStepCount - 1);
        replayCtl.SetSpeed(replayUi.baseSpeed = kSpeedSteps[replayUi.speedIdx]);
    }

    void Studio::AddWatchMarker() {
        replayCtl.AddPlaybackMarker("Marker " + std::to_string(replayCtl.Markers().size() + 1),
                                    static_cast<uint32_t>(replayCtl.TimeMs()));
        replayUi.dirty = true;
        SetStatus("Marker added at " + ui::FormatReplayTime(replayCtl.TimeMs()));
    }

    // False once the replay was left.
    bool Studio::WatchKeys(ui::Hud& h, TimePoint now) {
        const auto pressed = [&](int code) {
            const bool down = input.IsKeyDown(code);
            const bool before = std::exchange(replayUi.keyPrev[code & 255], down);
            const bool edge = down && !before;
            if (edge)
                ShowControls(now);
            return edge;
        };
        const bool looking = replayUi.cameraActive;
        const bool space = pressed(Key::Space), left = pressed(Key::Left), right = pressed(Key::Right);
        const bool back = pressed('J') || (left && !looking), on = pressed('L') || (right && !looking);
        const bool start = pressed('I'), end = pressed('O'), slower = pressed(Key::Comma),
                   faster = pressed(Key::Period);
        const bool views[] = {pressed('1'), pressed('2'), pressed('3'), pressed('4')};
        const bool nextView = pressed('C'), hudKey = pressed('H'), marker = pressed('M'), edit = pressed('E'),
                   grab = pressed(Key::Tab);
        if (PressedBack()) {
            if (clipUi.open)
                CloseClip();
            else if (watchUi.speeds || watchUi.views)
                watchUi.speeds = watchUi.views = false;
            else if (replayUi.grab || replayUi.startFlying) {
                replayUi.grab = replayUi.startFlying = false;
                ShowControls(now);
            } else if (!replayUi.menuOpen)
                ShowControls(now);
            else {
                ExitPlayback(h);
                return false;
            }
        }
        if (clipUi.open)
            return true;
        if (space && !looking)
            TogglePlayback();
        const double jump = input.IsKeyDown(Key::Shift) ? kFineJumpMs : kJumpMs;
        if (back)
            replayCtl.Seek(replayCtl.TimeMs() - jump);
        if (on)
            replayCtl.Seek(replayCtl.TimeMs() + jump);
        if (start)
            SetClip(std::min(replayCtl.TimeMs(), ClipEnd() - kShortestClipMs), ClipEnd());
        if (end)
            SetClip(ClipStart(), std::max(replayCtl.TimeMs(), ClipStart() + kShortestClipMs));
        if (slower || faster)
            SetPlaySpeed(replayUi.speedIdx + (faster ? 1 : -1));
        const int viewCount = timeline.camera.empty() ? 3 : 4;
        for (int i = 0; i < viewCount; ++i)
            if (views[i])
                SetView(static_cast<View>(i));
        if (nextView)
            SetView(static_cast<View>((static_cast<int>(CurrentView()) + 1) % viewCount));
        if (hudKey)
            watchUi.hideHud = !watchUi.hideHud;
        if (marker)
            AddWatchMarker();
        if (grab)
            replayUi.grab = !replayUi.grab;
        if (edit)
            OpenEditor();
        return true;
    }

    // False once the replay was left.
    bool Studio::WatchHit(ui::Hud& h, const std::string& id) {
        const bool speeds = std::exchange(watchUi.speeds, false), views = std::exchange(watchUi.views, false);
        if (id == ui::watch::kBack) {
            ExitPlayback(h);
            return false;
        }
        if (id == ui::watch::kEdit)
            OpenEditor();
        else if (id == ui::watch::kPlay)
            TogglePlayback();
        else if (id == ui::watch::kRewind)
            replayCtl.Seek(replayCtl.TimeMs() - kJumpMs);
        else if (id == ui::watch::kForward)
            replayCtl.Seek(replayCtl.TimeMs() + kJumpMs);
        else if (id == ui::watch::kSpeed)
            watchUi.speeds = !speeds;
        else if (id == ui::watch::kViews)
            watchUi.views = !views;
        else if (id == ui::watch::kHud)
            watchUi.hideHud = !watchUi.hideHud;
        else if (id == ui::watch::kAdd)
            AddClip();
        else if (id == ui::watch::kRemove)
            RemoveClip();
        else if (id == ui::watch::kSave)
            OpenClip();
        else if (id == ui::watch::kFolder) {
            if (exportUi.published)
                host.ShowMedia(exportUi.lastOutput);
            else
                ExportOpenFolder();
        } else if (const int view = ui::studio::ChosenOf(id, ui::watch::kView); view >= 0) {
            SetView(static_cast<View>(view));
            if (Touching() && CurrentView() == View::Free)
                StartFlying();
        } else if (const int speed = ui::studio::ChosenOf(id, ui::watch::kSpeedChoice); speed >= 0)
            SetPlaySpeed(speed);
        return true;
    }

    void Studio::WatchDrag(double pointedMs, TimePoint now, bool down) {
        using Drag = WatchUi::Drag;
        if (watchUi.drag == Drag::Start)
            SetClip(std::min(pointedMs, ClipEnd() - kShortestClipMs), ClipEnd());
        else if (watchUi.drag == Drag::End)
            SetClip(ClipStart(), std::max(pointedMs, ClipStart() + kShortestClipMs));
        const double wanted = watchUi.drag == Drag::Start ? ClipStart()
                              : watchUi.drag == Drag::End ? ClipEnd()
                                                          : pointedMs;
        replayUi.scrubMs = wanted;
        const bool moved = std::fabs(wanted - replayUi.lastScrubSeekMs) > kSeekDragMinMs;
        if (!down || (moved && now - replayUi.lastScrubAt > kSeekDragMinInterval)) {
            replayCtl.Seek(wanted);
            replayUi.lastScrubSeekMs = wanted;
            replayUi.lastScrubAt = now;
        }
        if (!down) {
            watchUi.drag = Drag::Idle;
            replayUi.lastScrubSeekMs = -1e9;
        }
    }

    ui::WatchModel Studio::DescribeWatch(const std::string& hover, int scale) const {
        ui::WatchModel model;
        model.touch = TouchRoom(scale);
        model.shown = replayUi.menuOpen;
        model.paused = replayCtl.Paused();
        model.ended = replayCtl.AtEnd();
        model.seeking = replayCtl.CatchingUp();
        model.hud = !watchUi.hideHud;
        model.film = !timeline.camera.empty();
        model.speeds = watchUi.speeds;
        model.views = watchUi.views;
        model.clip = HasClip();
        model.folder = replayUi.statusOpensFolder;
        model.gallery = exportUi.published;
        model.view = CurrentView();
        model.durationMs = replayCtl.DurationMs();
        model.timeMs = watchUi.drag != WatchUi::Drag::Idle ? replayUi.scrubMs : replayCtl.SeekTargetMs();
        model.startMs = ClipStart();
        model.endMs = ClipEnd();
        model.speed = replayUi.baseSpeed;
        model.speedSteps = kSpeedSteps;
        model.title = replayCtl.Meta().name;
        model.date = DateLabel(replayCtl.Meta().createdUnix);
        model.status = replayUi.status;
        model.hover = hover;
        for (const Marker& marker : replayCtl.Markers())
            model.marks.push_back({static_cast<double>(marker.timeMs), marker.name});
        return model;
    }

    bool Studio::UpdateWatch(ui::Hud& h, int fbW, int fbH) {
        constexpr auto shownFor = std::chrono::seconds(3);
        constexpr auto tapTime = std::chrono::milliseconds(600);
        const auto now = Clock::now();
        const auto [scale, guiW, guiH] = ui::OverlayViewport(h, fbW, fbH);
        const float mx = input.MouseX() / static_cast<float>(scale),
                    my = input.MouseY() / static_cast<float>(scale);
        const bool down = input.IsMouseDown(Mouse::Left);
        const bool wasShown = replayUi.menuOpen;
        if (!WatchKeys(h, now) || editorUi.open)
            return true;

        if (watchUi.previewEndMs >= 0) {
            if (down || clipUi.open || replayCtl.Paused())
                watchUi.previewEndMs = -1;
            else if (!replayCtl.SeekPending() &&
                     (replayCtl.TimeMs() >= watchUi.previewEndMs || replayCtl.AtEnd()))
                OpenClip();
        }
        const bool touch = Touching(), flying = touch && (replayUi.grab || replayUi.startFlying);
        if (!flying && (mx != watchUi.mouseX || my != watchUi.mouseY || (down && !replayUi.leftDown))) {
            if (touch && !wasShown) {
                watchUi.revealing = true;
                watchUi.revealedAt = now;
            }
            ShowControls(now);
        }
        watchUi.mouseX = mx;
        watchUi.mouseY = my;
        const bool busy = replayCtl.Paused() || replayCtl.AtEnd() || clipUi.open || watchUi.speeds ||
                          watchUi.views || watchUi.onPanel || watchUi.drag != WatchUi::Drag::Idle;
        if (flying || (!busy && now - watchUi.usedAt > shownFor))
            replayUi.menuOpen = false;
        else if (busy)
            replayUi.menuOpen = true;
        if (!replayUi.status.empty() && now > replayUi.statusUntil)
            SetStatus({});

        const std::string hover = h.Overlay().OverlayHover();
        // The pointer stays where a finger was, but nothing is under it any more.
        const bool points = !touch || down;
        ui::WatchModel model = DescribeWatch(points ? hover : std::string(), scale);
        const ui::WatchLayout layout = ui::LayoutWatch(model, guiW, guiH);
        model.pointedMs = layout.TimeAt(mx, model.durationMs);
        ui::SceneDoc doc;
        ui::BuildWatch(doc, model, guiW, guiH);
        if (clipUi.open)
            DrawClip(h, doc, guiW, guiH);
        if (std::string shown = ui::DumpScene(doc);
            shown != replayUi.signature || !h.Overlay().HasOverlay()) {
            replayUi.signature = std::move(shown);
            std::string error;
            if (!h.Overlay().SetOverlay(std::move(doc), error))
                Log("ui", "replay controls: {}", error);
        }
        h.Overlay().MouseMove(mx, my);
        h.UpdateOverlay(fbW, fbH, options.guiScale);

        watchUi.onPanel = points && replayUi.menuOpen && (layout.Holds(mx, my) || !hover.empty());
        const bool ready = now - replayUi.openedAt > kClickGrace;
        if (!clipUi.open && wasShown && down && !replayUi.leftDown && ready) {
            using Drag = WatchUi::Drag;
            watchUi.drag = hover == ui::watch::kTrack   ? Drag::Seek
                           : hover == ui::watch::kStart ? Drag::Start
                           : hover == ui::watch::kEnd   ? Drag::End
                                                        : Drag::Idle;
        }
        if (watchUi.drag != WatchUi::Drag::Idle) {
            WatchDrag(model.pointedMs, now, down);
        } else if (!down && replayUi.leftDown && ready) {
            const bool revealed =
                std::exchange(watchUi.revealing, false) && now - watchUi.revealedAt < tapTime;
            if (revealed) {
                // This tap only brought the controls back.
            } else if (clipUi.open)
                ClipHit(hover);
            else if (touch && hover.empty() && CurrentView() == View::Free && !layout.Holds(mx, my))
                StartFlying();
            else if (!WatchHit(h, hover))
                return true;
        }
        replayUi.leftDown = down;
        return true;
    }
}
