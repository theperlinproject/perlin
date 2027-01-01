#include "client/systems/multiplayer/bedrock/ReplayPackets.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/renderer/JavaBiomeNames.hpp"
#include "client/systems/replay/JavaSessionCache.hpp"
#include "client/ui/GuiViewport.hpp"
#include "util/Version.hpp"
#include "client/features/replay/PlaybackControls.hpp"
#include "client/features/replay/Studio.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/TextEdit.hpp"
#include "util/Paths.hpp"
#include "util/SimClock.hpp"
#include "network/bedrock/PlayerEyeHeight.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <utility>
#include "util/Log.hpp"

namespace perlin::replay {
    namespace fs = std::filesystem;

    namespace {
        using Clock = std::chrono::steady_clock;
    }

    Studio::Studio(Deps d)
        : options(d.options), uiAssets(d.uiAssets), serverPacks(d.serverPacks), input(d.input),
          inputManager(d.inputManager), camera(d.camera), player(d.player), chat(d.chat),
          hudTicks(d.hudTicks), entityRenderer(d.entityRenderer), sounds(d.sounds),
          levelRenderer(d.levelRenderer), renderer(d.renderer), hud(d.hud), particleLevel(d.particleLevel),
          session(d.session), retiredSessions(d.retiredSessions), sessionReady(d.sessionReady),
          connectGeneration(d.connectGeneration), replayCtl(d.controller), host(d.host) {}

    void Studio::Finalize() {
        if (exportJob.active)
            ExportFinish(true, "");
        if (replayCtl.Playing()) {
            SaveTimeline();
            if (replayUi.dirty) {
                std::string saveError;
                replayCtl.SaveMarkers(saveError);
            }
        }
    }

    void Studio::SetStatus(const std::string& text) {
        replayUi.status = text;
        replayUi.statusUntil = Clock::now() + std::chrono::seconds(3);
        replayUi.statusOpensFolder = false;
        replayUi.signature.clear();
    }

    void Studio::MakeSession() {
        const replay::Metadata& meta = replayCtl.Meta();
        const std::string& name = meta.playerName.empty() ? options.playerName : meta.playerName;
        javaBiomesNamed = false;
        if (meta.Java()) {
            auto replayed = std::make_unique<java::GameSession>(static_cast<java::Version>(meta.protocol));
            replayed->BeginReplay(name, meta.playerUuid, meta.localRuntimeId);
            if (!replayJavaPack.empty())
                replayed->javaScreens.ProvidePack(replayJavaPack);
            session = std::move(replayed);
        } else {
            auto replayed = std::make_unique<bedrock::GameSession>();
            replayed->BeginReplayMode(name, meta.localRuntimeId, meta.protocol);
            replayed->SetReplayBlobs(replayBlobs);
            replayed->SetPackDirectory(paths::DataDir() + "/server_packs");
            session = std::move(replayed);
        }
        session->Loading().SetChunkRadius(options.renderDistance);
        if (meta.Java())
            session->RequestChunkRadiusNow();
        session->Loading().maxViewDistance = std::max(32, options.renderDistance);
        sessionReady = true;
    }

    // Unpacks the terrain a recording stored next to its packets. The copy goes away with the last session
    // that reads it.
    void Studio::OpenReplayBlobs() {
        constexpr std::string_view prefix = "replay_blobs_";
        replayBlobs.reset();
        const fs::path dir = fs::path(paths::DataDir()) / "cache";
        std::error_code ec;
        fs::create_directories(dir, ec);
        // A crash leaves its copy behind. A recent one may belong to another running Perlin.
        const auto yesterday = fs::file_time_type::clock::now() - std::chrono::days(1);
        for (const auto& old : fs::directory_iterator(dir, ec))
            if (old.path().filename().string().starts_with(prefix) && old.last_write_time(ec) < yesterday)
                fs::remove(old.path(), ec);

        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        const fs::path path = dir / (std::string(prefix) + std::to_string(stamp) + ".bin");
        const auto discard = [path](BlobCache* blobs) {
            delete blobs;
            std::error_code ignored;
            fs::remove(path, ignored);
        };
        if (replayCtl.GetReader()->ExtractFile(kBlobFile, path.string()))
            replayBlobs = {new BlobCache(path.string(), BlobCache::WhenFull::Grow), discard};
        else
            fs::remove(path, ec);
    }

