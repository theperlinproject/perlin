#pragma once
#include "client/ui/Scrollbar.hpp"
#include "client/ui/ReplayEditorLayout.hpp"
#include "client/systems/replay/EditorHistory.hpp"
#include "client/systems/replay/EditorCameraInput.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/features/replay/ReplayHost.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/replay/ExportConfig.hpp"
#include "client/systems/replay/ExportForm.hpp"
#include "client/systems/replay/Ffmpeg.hpp"
#include "client/systems/replay/FfmpegDownload.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/ReplayTickClock.hpp"
#include "client/systems/replay/OwnedJobs.hpp"
#include "client/systems/replay/Timeline.hpp"
#include "client/systems/replay/TimelineEditor.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/Hud.hpp"

#include "perlin/abi.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace perlin::replay {
    class Studio {
    public:
        struct Deps {
            Options& options;
            ui::UiAssets& uiAssets;
            ServerPacks& serverPacks;
            Input& input;
            InputManager& inputManager;
            Camera& camera;
            LocalPlayer& player;
            ui::ChatLog& chat;
            const uint64_t& hudTicks;
            entity::EntityRenderer& entityRenderer;
            audio::SoundSystem& sounds;
            std::unique_ptr<LevelRenderer>& levelRenderer;
            std::unique_ptr<RenderContext>& renderer;
            std::unique_ptr<ui::Hud>& hud;
            const Level*& particleLevel;
            std::unique_ptr<GameSession>& session;
            std::vector<std::unique_ptr<GameSession>>& retiredSessions;
            std::atomic<bool>& sessionReady;
            std::atomic<uint64_t>& connectGeneration;
            ReplayController& controller;
            Host& host;
        };

        explicit Studio(Deps deps);
        ~Studio() = default;
        Studio(const Studio&) = delete;
        Studio& operator=(const Studio&) = delete;

        // All mutations are executed at a render-frame boundary, never inside a WASM callback.
        uint64_t SubmitAutomation(const abi::ReplayActionData& request, const std::string& owner = {});
        std::optional<abi::ReplayCommandInfo> AutomationResult(uint64_t ticket,
                                                               const std::string& owner = {}) const;
        using AutomationJobs = OwnedJobs<abi::ReplayActionData, abi::ReplayCommandInfo>;
        AutomationJobs::CancelResult CancelAutomation(const std::string& owner, uint64_t ticket) {
            return automationJobs.Cancel(owner, ticket);
        }
        std::vector<abi::ReplayCommandInfo> ListAutomation(const std::string& owner) const {
            return automationJobs.List(owner);
        }
        void DropAutomation(const std::string& owner) {
            automationJobs.Drop(owner);
        }
        abi::ReplayStateInfo AutomationState() const;
        abi::ReplayTimelineData AutomationTimeline() const;
        void PumpAutomation();
        void PublishAutomation();
        bool StartAutomationExport(const ExportConfig& cfg, bool screenshot, std::string& error);
        bool OpenAutomationReplay(const std::string& path, std::string& error);

        void ToggleRecording(bool start);
        void FinishRecording(const char* why);
        void StartPlayback(const std::string& path);
        bool ImportMedia(const std::string& path);
        const SceneSettings& Scene() const {
            return timeline.scene;
        }
        void Pump(float dt);
        void PrepareCameraInput(bool focused);
        bool UsesEditorCamera() const {
            return replayCtl.Playing() && replayCtl.cameraMode != CameraMode::Follow;
        }
        bool UpdateScreen(ui::Hud& hud, GameSession* live, int fbW, int fbH);

        bool Exporting() const {
            return exportJob.active;
        }
        bool MenuOpen() const {
            return exportUi.open || kfUi.open;
        }
        bool EditorVisible() const {
            return editorUi.open && !editorUi.cleanPreview;
        }
        int GuiScaleOption(int w, int h) const {
            return replayCtl.Playing() &&
                           (exportUi.open || (editorUi.open && !editorUi.cleanPreview && !kfUi.open)) &&
                           !exportJob.active && !host.PauseOpen() && host.LoadingDone()
                       ? ui::ReplayEditorScale(w, h)
                       : options.guiScale;
        }
        bool HidesHud() const {
            return replayCtl.Playing() && replayUi.hideHud;
        }
        bool ShowsPlayers() const {
            return replayUi.showPlayers;
        }
        bool ShowsEntities() const {
            return replayUi.showEntities;
        }
        bool ShowsNametags() const {
            return replayUi.showNametags;
        }
        bool FiltersEntities() const {
            return !replayUi.showPlayers || !replayUi.showEntities || !replayUi.showNametags;
        }
        float FovOverride() const {
            return replayUi.fovOverride;
        }
        float Roll() const {
            return replayUi.roll;
        }
        bool TimeOfDayAt(double timeMs, float& ticks) const {
            return timeline.TimeOfDayAt(timeMs, ticks);
        }
        double ActorPartialTick() const {
            return replayTickClock.Partial();
        }
        float ActorFrameDelta() const {
            return replayActorDelta;
        }
        void Finalize();

        void ExportPreFrame(std::chrono::steady_clock::time_point& frameStart, float& dt);
        void ExportPostRender();
        void ExportOverlay(ui::Hud& hud, int fbW, int fbH);
        void FramebufferSizeEffective(int& w, int& h);

    private:
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        abi::ReplayCommandInfo ExecuteAutomation(uint64_t ticket, const abi::ReplayActionData& request);
        mutable std::mutex automationMutex;
        AutomationJobs automationJobs;
        abi::ReplayStateInfo automationState;
        abi::ReplayTimelineData automationTimeline;
        abi::ReplayExportState automationExportState = abi::ReplayExportState::Idle;
        std::string lastRecordingPath, recordingError, lastExportError;

        void MakeSession();
        void MountPacks();
        void ExitPlayback(ui::Hud& hud);
        void ReleaseCameraInput();
        uint8_t EditorTracks() const;
        void SetStatus(const std::string& text);
        bool UpdateKeyframePanel(ui::Hud& hud, int fbW, int fbH);
        bool UpdateEditor(ui::Hud& hud, int fbW, int fbH);
        void ExportCloseMenu(ui::Hud& hud, TimePoint now);
        void ExportPollDownload();
        bool ExportTyped(ui::Hud& hud, TimePoint now);
        void ExportOpenFolder();
        bool ExportClick(ui::Hud& hud, const std::string& hover, const ExportDerived& derived, TimePoint now);
        struct EditorFrame;
        bool EditorKeyEdge(int code);
        void EditorSeek(const EditorFrame& f, double ms, bool force);
        void EditorTogglePlay();
        void EditorGoToView(const CamKey& key);
        void AdoptCameraKey(const CamKey& key);
        void EditorOpenOptions(const EditorFrame& f);
        void EditorAddCameraKey();
        void EditorAddMarker(double tMs, bool announce);
        bool EditorShortcuts(const EditorFrame& f);
        void EditorFillModel(EditorFrame& f);
        void EditorSyncPointer(EditorFrame& f);
        void EditorWheel(const EditorFrame& f);
        bool EditorPress(const EditorFrame& f, const std::string& id);
        bool EditorMenuHit(const EditorFrame& f, const std::string& id);
        bool EditorTransportHit(const EditorFrame& f, const std::string& id);
        bool EditorTimelineHit(const EditorFrame& f, const std::string& id);
        void EditorSideAction(const EditorFrame& f, const std::string& id);
        void EditorDrag(const EditorFrame& f);
        void EditorFinishDrag();
        Timeline EditorState() const;
        void EditorRecord(Timeline before);
        void EditorRestore(Timeline state);
        void EditorUndo(bool redo);
        bool SaveEditorProject();
        void EditorSetRange(bool in, double time, double duration);
        double EditorSnap(const EditorFrame& f, double time) const;
        void EditorTrimStart(MediaClip& clip, const MediaClip& original, double time, double duration);
        void LoadTimeline();
        void SaveTimeline();
        std::string MediaPath(const MediaClip& clip) const;

        struct ExportRequest {
            replay::ExportConfig cfg;
            bool screenshot = false;
        };

        bool UpdateExportMenu(ui::Hud& hud, int fbW, int fbH);
        void ExportOpenMenu();
        bool ExportStart(const ExportRequest& req);
        void ExportFinish(bool cancelled, const std::string& error);
        void ExportWriterLoop();
        void ExportStartNext();
        void LoadExportConfig();
        void SaveExportConfig();

        Options& options;
        ui::UiAssets& uiAssets;
        ServerPacks& serverPacks;
        Input& input;
        InputManager& inputManager;
        Camera& camera;
        LocalPlayer& player;
        ui::ChatLog& chat;
        const uint64_t& hudTicks;
        entity::EntityRenderer& entityRenderer;
        audio::SoundSystem& sounds;
        std::unique_ptr<LevelRenderer>& levelRenderer;
        std::unique_ptr<RenderContext>& renderer;
        std::unique_ptr<ui::Hud>& hud;
        const Level*& particleLevel;
        std::unique_ptr<GameSession>& session;
        std::vector<std::unique_ptr<GameSession>>& retiredSessions;
        std::atomic<bool>& sessionReady;
        std::atomic<uint64_t>& connectGeneration;
        ReplayController& replayCtl;
        Host& host;

        struct ReplayUi {
            bool menuOpen = true, grab = false, hideHud = true, camInit = false, leftDown = false,
                 scrubbing = false, dirty = false;
            glm::vec3 flyVel{0.0f};
            EditorCameraInput cameraInput;
            bool cameraActive = false, focused = true;
            bool showPlayers = true, showEntities = true, showNametags = true;
            double lastScrubSeekMs = -1e9;
            TimePoint lastScrubAt;
            double scrubMs = -1, flySpeed = 16.0, inMs = -1, outMs = -1;
            int speedIdx = 3;
            double baseSpeed = 1.0;
            std::string signature, status;
            TimePoint openedAt, statusUntil;
            bool keyPrev[256] = {};
            float roll = 0, fovOverride = -1;
        } replayUi;
        replay::Timeline timeline;
        bool timelineDirty = false;
        struct KeyframeUi {
            bool open = false;
            int tab = 0, scroll = 0;
            int sel[3] = {-1, -1, -1};
            int interp = 0;
            float fov = 70, roll = 0, speed = 1.0f, timeTicks = 6000;
            std::string signature;
            bool leftDown = false;
            ui::ScrollbarDrag scrollDrag;
            TimePoint openedAt;
        } kfUi;
        struct EditorUi {
            bool open = false, leftDown = false;
            replay::TimelineViewport view;
            replay::KeySelection sel;
            int sideScroll = 0, mediaSelection = -1, inspectorTab = 3;
            ui::EditorLayoutPrefs layout;
            replay::EditorHistory history;
            std::optional<Timeline> dragStart;
            std::optional<MediaClip> trimStart;
            bool cleanPreview = false;
            ui::ScrollbarDrag sideDrag;
            int drag = 0, dragTrack = -1;
            double dragOffset = 0;
            float dragMouseX = 0, dragMouseY = 0;
            bool dragMoved = false;
            double lastSeekMs = -1e9, scrubTarget = -1;
            TimePoint lastSeekAt, openedAt, lastKeyClickAt;
            std::string lastKeyClick;
            float panMouseX = 0;
            bool middleDown = false, panning = false;
            std::string signature;
            bool keyPrev[256] = {};
        } editorUi;
        ReplayTickClock replayTickClock;
        float replayActorDelta = 0.0f;
        double replayWorldFromMs = 0;

        struct ExportUi {
            bool open = false, cfgLoaded = false, catQueried = false, leftDown = false;
            int tab = 0, scroll = 0;
            ui::ScrollbarDrag scrollDrag;
            std::string focus, signature, status, lastOutput;
            std::map<std::string, std::string> text;
            replay::ExportConfig cfg;
            replay::ffmpeg::Catalog cat;
            std::unique_ptr<replay::ffmpeg::Downloader> downloader;
            std::vector<ExportRequest> queue;
            TimePoint openedAt, caretAt;
            bool caret = true;
            bool downloadHandled = false;
            double countFps = -1, countStart = -1, countEnd = -1;
            long long countFrames = 0;
        } exportUi;
        struct ExportJob {
            bool offscreen = false, targetInitialized = false;
            bool active = false, screenshot = false, useFfmpeg = true, imageSeq = false, finishing = false,
                 advanceNow = false;
            replay::ExportConfig cfg;
            replay::ffmpeg::Settings fs;
            std::unique_ptr<replay::ffmpeg::Encoder> encoder;
            std::string outPath, name, error;
            int renderW = 0, renderH = 0, outW = 0, outH = 0;
            double startMs = 0, endMs = 0, targetMs = 0, stepMs = 0;
            long long frame = 0, total = 0;
            enum class Phase {
                Seeking,
                Settle,
                Capture,
                Waiting,
                Captured,
                Advance,
                Draining
            } phase = Phase::Seeking;
            int settleIters = 0, quietIters = 0, waitIters = 0;
            long long virtualUs = 0;
            TimePoint virtualBase, realStart, phaseStart, lastOverlay;
            struct CapturedFrame {
                std::vector<uint8_t> data;
            };
            std::mutex capMutex;
            std::condition_variable capCv;
            std::deque<CapturedFrame> ready;
            std::thread writer;
            bool stopWriter = false;
            bool sizeMismatch = false;
            std::string writerError;
            std::atomic<long long> written{0};
            long long maxInFlight = 6;
            ui::SceneDoc overlay;
            bool hasOverlay = false;
            TimePoint lastTitle, lastProgress;
            long long lastWritten = 0;
            bool savedHideHud = true, savedPaused = false, savedMenu = false, savedEditor = false;
            std::shared_ptr<int> captureEpoch;
            std::vector<std::vector<uint8_t>> recycled;
            double savedSpeed = 1, savedTimeMs = 0;
            replay::CameraMode savedMode = replay::CameraMode::Free;
            ~ExportJob() {
                {
                    std::lock_guard lk(capMutex);
                    stopWriter = true;
                    ready.clear();
                }
                capCv.notify_all();
                if (writer.joinable())
                    writer.join();
            }
        } exportJob;
    };
}
