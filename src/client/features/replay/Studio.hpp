#pragma once
#include "client/ui/Scrollbar.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/ReplayEditorLayout.hpp"
#include "client/ui/ReplayWatch.hpp"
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
#include "client/systems/replay/ClipOptions.hpp"
#include "client/systems/replay/ExportConfig.hpp"
#include "client/systems/replay/ExportForm.hpp"
#include "client/systems/replay/Ffmpeg.hpp"
#include "client/systems/replay/FfmpegDownload.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/ReplayTickClock.hpp"
#include "client/systems/replay/OwnedJobs.hpp"
#include "client/systems/replay/RenderPlan.hpp"
#include "client/systems/replay/Timeline.hpp"
#include "client/systems/replay/TimelineEditor.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/Hud.hpp"

#include "perlin/abi.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <utility>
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
        // Exports one shot of a render plan with its own timeline. The project's timeline is set aside
        // until FinishShots and never saved with the shot in it.
        bool StartShot(const RenderShot& shot, ExportConfig cfg, std::string& error);
        void FinishShots();

        void ToggleRecording(bool start);
        // The file is written in the background; ReportSavedRecordings tells the player when it is there.
        void FinishRecording(const char* why);
        bool ReportSavedRecordings();
        void StartPlayback(const std::string& path);
        bool ImportMedia(const std::string& path);
        const SceneSettings& Scene() const {
            return timeline.scene;
        }
        void Pump(float dt);
        void PrepareCameraInput(bool focused);
        bool UsesEditorCamera() const {
            return replayCtl.Playing() && !ThroughEyes();
        }
        PerspectiveMode Perspective() const {
            return replayCtl.cameraMode == CameraMode::Follow && replayUi.behind
                       ? PerspectiveMode::ThirdPersonBack
                       : PerspectiveMode::FirstPerson;
        }
        // The camera is in the head of the recorded player.
        bool ThroughEyes() const {
            return replayCtl.cameraMode == CameraMode::Follow ||
                   (replayCtl.cameraMode == CameraMode::Keyframes && replayUi.throughEyes);
        }
        bool UpdateScreen(ui::Hud& hud, GameSession* live, int fbW, int fbH);

        bool Exporting() const {
            return exportJob.active;
        }
        bool MenuOpen() const {
            return exportUi.open || clipUi.open;
        }
        bool WantsKeyboard() const {
            return editorUi.typing || (exportUi.open && !exportUi.focus.empty());
        }
        bool EditorVisible() const {
            return editorUi.open && !editorUi.cleanPreview;
        }
        // The world fills the window and the controls lie on top of it.
        bool Watching() const {
            return replayCtl.Playing() && !editorUi.open && !exportUi.open && !exportJob.active;
        }
        bool EditorScales() const {
            return replayCtl.Playing() && (exportUi.open || EditorVisible()) && !exportJob.active &&
                   !host.PauseOpen() && host.LoadingDone();
        }
        int GuiScaleOption(int w, int h) const {
            return EditorScales() ? ui::ReplayEditorScale(w, h, options.guiScale) : options.guiScale;
        }
        // The editor places its panels on whole steps only.
        float ExactGuiScale() const {
            if (exportJob.active)
                return exportJob.guiScale;
            return EditorScales() ? 0.0f : options.guiScaleExact;
        }
        bool HidesHud() const {
            return replayCtl.Playing() && (Watching() ? watchUi.hideHud : replayUi.hideHud);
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
        // Game ticks played by the last step, none while it catches up with a seek.
        int ActorTicks() const {
            return replaySeeking ? 0 : replayActorTicks;
        }
        // The last step only caught up with a seek.
        bool Seeking() const {
            return replaySeeking;
        }
        void Finalize();

        void ExportPreFrame(std::chrono::steady_clock::time_point& frameStart, float& dt);
        void ExportPostRender();
        bool ExportSceneReady() const;
        // True once nothing about the wait has moved for the whole timeout.
        bool ExportStalled(std::chrono::steady_clock::time_point now);
        void ExportOverlay(ui::Hud& hud, int fbW, int fbH);
        // The texts of the film are part of the picture, on the screen and in a video.
        void DrawFilmTexts(ui::Hud& hud);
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
        bool recordedDeath = false;
        std::string lastRecordingPath, recordingError, lastExportError;

        void MarkFights();
        void MakeSession();
        void MountPacks();
        bool PrepareJavaBiomes();
        void OpenReplayBlobs();
        void ReportLostRecording(const std::string& error);
        void ExitPlayback(ui::Hud& hud);
        void ReleaseCameraInput();
        uint8_t EditorTracks() const;
        // The layout inside the edges that a phone leaves free, and those edges.
        std::pair<ui::EditorLayout, ui::TouchFit> EditorPlace(int guiW, int guiH, int scale) const;
        void SetStatus(const std::string& text);
        // Until its shaders are ready, a draw is skipped and a shader pack leaves the built-in look.
        bool ShadersCompiling() const;
        bool UpdateEditor(ui::Hud& hud, int fbW, int fbH);
        void ExportCloseMenu(ui::Hud& hud, TimePoint now);
        void ExportPollDownload();
        bool ExportTyped(ui::Hud& hud, TimePoint now);
        void ExportOpenFolder();
        bool ExportClick(ui::Hud& hud, const std::string& hover, const ExportDerived& derived, TimePoint now);
        struct EditorFrame;
        bool EditorKeyEdge(int code);
        void EditorSeek(const EditorFrame& f, double ms, bool force);
        void TogglePlayback();
        void EditorGoToView(const CamKey& key);
        void EditorOpenOptions(const EditorFrame& f);
        CamKey CurrentCameraKey() const;
        void AimAtPlayer(CamKey& key) const;
        void EditorAddCameraKey();
        void EditorAddShot(Shot kind);
        void EditorAddText(const EditorFrame& f);
        void EditorAddSpeed(const EditorFrame& f);
        void EditorAddMarker(double tMs);
        void EditorImportFile();
        bool EditorShortcuts(const EditorFrame& f);
        void EditorFillModel(EditorFrame& f);
        void EditorShotPictures(EditorFrame& f);
        void EditorForgetHiddenPictures(const EditorFrame& f);
        void EditorSyncPointer(EditorFrame& f);
        static void EditorFillEdges(EditorFrame& f, const ui::TouchFit& room);
        void EditorWheel(const EditorFrame& f);
        bool EditorPress(const EditorFrame& f, const ui::EditorHit& hit);
        bool EditorBarHit(const EditorFrame& f, const std::string& id);
        bool EditorTransportHit(const EditorFrame& f, const std::string& id);
        bool EditorTimelineHit(const EditorFrame& f, const std::string& id);
        bool EditorTimeBarHit(const EditorFrame& f, const std::string& id);
        void EditorSettingHit(const EditorFrame& f, const std::string& id);
        void EditorStep(const EditorFrame& f, const std::string& id, int direction);
        void EditorSetValue(const EditorFrame& f, const std::string& id, double value);
        ui::EditorMenu EditorMenuFor(const std::string& owner) const;
        bool EditorPick(const EditorFrame& f, const std::string& owner, int choice);
        void EditorPlay();
        void EditorSetView(CameraMode mode);
        void EditorFullScreen();
        void EditorFullScreenFrame(const EditorFrame& f);
        bool EditorLeave(bool playFilm);
        void EditorSelect(int track, int index);
        void EditorSelectMedia(int index);
        void EditorSelectText(int index);
        bool EditorHasSelection() const;
        void EditorDropInvalidSelection();
        bool EditorDeleteSelected();
        void EditorSplitMedia(const EditorFrame& f);
        MediaClip* SelectedMedia();
        TextClip* SelectedText();
        std::pair<double, double> KeySpan(int track, int index) const;
        void EditorBeginTyping(Timeline before);
        void EditorFinishTyping();
        void EditorTyped();
        void EditorDrag(const EditorFrame& f);
        void EditorFinishDrag();
        bool Touching() const {
            return inputManager.Device() == InputDevice::Touch;
        }
        // The pause button, Escape or the back key of a phone.
        bool PressedBack();
        // On a touch screen the controls make room for the sticks of the game until Pause is pressed.
        void StartFlying();
        ui::TouchFit TouchRoom(float scale) const;
        void OpenWatch();
        void OpenEditor();
        void ShowControls(TimePoint now);
        bool UpdateWatch(ui::Hud& hud, int fbW, int fbH);
        ui::WatchModel DescribeWatch(const std::string& hover, float scale) const;
        bool WatchKeys(ui::Hud& hud, TimePoint now);
        bool WatchHit(ui::Hud& hud, const std::string& id);
        void WatchDrag(double pointedMs, TimePoint now, bool down);
        void AddWatchMarker();
        void SetPlaySpeed(int index);
        ui::watch::View CurrentView() const;
        void SetView(ui::watch::View view);
        double ClipStart() const;
        double ClipEnd() const;
        void SetClip(double startMs, double endMs);
        bool HasClip() const;
        void AddClip();
        void RemoveClip();
        void OpenClip();
        void CloseClip();
        void SaveClip();
        bool ClipHit(const std::string& id);
        void DrawClip(ui::Hud& hud, ui::SceneDoc& doc, int guiW, int guiH);
        void RestoreVisibility();
        void CaptureEditorSettings(Timeline& state) const;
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
            bool keepsView = false; // shows what the screen shows, also when the replay has a camera path
        };

        bool UpdateExportMenu(ui::Hud& hud, int fbW, int fbH);
        void ExportOpenMenu();
        void UsePlayableCodec(ExportConfig& config);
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
            bool menuOpen = true, grab = false, startFlying = false, hideHud = true, camInit = false,
                 leftDown = false, dirty = false, statusOpensFolder = false;
            std::optional<CamPose> player; // the view of the recorded player
            bool throughEyes = false;
            bool behind = false; // the recorded player is seen from behind
            glm::vec3 flyVel{0.0f};
            EditorCameraInput cameraInput;
            bool cameraActive = false, keysMove = false, focused = true;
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
        struct WatchUi {
            enum class Drag { Idle, Seek, Start, End } drag = Drag::Idle;
            bool speeds = false, views = false, onPanel = false, hideHud = false;
            bool clip = false;      // chosen, even when it is the whole replay
            bool revealing = false; // the finger that is down only brought the controls back
            float mouseX = 0, mouseY = 0;
            double previewEndMs = -1; // the clip plays once and its window comes back
            TimePoint usedAt, revealedAt;
        } watchUi;
        struct ClipPicture;
        struct ClipUi {
            bool open = false, loaded = false;
            ClipOptions options;
            std::shared_ptr<ClipPicture> capture;
            std::string picture, status;
        } clipUi;
        PerspectiveMode playerPerspective = PerspectiveMode::FirstPerson;
        replay::Timeline timeline;
        std::optional<replay::Timeline> projectTimeline; // set while a shot replaces it
        bool timelineDirty = false;
        struct EditorUi {
            bool open = false, leftDown = false;
            replay::TimelineViewport view;
            replay::KeySelection sel;
            int sideScroll = 0, mediaSelection = -1, textSelection = -1;
            ui::ReplayInspector inspectorTab = ui::ReplayInspector::Help;
            ui::EditorLayoutPrefs layout;
            std::string menu; // the button whose list is open
            replay::EditorHistory history;
            std::optional<Timeline> dragStart, typingStart;
            std::optional<MediaClip> trimStart;
            bool cleanPreview = false, typing = false;
            ui::ScrollbarDrag sideDrag;
            ui::ReplayDrag drag = ui::ReplayDrag::Idle;
            ui::EditorHit slider;
            double dragOffset = 0;
            float dragMouseX = 0, dragMouseY = 0;
            float restX = -1, restY = -1; // where a finger touched before it moved and pressed
            bool dragMoved = false;
            double lastSeekMs = -1e9, scrubTarget = -1;
            TimePoint lastSeekAt, openedAt, fullScreenAt;
            struct ShotPicture {
                CamKey key;
                Texture image;
                std::string source;
            };
            std::deque<ShotPicture> pictures;
            std::future<Texture> capture;
            std::optional<CamKey> capturedShot;
            TimePoint capturedAt;
            float panMouseX = 0;
            bool middleDown = false, panning = false;
            std::string signature;
            bool keyPrev[256] = {};
        } editorUi;
        ReplayTickClock replayTickClock;
        float replayActorDelta = 0.0f;
        int replayActorTicks = 0;
        bool replaySeeking = false;
        double replayWorldFromMs = 0;
        std::string replayJavaPack; // the server pack stored in a Java replay
        std::shared_ptr<BlobCache> replayBlobs;
        std::future<void> blobCopy;
        bool javaBiomesNamed = false;

        struct ExportUi {
            bool open = false, cfgLoaded = false, catQueried = false, leftDown = false;
            bool published = false; // the last output is in the gallery of the device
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
            bool active = false, screenshot = false, useFfmpeg = true;
            replay::ExportConfig cfg;
            ffmpeg::Settings settings;
            std::unique_ptr<replay::ffmpeg::Encoder> encoder;
            std::string outPath, name;
            int renderW = 0, renderH = 0, outW = 0, outH = 0;
            float guiScale = 1;
            double startMs = 0, endMs = 0, targetMs = 0, stepMs = 0;
            long long frame = 0, total = 0;
            enum class Phase {
                Seeking,
                Settle,
                Capture,
                Captured = 4,
                Advance,
                Draining
            } phase = Phase::Seeking;
            int settleIters = 0, quietIters = 0;
            long long virtualUs = 0;
            TimePoint virtualBase, realStart, phaseStart, lastOverlay;
            struct Progress {
                size_t waiting = 0, drawn = 0;
                int received = 0;
                double timeMs = 0;
                bool operator==(const Progress&) const = default;
            } progress;
            struct CapturedFrame {
                std::vector<uint8_t> data;
            };
            std::deque<std::vector<float>> sound; // one part for each captured frame
            long long soundSamples = 0;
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

            void ConfigureEncoder(const ffmpeg::Catalog& catalog);
            bool StartEncoder(const ffmpeg::Catalog& catalog, bool imageSequence, std::string& status);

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