    // The login packet needs them, and the renderer may still be starting.
    bool Studio::PrepareJavaBiomes() {
        if (replayCtl.Meta().protocol != static_cast<int>(java::Version::Release1201))
            return true;
        if (!javaBiomesNamed)
            javaBiomesNamed = !levelRenderer || NameJavaBiomes(java::Of(*session), levelRenderer.get());
        return javaBiomesNamed;
    }

    void Studio::MountPacks() {
        const auto stored = replayCtl.StoredPacks();
        replayJavaPack.clear();
        const bool had = !serverPacks.Directories().empty();
        if (stored.empty() && !had)
            return;
        serverPacks.Clear();
        serverPacks.SetRoot(paths::DataDir() + "/server_packs_extracted");
        namespace fs = std::filesystem;
        const fs::path dir = fs::path(paths::DataDir()) / "server_packs" / "replay";
        std::error_code ec;
        fs::create_directories(dir, ec);
        size_t mounted = 0;
        for (const auto& sp : stored) {
            const std::string bytes = replayCtl.ReadArchiveFile(sp.file);
            if (bytes.empty())
                continue;
            const fs::path out = dir / replay::SafeFileName(fs::path(sp.file).filename().string());
            if (!fs::exists(out, ec) || fs::file_size(out, ec) != bytes.size()) {
                std::ofstream f(out, std::ios::binary | std::ios::trunc);
                f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                if (!f)
                    continue;
            }
            if (replayCtl.Meta().Java())
                replayJavaPack = out.string();
            else if (serverPacks.Mount(out.string(), sp.uuid, sp.key))
                mounted++;
        }
        Log("replay", "mounted {} of {} stored resource packs", mounted, stored.size());
        if (levelRenderer)
            levelRenderer->ReloadResources();
        entityRenderer.ClearCaches();
        uiAssets.ClearItemCache();
        i18n::Lang::Get().Invalidate();
        sounds.Reload();
        if (hud)
            hud->Reload();
    }

    void Studio::StartPlayback(const std::string& path) {
        std::string error;
        if (!replayCtl.Open(path, error)) {
            host.ReportOpenFailure("Could not open the replay: " + error);
            return;
        }
        FinishRecording("a replay was opened");
        chat.Clear();
        replayCtl.DetachSession();
        Log("replay", "opening {} ({} chunks, {}s)", path, replayCtl.Meta().chunks.size(),
            replayCtl.DurationMs() / 1000);
        connectGeneration++;
        particleLevel = nullptr;
        sessionReady = false;
        if (session) {
            if (!session->Connection().transferring)
                session->Disconnect();
            retiredSessions.push_back(std::move(session));
        }
        replayUi = ReplayUi{};
        ReleaseCameraInput();
        MountPacks();
        OpenReplayBlobs();
        entityRenderer.ResetReplayViews();
        SimClock::EnterVirtual();
        replayTickClock.Reset(0);
        replayActorDelta = 0.0f;
        replayWorldFromMs = 0;
        MakeSession();
        host.DeactivateTitle();
        host.ResetLoading();
        playerPerspective = camera.mode;
        exportUi.open = false;
        clipUi.open = false;
        watchUi = WatchUi{};
        editorUi = EditorUi{};
        LoadTimeline();
        editorUi.inspectorTab = timeline.camera.empty() && timeline.media.empty() ? ui::ReplayInspector::Help
                                                                                  : ui::ReplayInspector::Keys;
        SetView(ui::watch::View::Player);
        OpenWatch();
        replayCtl.Seek(0);
        replayCtl.SetPaused(false);
    }

