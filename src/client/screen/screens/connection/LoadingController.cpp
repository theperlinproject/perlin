#include "client/screen/screens/connection/LoadingController.hpp"

#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/ui/GuiViewport.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace perlin::screen {
    LoadingController::LoadingController(Deps d)
        : loading(d.loading), titleScreen(d.titleScreen), screens(d.screens), input(d.input),
          options(d.options), chat(d.chat), panorama(d.panorama), ports(d.ports) {}

    namespace {
        // A world whose terrain is all drawn by then is shown, even without the place of the player.
        constexpr std::chrono::seconds kSettledAfter{8};
        // Then the world is shown, and the last blocks of the server appear in it.
        constexpr std::chrono::seconds kLongestBlockBuild{20};

        std::string LoadingTr(const char* key, const char* fallback,
                              const std::vector<std::string>& args = {}) {
            std::string s = args.empty() ? i18n::Tr(key) : i18n::Tr(key, args);
            if (s == key || s.empty()) {
                s = fallback;
                for (size_t i = 0; i < args.size(); i++) {
                    const std::string token = "%" + std::to_string(i + 1);
                    for (size_t at = s.find(token); at != std::string::npos; at = s.find(token, at))
                        s.replace(at, token.size(), args[i]);
                }
            }
            return s;
        }

        struct ConnectingLine {
            const char* key;
            const char* fallback;

            std::string Text() const {
                return LoadingTr(key, fallback);
            }
        };

        struct ConnectingLines {
            ConnectingLine title, starting, locating, joining;
        };

        constexpr ConnectingLine external{"progressScreen.title.connectingExternal",
                                          "Connecting to external server"};
        constexpr ConnectingLine connecting{"connect.connecting", "Connecting to the server..."};
        constexpr ConnectingLine loggingIn{"connect.authorizing", "Logging in..."};
        constexpr ConnectingLine locating{"progressScreen.message.locating", "Locating server"};
        constexpr ConnectingLine joining{"perlin.loading.joining", "Joining the world"};

        constexpr ConnectingLines offlineLines{external, connecting, locating, connecting};
        constexpr ConnectingLines onlineLines{external, loggingIn, loggingIn, connecting};
        constexpr ConnectingLines singleplayerLines{
            {"perlin.loading.singleplayer", "Loading world"}, joining, joining, joining};
    }

    bool LoadingController::PollLeaseJoin(ui::Hud& hud) {
        if (ports.TakeLeaseJoinFailed()) {
            hud.Overlay().ClearOverlay();
            screens.Close(loading);
            loading.textMode = loading.leftDown = false;
            loading.signature.clear();
            titleScreen.active = true;
            return true;
        }
        ports.PollLeaseJoin();
        return false;
    }

    void LoadingController::ComposePackProgressText(ui::LoadingScreenText& t,
                                                    const PackDownloader::Progress& progress, TimePoint now) {
        const auto tr = [](const char* key, const char* fallback, const std::vector<std::string>& args = {}) {
            return LoadingTr(key, fallback, args);
        };
        if (progress.total > 0 && progress.done < progress.total) {
            const int pct = progress.bytesTotal > 0
                                ? static_cast<int>(100.0 * static_cast<double>(progress.bytes) /
                                                   static_cast<double>(progress.bytesTotal))
                                : 0;
            t.message = tr("progressScreen.title.downloading", "Downloading packs %1",
                           {std::to_string(progress.done + 1) + "/" + std::to_string(progress.total)});
            t.progress = progress.bytesTotal > 0
                             ? static_cast<float>(progress.bytes) / static_cast<float>(progress.bytesTotal)
                             : static_cast<float>(progress.done) / static_cast<float>(progress.total);
            if (!rateInit) {
                rateInit = true;
                sampleAt = now;
            }
            if (progress.bytes < rateBytes) {
                rateBytes = progress.bytes;
                sampleAt = now;
                rate = 0.0;
            }
            if (const double dt = std::chrono::duration<double>(now - sampleAt).count(); dt >= 2.0) {
                rate = static_cast<double>(progress.bytes - rateBytes) / dt;
                rateBytes = progress.bytes;
                sampleAt = now;
            }
            const auto mb = [](uint64_t b) {
                char s[32];
                std::snprintf(s, sizeof(s), "%.1f", static_cast<double>(b) / (1024.0 * 1024.0));
                return std::string(s);
            };
            t.detail =
                std::to_string(pct) + "%  -  " + mb(progress.bytes) + " / " + mb(progress.bytesTotal) + " MB";
            if (rate > 0.0)
                t.detail += "  -  " + std::to_string(static_cast<int>(rate / 1024.0)) + " KB/s";
        } else {
            t.message = tr("progressScreen.title.applyingPacks", "Loading resource packs");
        }
    }

    bool LoadingController::EvaluateWorldLoad(ui::LoadingScreenText& t, TimePoint now) {
        const auto tr = [](const char* key, const char* fallback, const std::vector<std::string>& args = {}) {
            return LoadingTr(key, fallback, args);
        };
        GameSession* session = ports.Session();
        LevelRenderer* levelRenderer = ports.Level();
        if (!loading.startAt.time_since_epoch().count())
            loading.startAt = now;
        const int chunks = session->Loading().ChunksReceived();
        if (chunks < loading.chunkBase)
            loading.chunkBase = 0;
        const int freshChunks = chunks - loading.chunkBase;

        if (levelRenderer)
            levelRenderer->SetFastBuild(true);
        const bool assets =
            levelRenderer && levelRenderer->Blocks().Complete() && levelRenderer->TexturesLoaded() &&
            !levelRenderer->AssetsBusy() &&
            (levelRenderer->ServerBlocksSettled() || now - loading.startAt > kLongestBlockBuild);
        const bool waitsForTerrain = session->Rules().waitsForSpawnTerrain;
        const auto waited = now - loading.startAt;
        // Old recordings lack the terrain that the client had in its cache, which can be that around the
        // player. Nothing sends it again.
        const bool placed =
            session->Loading().Initialized() || (session->Observers().replayMode && waited > kSettledAfter);
        if (waitsForTerrain ? assets && placed && freshChunks > 0 && SpawnTerrainReady(*session, waited, now)
                            : session::JavaWorldReady(assets, placed, session->Movement().Pose().known)) {
            loading.done = true;
            return false;
        }
        if (!assets) {
            t.message = tr("perlin.loading.textures", "Loading block textures");
            if (levelRenderer) {
                const LevelRenderer::LoadStatus status = levelRenderer->AssetStatus();
                if (!status.message.empty())
                    t.message = status.message;
                t.detail = status.detail;
                t.progress = status.progress;
            }
        } else if (!placed || !waitsForTerrain || freshChunks == 0) {
            t.message = tr("perlin.loading.world", "Waiting for the world");
            if (waited > std::chrono::seconds(20)) {
                const auto elapsed = std::to_string(
                    static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(waited).count()));
                if (freshChunks == 0)
                    t.detail = tr("perlin.loading.worldSlow",
                                  "The server has not sent any terrain yet (%1 s)", {elapsed});
                else
                    t.detail = "Waiting for spawn terrain (" + elapsed + " s; " +
                               std::to_string(freshChunks) + " columns received)";
            }
        } else {
            t.message = tr("progressScreen.message.building", "Building terrain");
            const size_t meshes = levelRenderer->MeshedChunks();
            const size_t meshed = meshes - std::min(meshes, levelRenderer->MeshesInFlight());
            const float fraction = std::min(1.0f, static_cast<float>(std::min<size_t>(meshed, 49)) / 49.0f);
            t.progress = std::min(0.98f, fraction);
        }
        return true;
    }

    bool LoadingController::SpawnTerrainReady(GameSession& session, Clock::duration waited, TimePoint now) {
        const LevelRenderer& level = *ports.Level();
        const auto pose = session.Movement().Pose();
        const bool uploaded =
            pose.known && session::TerrainFootprintReady(pose.x, pose.z, 0.5, [&](int x, int z) {
                return level.HasUploadedChunk(session.NetLevel(), ChunkPos{x, z});
            });
        const bool shown = uploaded && (ports.InSingleplayer() ||
                                        loading.transition.MayShow(session.NetLevel().HasBlocks(), now));
        const bool settled =
            level.PendingMeshes() == 0 && level.MeshesInFlight() == 0 && waited > kSettledAfter;
        if (!shown && !settled)
            return false;
        Log("startup", "Bedrock world ready after {} ms (spawn terrain uploaded: {})",
            std::chrono::duration_cast<std::chrono::milliseconds>(now - LoadStartedAt()).count(), uploaded);
        return true;
    }

    LoadingController::TimePoint LoadingController::LoadStartedAt() const {
        if (loading.transition.Active())
            return loading.transition.StartedAt();
        return loading.IsOpen() ? loading.openedAt : loading.startAt;
    }

    void LoadingController::WorldChanged(TimePoint now) {
        const GameSession& session = *ports.Session();
        // Loading stops the clock of a replay, and with it the packets the loading waits for.
        if (session.Observers().replayMode)
            return;
        ports.CloseGameplayScreens();
        // Only a world the player was looking at leaves a picture to keep.
        if (loading.done && session.Rules().keepsPictureBetweenWorlds)
            loading.transition.Begin(now);
        loading.done = false;
        loading.startAt = {};
        loading.chunkBase = session.Loading().ChunksReceived();
    }

    void LoadingController::Hide(ui::Hud& hud) {
        loading.transition.End();
        if (LevelRenderer* levelRenderer = ports.Level())
            levelRenderer->SetFastBuild(false);
        if (loading.IsOpen()) {
            hud.Overlay().ClearOverlay();
            screens.Close(loading);
            loading.signature.clear();
            loading.startAt = {};
        }
        if (loading.textMode) {
            loading.textMode = false;
            if (!chat.IsOpen())
                input.SetTextMode(false);
        }
        loading.leftDown = false;
    }

    bool LoadingController::Present(ui::Hud& hud, int fbW, int fbH, ui::LoadingScreenText& t, TimePoint now,
                                    bool preview) {
        const auto tr = [](const char* key, const char* fallback, const std::vector<std::string>& args = {}) {
            return LoadingTr(key, fallback, args);
        };
        t.cancel = tr("gui.cancel", "Cancel");
        if (t.progress >= 0.0f && t.detail.empty())
            t.detail = std::to_string(static_cast<int>(std::clamp(t.progress, 0.0f, 1.0f) * 100.0f)) + "%";
        if (!loading.IsOpen()) {
            ports.CloseGameplayScreens();
            loading.openedAt = now;
            loading.cancelArmed = false;
            loading.leftDown = false;
            screens.Open(loading);
        }
        if (!input.TextMode())
            input.SetTextMode(true);
        loading.textMode = true;
        const auto [scale, guiW, guiH] = ui::OverlayViewport(hud, fbW, fbH);
        const bool modHidden = ports.ModHidesLoading();
        loading.modHidden = modHidden;
        t.panorama = !modHidden && panorama.Draw(fbW, fbH, true);
        const std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "|" + t.title +
                                      "|" + t.message + "|" + t.detail + "|" + t.cancel +
                                      (t.panorama ? "|p" : "|d");

        if (modHidden) {
            if (hud.Overlay().HasOverlay())
                hud.Overlay().ClearOverlay();
            loading.signature.clear();
        } else if (signature != loading.signature || !hud.Overlay().HasOverlay()) {
            loading.signature = signature;
            std::string error;
            hud.Overlay().SetOverlay(ui::BuildLoadingScreen(t, guiW, guiH), error);
        }
        const glm::vec2 pointer = screen::PointerOrPreview(input);
        float mx = pointer.x, my = pointer.y;
        hud.Overlay().MouseMove(mx / static_cast<float>(scale), my / static_cast<float>(scale));
        hud.UpdateOverlay(fbW, fbH, options.guiScale);

        const bool down = input.MenuPrimaryDown();
        // Ignore a click carried over from Join. A fresh press on Cancel
        // can be released immediately, even during the first 300 ms.
        const bool overCancel =
            !preview && !modHidden && hud.Overlay().OverlayHover() == ui::kLoadingCancelId;
        if (!loading.cancelArmed)
            loading.cancelArmed = !down;
        else if (!down && loading.leftDown && overCancel) {
            Log("ui", "loading screen: cancel");
            ports.LeaveToServerList(hud);
            return true;
        }
        loading.leftDown = loading.cancelArmed && down && overCancel;
        return true;
    }

    bool LoadingController::Update(ui::Hud& hud, int fbW, int fbH) {
        if (PollLeaseJoin(hud))
            return false;
        if (titleScreen.active || titleScreen.IsOpen())
            return false;
        const auto now = Clock::now();
        const bool preview = PERLIN_ENV("PERLIN_PREVIEW_LOADING") != nullptr;
        const auto tr = [](const char* key, const char* fallback, const std::vector<std::string>& args = {}) {
            return LoadingTr(key, fallback, args);
        };
        ui::LoadingScreenText t;
        const bool singleplayer = ports.InSingleplayer();
        const ConnectingLines& lines = singleplayer            ? singleplayerLines
                                       : ports.OnlineThisRun() ? onlineLines
                                                               : offlineLines;
        t.title = lines.title.Text();
        if (!ports.ReplayPlaying() && !singleplayer)
            t.warning = "Perlin is not yet stable, and may get you kicked/banned by server anticheats, due "
                        "to movement and other inaccuracies";
        bool show = false;
        GameSession* session = ports.Session();
        const bool sessionReady = ports.SessionReady();
        const bool transferring = session && session->Connection().transferring;
        if (preview) {
            show = true;
            t.message = tr("progressScreen.title.downloading", "Downloading packs %1", {"3/25"});
            t.progress = 0.4f;
            t.detail = "40%  -  8.7 / 21.7 MB  -  262 KB/s";
        } else if (PERLIN_ENV("PERLIN_PREVIEW") && !session) {
            show = false;
        } else if (!session || (!sessionReady && !session->Connection().Failed()) || transferring) {
            show = true;
            if (session && session->Rules().waitsForSpawnTerrain) {
                if (LevelRenderer* levelRenderer = ports.Level())
                    levelRenderer->SetFastBuild(true);
            }
            if (transferring)
                loading.done = false;
            // A new connection has its own loading steps to show.
            loading.transition.End();
            const session::ConnectionStage st =
                session ? session->Connection().stage.load() : session::ConnectionStage::Disconnected;
            const auto progress = session ? session->PackProgress() : PackDownloader::Progress{};
            const std::string hint = ports.StatusHint();
            const screen::ConnectionPorts::SingleplayerSetup setup =
                singleplayer ? ports.SingleplayerStatus() : screen::ConnectionPorts::SingleplayerSetup{};
            if (setup.starting) {
                t.message = tr("perlin.loading.preparing", "Preparing the world");
                t.detail = setup.text;
                t.progress = setup.progress;
            } else if (!hint.empty()) {
                t.message = lines.starting.Text();
                t.detail = hint;
            } else if (!session || st == session::ConnectionStage::Disconnected) {
                t.message = tr("progressScreen.message.resourceLoading", "Loading Resources");
            } else if (st == session::ConnectionStage::Connecting) {
                t.message = lines.locating.Text();
            } else if (st == session::ConnectionStage::ResourcePacks) {
                ComposePackProgressText(t, progress, now);
            } else {
                t.message = lines.joining.Text();
            }
        } else if (sessionReady && !loading.done) {
            show = EvaluateWorldLoad(t, now);
        }
        if (!show) {
            Hide(hud);
            return false;
        }
        // The renderer keeps the old world's picture up. Other screens go on working behind it.
        if (loading.transition.HoldsPicture(now))
            return false;
        return Present(hud, fbW, fbH, t, now, preview);
    }
}