    void Studio::ExitPlayback(ui::Hud& hud) {
        input.SetFreeCursor(false);
        input.SetTextMode(false);
        if (input.Captured())
            host.SetCursorCaptured(false);
        SaveTimeline();
        timeline = replay::Timeline{};
        camera.mode = playerPerspective;
        CloseClip();
        exportUi.open = false;
        if (replayUi.dirty) {
            std::string error;
            if (!replayCtl.SaveMarkers(error))
                Log("replay", "could not save changes: {}", error);
            replayUi.dirty = false;
        }
        replayCtl.Close();
        replayBlobs.reset();
        SimClock::ExitVirtual();
        replayUi = ReplayUi{};
        editorUi = EditorUi{};
        host.ClosePause();
        host.ReturnToReplayList(hud);
    }

    void Studio::TogglePlayback() {
        // Keep unsigned subtraction so zero-duration replays only restart at AtEnd().
        constexpr uint32_t restartWindowMs = 1;
        if (replayCtl.AtEnd() || replayCtl.TimeMs() >= replayCtl.DurationMs() - restartWindowMs) {
            replayCtl.Seek(0);
            replayCtl.SetPaused(false);
        } else {
            replayCtl.SetPaused(!replayCtl.Paused());
        }
    }

    void Studio::ReleaseCameraInput() {
        replayUi.grab = replayUi.startFlying = false;
        replayUi.cameraInput.Cancel();
        replayUi.cameraActive = replayUi.keysMove = false;
        input.SetFreeCursor(true);
        replayUi.flyVel = glm::vec3(0.0f);
        host.SetCursorCaptured(false);
    }

    void Studio::PrepareCameraInput(bool focused) {
        auto& u = replayUi;
        u.focused = focused;
        const bool fingers = Touching(), typing = exportUi.open || editorUi.typing;
        const bool left = input.IsMouseDown(Mouse::Left);
        const bool blocked = MenuOpen() || host.PauseOpen() || exportJob.active || !focused ||
                             !host.LoadingDone() || editorUi.drag != ui::ReplayDrag::Idle ||
                             editorUi.sideDrag.active || editorUi.panning ||
                             (input.TextMode() && (!fingers || typing));
        if (blocked || (left && !fingers))
            u.grab = false;
        if (blocked)
            u.startFlying = false;
        else if (u.startFlying && !left) {
            u.startFlying = false;
            u.grab = true;
        }
        // A finger points while text mode is on, and moves the sticks of the game otherwise.
        if (!host.PauseOpen() && host.LoadingDone())
            input.SetTextMode(typing || (fingers && !u.grab));
        input.TakeFocusPause();
        // Calculate the viewport from the current dimensions, not the last drawn frame.
        bool inView = !editorUi.open && !watchUi.onPanel;
        if (editorUi.open) {
            int w = 0, h = 0;
            host.FramebufferSize(w, h);
            if (w > 0 && h > 0) {
                if (editorUi.cleanPreview)
                    inView = true;
                else {
                    const int scale = ui::ReplayEditorScale(w, h, options.guiScale);
                    const auto [lay, room] = EditorPlace(w / scale, h / scale, scale);
                    inView = lay.InPreview(input.MouseX() / static_cast<float>(scale) - room.left,
                                           input.MouseY() / static_cast<float>(scale));
                }
            }
        }
        const bool wasCaptured = input.Captured();
        const bool wasRequested = u.cameraInput.requested;
        const auto decision = u.cameraInput.Update(input.IsMouseDown(Mouse::Right), left && !fingers, inView,
                                                   blocked, u.grab, wasCaptured);
        input.SetFreeCursor(u.cameraInput.FreeCursor());
        if (decision.capture != wasRequested || decision.capture != wasCaptured)
            host.SetCursorCaptured(decision.capture);
        if ((wasRequested && !decision.capture) || (blocked && editorUi.drag == ui::ReplayDrag::Idle))
            editorUi.leftDown =
                input.IsMouseDown(Mouse::Left); // Consume presses originating in another surface.
        u.cameraActive = decision.look;
        if (decision.capture && replayCtl.cameraMode != CameraMode::Free)
            SetView(ui::watch::View::Free);
        if (decision.look && u.camInit && replayCtl.cameraMode == CameraMode::Free) {
            const auto look = inputManager.Look();
            camera.Rotate(look.yaw, look.pitch);
        }
        // Space and Shift only fly with the mouse held: on their own they belong to the timeline.
        u.keysMove = decision.look || (!blocked && !input.IsKeyDown(Key::Control));
        if (!u.keysMove)
            u.flyVel = glm::vec3(0.0f);
    }

    void Studio::Pump(float dt) {
        replayActorDelta = 0.0f;
        replayActorTicks = 0;
        MarkFights();
        if (!replayCtl.Playing() || !session || !session->Observers().replayMode)
            return;
        if (replayCtl.NeedsRestart()) {
            replayCtl.ClearRestart();
            const int64_t epoch = static_cast<int64_t>(replayCtl.SeekTargetMs()) / 1000;
            bool keepWorld = host.LoadingDone() && session->NetLevel().CanRewindTo(epoch) &&
                             session->ReplayRewindWorld(epoch);
            std::unique_ptr<GameSession> previousSession = std::move(session);
            particleLevel = nullptr;
            MakeSession();
            if (keepWorld) {
                session->AdoptWorld(*previousSession);
                if (levelRenderer)
                    levelRenderer->RebindLevel(&session->NetLevel());
                replayWorldFromMs = static_cast<double>(epoch) * 1000.0;
            } else {
                replayWorldFromMs = 0;
                host.ResetLoading();
            }
            if (!previousSession->Connection().transferring)
                previousSession->Disconnect();
            retiredSessions.push_back(std::move(previousSession));
            replayTickClock.Reset(replayCtl.TimeMs());
            // New session actors must not inherit timestamps or visual state from
            // the abandoned future, even when chunk meshes can be retained.
            entityRenderer.ResetReplayViews();
            SimClock::EnterVirtual();
        }
        if (replayCtl.Meta().Java() && !PrepareJavaBiomes())
            return;
        GameSession* s = session.get();
        const double before = replayCtl.TimeMs();
        double dtMs = host.LoadingDone() ? static_cast<double>(dt) * 1000.0 : 0.0;
        if (exportJob.active)
            dtMs = host.LoadingDone() && !replayCtl.SeekPending()
                       ? std::max(0.0, exportJob.targetMs - replayCtl.TimeMs())
                       : 0.0;
        else if (!timeline.speed.empty())
            replayCtl.SetSpeed(replayUi.baseSpeed * timeline.SpeedAt(replayCtl.TimeMs()));
        const double worldFrom = replayWorldFromMs;
        const bool java = replayCtl.Meta().Java();
        const auto version = static_cast<java::Version>(replayCtl.Meta().protocol);
        const auto enterEpoch = [s, worldFrom](const replay::Record& r) {
            s->ReplayEpoch(std::max<int64_t>(r.timeMs / 1000, static_cast<int64_t>(worldFrom / 1000.0)));
        };
        replayCtl.SetClientSink([s, java, enterEpoch](const replay::Record& r) {
            if (!java && !bedrock::IsReplayClientPacket(r.id))
                return;
            // The hands of the player change blocks too.
            enterEpoch(r);
            s->InjectClientPacket(r.id, r.body);
        });
        replaySeeking = replayCtl.CatchingUp();
        replayCtl.Advance(
            dtMs,
            [s, worldFrom, java, version, enterEpoch](const replay::Record& r) {
                const bool retained = static_cast<double>(r.timeMs) < worldFrom;
                s->Observers().worldRetained = retained;
                if (java ? IsJavaWorldPacket(version, r.id) : bedrock::IsReplayWorldPacket(r.id)) {
                    if (retained)
                        return;
                    enterEpoch(r);
                }
                s->InjectIncoming(r.id, r.body);
            },
            exportJob.active ? 0.0 : (replayCtl.CatchingUp() ? 20.0 : 6.0),
            [this, s](double atMs) {
                replayTickClock.AdvanceTo(
                    atMs,
                    [](double ms) {
                        SimClock::Advance(ms);
                    },
                    [this, s] {
                        replayActorTicks++;
                        s->Entities().TickInterpolation();
                        s->TickLids();
                    });
            });
        // A seek runs through the packets in between, whose sounds would all play at once.
        if (replaySeeking)
            for (auto& sound : s->Events().TakeSounds())
                if (sound.kind == session::SoundRequest::Kind::Stop ||
                    sound.kind == session::SoundRequest::Kind::Control)
                    s->Events().PushSound(std::move(sound));
        replayActorDelta = static_cast<float>(std::clamp((replayCtl.TimeMs() - before) / 1000.0, 0.0, 0.25));

        const replay::Pose rec = replayCtl.InterpolatedPose();
        const bool follow = replayCtl.cameraMode == replay::CameraMode::Follow;
        auto& recorded = replayUi.player;
        recorded.reset();
        if (rec.known) {
            // The sounds of the player come from here.
            auto& own = s->Movement().pose;
            own.x = rec.x;
            own.y = rec.y - kPlayerEyeHeight;
            own.z = rec.z;
            own.known = true;
        }
        if (rec.known)
            recorded = CamPose{rec.x, rec.y, rec.z, rec.yaw + 90.0f, std::clamp(-rec.pitch, -89.0f, 89.0f)};
        else if (const auto pose = s->Movement().Pose(); pose.known)
            recorded = CamPose{pose.x, pose.y + kPlayerEyeHeight, pose.z, pose.yaw + 90.0f,
                               std::clamp(-pose.pitch, -89.0f, 89.0f)};
        if ((!replayUi.camInit || follow) && recorded && !replayCtl.SeekPending()) {
            camera.x = static_cast<float>(recorded->x);
            camera.y = static_cast<float>(recorded->y);
            camera.z = static_cast<float>(recorded->z);
            camera.yaw = recorded->yaw;
            camera.pitch = recorded->pitch;
            replayUi.camInit = true;
        }
        // Whoever starts to fly takes the camera out of the film.
        const bool steers = inputManager.IsDown(Action::Forward) || inputManager.IsDown(Action::Back) ||
                            inputManager.IsDown(Action::Right) || inputManager.IsDown(Action::Left);
        if (editorUi.open && steers && replayUi.keysMove && !host.PauseOpen() && !exportJob.active)
            SetView(ui::watch::View::Free);
        replayUi.throughEyes = false;
        replayUi.roll = 0.0f;
        replayUi.fovOverride = -1.0f;
        if (replayCtl.cameraMode == replay::CameraMode::Keyframes) {
            replay::CamPose kp;
            if (timeline.EvaluateCamera(replayCtl.TimeMs(), kp, recorded ? &*recorded : nullptr,
                                        replayCtl.DurationMs())) {
                replayUi.throughEyes = kp.throughEyes;
                camera.x = static_cast<float>(kp.x);
                camera.y = static_cast<float>(kp.y);
                camera.z = static_cast<float>(kp.z);
                camera.yaw = kp.yaw;
                camera.pitch = std::clamp(kp.pitch, -89.9f, 89.9f);
                replayUi.roll = kp.roll;
                replayUi.fovOverride = kp.fov;
                replayUi.camInit = true;
            }
        }
        const bool flyEnabled =
            replayCtl.cameraMode == replay::CameraMode::Free ||
            (replayCtl.cameraMode == replay::CameraMode::Keyframes && timeline.camera.empty());
        const bool looking = replayUi.cameraActive;
        if (flyEnabled && replayUi.keysMove && replayUi.camInit && !host.PauseOpen() && !exportJob.active) {
            const float wheel = looking ? inputManager.Scroll() : 0.0f;
            if (wheel != 0.0f)
                replayUi.flySpeed =
                    std::clamp(replayUi.flySpeed * std::pow(1.15, static_cast<double>(wheel)), 1.0, 200.0);
            const glm::vec3 dir = camera.Direction();
            const glm::vec3 right = glm::normalize(glm::cross(dir, glm::vec3(0, 1, 0)));
            glm::vec3 move(0.0f);
            if (inputManager.IsDown(Action::Forward))
                move += dir;
            if (inputManager.IsDown(Action::Back))
                move -= dir;
            if (inputManager.IsDown(Action::Right))
                move += right;
            if (inputManager.IsDown(Action::Left))
                move -= right;
            if (looking && inputManager.IsDown(Action::Jump))
                move.y += 1.0f;
            if (looking && inputManager.IsDown(Action::Sneak))
                move.y -= 1.0f;
            glm::vec3 wanted(0.0f);
            if (glm::length(move) > 0.001f)
                wanted =
                    glm::normalize(move) *
                    static_cast<float>(replayUi.flySpeed * (inputManager.IsDown(Action::Sprint) ? 3.0 : 1.0));
            const float k = 1.0f - std::exp(-12.0f * dt);
            replayUi.flyVel += (wanted - replayUi.flyVel) * k;
            camera.x += replayUi.flyVel.x * dt;
            camera.y += replayUi.flyVel.y * dt;
            camera.z += replayUi.flyVel.z * dt;
            if (looking && !input.TextMode()) {
                const float turn = 110.0f * dt;
                if (input.IsKeyDown(Key::Left))
                    camera.yaw -= turn;
                if (input.IsKeyDown(Key::Right))
                    camera.yaw += turn;
                if (input.IsKeyDown(Key::Up))
                    camera.pitch = std::clamp(camera.pitch + turn, -89.0f, 89.0f);
                if (input.IsKeyDown(Key::Down))
                    camera.pitch = std::clamp(camera.pitch - turn, -89.0f, 89.0f);
            }
        } else {
            replayUi.flyVel = glm::vec3(0.0f);
        }
        if (replayUi.camInit)
            player.ReplayPlace(camera.x, camera.y - kPlayerEyeHeight, camera.z);
    }

    bool Studio::UpdateScreen(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto now = Clock::now();
        if (host.PauseOpen()) {
            ReleaseCameraInput();
            host.UpdatePause(hud, live, fbW, fbH);
            if (host.PauseOpen())
                return true;
            hud.Overlay().ClearOverlay();
            replayUi.signature.clear();
            replayUi.openedAt = now;
            replayUi.leftDown = true;
            editorUi.leftDown = true;
            editorUi.openedAt = now;
            editorUi.signature.clear();
            input.SetTextMode(false);
            // The same Escape or mouse click must not also activate the editor.
            return true;
        }
        if (exportUi.open)
            return UpdateExportMenu(hud, fbW, fbH);
        if (editorUi.open)
            return UpdateEditor(hud, fbW, fbH);
        return UpdateWatch(hud, fbW, fbH);
    }

    // Kills and deaths are what people look for in a recording.
    void Studio::MarkFights() {
        constexpr auto creditedFor = std::chrono::seconds(5);
        if (!replayCtl.Recording() || !session || session->Observers().replayMode)
            return;
        auto& self = session->Player();
        if (self.struckActor != 0) {
            entity::Entity target;
            if (Clock::now() - self.struckAt > creditedFor ||
                !session->Entities().Find(self.struckActor, target)) {
                self.struckActor = 0;
            } else if (target.dying) {
                if (target.isPlayer)
                    replayCtl.AddMarker(kKillMarker);
                self.struckActor = 0;
            }
        }
        const bool dead = self.DeathPending() || (self.vitals.known && self.vitals.health <= 0);
        if (dead && !std::exchange(recordedDeath, dead))
            replayCtl.AddMarker(kDeathMarker);
        recordedDeath = dead;
    }

    void Studio::ToggleRecording(bool start) {
        if (start) {
            if (!session || session->Observers().replayMode || !session->Connection().InGame() ||
                session->Connection().transferring || replayCtl.Recording()) {
                recordingError = "A live in-game session is required, and must not already be recording";
                return;
            }
            recordingError.clear();
            lastRecordingPath.clear();
            replay::ReplayController::LiveInfo info;
            info.server = session->Connection().serverAddress;
            info.gameVersion = session->Connection().gameVersion;
            info.playerName = session->Connection().playerName;
            info.protocol = session->Connection().Protocol();
            info.java = session->gameEdition() == SessionEdition::Java;
            if (info.java)
                info.playerUuid = session->Connection().playerUuid;
            info.runtimeId = session->Movement().RuntimeId();
            const auto pose = session->Movement().Pose();
            info.pose = {pose.x, pose.y, pose.z, pose.yaw, pose.pitch, pose.known};
            for (const auto& pf : session->ServerPackFiles())
                info.packs.push_back({pf.path, pf.fileName, pf.uuid, pf.key});
            std::string error;
            if (replayCtl.StartRecording(info, kVersion, error)) {
                if (!info.java)
                    blobCopy = bedrock::Of(*session).StartRecordingBlobs(std::make_shared<BlobCache>(
                        replayCtl.RecordingBlobPath(), BlobCache::WhenFull::Grow));
                chat.AddMessage("\xC2\xA7"
                                "aReplay recording started",
                                hudTicks);
                Log("replay", "recording started");
            } else {
                recordingError = error.empty() ? "Could not start recording" : error;
                chat.AddMessage("\xC2\xA7"
                                "cCould not start the replay: " +
                                    error,
                                hudTicks);
                Log("replay", "start failed: {}", error);
            }
        } else {
            FinishRecording("you stopped it");
        }
    }

    void Studio::FinishRecording(const char* why) {
        if (!replayCtl.Recording())
            return;
        if (session && session->gameEdition() == SessionEdition::Java) {
            if (const std::string pack = java::Of(*session).javaScreens.PackPath(); !pack.empty())
                replayCtl.AddRecordingPack({pack, std::filesystem::path(pack).filename().string(), {}, {}});
        }
        if (session)
            session->StopRecordingBlobs();
        std::string error;
        const bool stopped = replayCtl.StopRecording(error, std::move(blobCopy));
        blobCopy = {};
        if (!stopped) {
            ReportLostRecording(error);
            return;
        }
        Log("replay", "saving because {}", why);
        chat.AddMessage("\xC2\xA7"
                        "aSaving the replay...",
                        hudTicks);
    }

    void Studio::ReportLostRecording(const std::string& error) {
        recordingError = error.empty() ? "Could not save recording" : error;
        Log("replay", "save failed: {}", error);
        chat.AddMessage("\xC2\xA7"
                        "cReplay could not be saved: " +
                            error,
                        hudTicks);
    }

    bool Studio::ReportSavedRecordings() {
        const auto saved = replayCtl.TakeSaved();
        for (const auto& recording : saved) {
            if (!recording.error.empty()) {
                ReportLostRecording(recording.error);
                continue;
            }
            lastRecordingPath = recording.path;
            recordingError.clear();
            const auto seconds = recording.durationMs / 1000;
            Log("replay", "saved {} ({}s)", recording.path, seconds);
            chat.AddMessage("\xC2\xA7"
                            "aReplay saved: " +
                                std::filesystem::path(recording.path).filename().string() + " (" +
                                std::to_string(seconds) + "s)",
                            hudTicks);
        }
        return !saved.empty();
    }
}
