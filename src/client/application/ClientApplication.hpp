#pragma once
#include "client/platform/GameSignals.hpp"
#include "client/systems/renderer/StreamingMemory.hpp"
#include "client/application/AppServices.hpp"
#include "client/application/ConnectionPortsImpl.hpp"
#include "client/application/ConnectionTarget.hpp"
#include "client/application/ControlBridge.hpp"
#include "client/application/ModWindow.hpp"
#include "client/application/ReplayHostAdapter.hpp"
#include "client/application/TitlePortsImpl.hpp"
#include "client/application/WorldIconCapture.hpp"
#include "client/features/audio/AudioDirector.hpp"
#include "client/features/debug/DebugOverlay.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/packs/PackManager.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/features/servers/ServerBrowser.hpp"
#include "client/features/worldview/EntityPass.hpp"
#include "client/features/worldview/FrameParamsBuilder.hpp"
#include "client/features/worldview/GameTick.hpp"
#include "client/features/worldview/LevelPass.hpp"
#include "client/features/worldview/LocalPlayerView.hpp"
#include "client/features/worldview/PreviewScene.hpp"
#include "client/features/worldview/ViewEnvironment.hpp"
#include "client/platform/Application.hpp"
#include "client/platform/LaunchArgs.hpp"
#include "client/screen/OverlayScreen.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/screen/ScreenManager.hpp"
#include "client/screen/screens/BedScreen.hpp"
#include "client/screen/screens/CreditsScreen.hpp"
#include "client/screen/screens/DeathScreen.hpp"
#include "client/screen/screens/EmoteScreen.hpp"
#include "client/screen/screens/HudScreen.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/screen/screens/connection/AssetDownloadController.hpp"
#include "client/screen/screens/connection/AssetDownloadScreen.hpp"
#include "client/screen/screens/connection/DisconnectController.hpp"
#include "client/screen/screens/connection/DisconnectScreen.hpp"
#include "client/screen/screens/connection/LoadingController.hpp"
#include "client/screen/screens/connection/LoadingScreen.hpp"
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/screen/screens/inventory/ChestScreen.hpp"
#include "client/screen/screens/inventory/InventoryScreen.hpp"
#include "client/screen/screens/pause/PauseScreen.hpp"
#include "client/screen/screens/title/ReplayLibrary.hpp"
#include "client/screen/screens/title/TitleController.hpp"
#include "client/screen/screens/title/TitleScreen.hpp"
#include "client/screen/screens/title/WorldLibrary.hpp"
#include "client/services/discord/DiscordRpc.hpp"
#include "client/services/update/Updater.hpp"
#include "client/systems/audio/Capture.hpp"
#include "client/systems/audio/MovementSounds.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/diagnostics/BenchmarkDriver.hpp"
#include "client/systems/diagnostics/report/Sender.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/PackDownloader.hpp"
#include "client/systems/particle/DataParticles.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/player/HeldBuild.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/Fog.hpp"
#include "client/systems/renderer/FogDefs.hpp"
#include "client/systems/renderer/FrameGenPacer.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/LightBandCache.hpp"
#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/renderer/gpu/mods/ModGpuHub.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/Timeline.hpp"
#include "client/systems/resources/PackInfo.hpp"
#include "client/platform/DesktopServices.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ShaderPackCache.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/storage/LinkedWorld.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/HudAnimation.hpp"
#include "client/ui/Notifications.hpp"
#include "client/ui/PanoramaBackdrop.hpp"
#include "client/ui/ServerLayer.hpp"
#include "client/ui/StartupScreen.hpp"
#include "network/xbox/FriendWorld.hpp"
#include "network/nethernet/LanSession.hpp"
#include "util/ModSocket.hpp"
#include "util/Paths.hpp"
#include "util/TaskGroup.hpp"
#include "util/ThreadPool.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#ifdef PERLIN_SINGLEPLAYER
#include "client/features/singleplayer/EmbeddedServer.hpp"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class AppPlatform;

namespace perlin::frame {
    class Profiler;
}
namespace perlin {
    struct FrameContext;
    class ClientApplication final : public Application {
    public:
        explicit ClientApplication(LaunchArgs args);
        ~ClientApplication() override;

        bool Initialize(AppPlatform* platform) override;
        void Shutdown() override;

        Input& GetInput() override {
            return input;
        }
        void OnBackground() override;

    private:
        using Clock = std::chrono::steady_clock;
        using TimePoint = Clock::time_point;

        bool acceptEula();
        void bindClipboard();
        void notifyResourcesReloaded();
        void platformFramebufferSize(int& w, int& h);
        void PlaceInterface(int& fbW, int& fbH);
        UiArea uiArea; // of the last frame, empty for the whole screen
        void platformSetClipboard(const std::string& text);
        void loadConfiguration();
        void startReports();
        report::System reportSystem() const;
        void logReportSystem();
        void updateReports();
        void rememberReport(const report::Draft& draft, const report::Outcome& sent);
        void deleteReports();
        bool takeReportNews();
        void startMods();
        void loadAccounts();
        void loadJavaWardrobe(std::shared_ptr<screen::JavaWardrobe> wardrobe, std::string path,
                              std::string dir);
        void applyJavaWardrobe(std::shared_ptr<screen::JavaWardrobe> wardrobe, std::string path,
                               screen::JavaWardrobeChange change);
        bool startControl();
        bool linkLaunchWorld();
        void startInitialScreen();
        void stopRenderThread();
        void stopServices();
        void connect();
        void resetLoadingForConnect();
        struct SessionSignIn {
            // No login: the session joins offline.
            services::AccountService::ConnectLogin connect;
            std::function<bool(GameSession&)> useProfile;
        };
        std::optional<ConnectionTarget> nextConnection() const;
        void createSession(const ConnectionTarget& target);
        LoadedSkin loadAccountSkin(const services::AccountEntry* account);
        void useAccountName(const services::AccountEntry* account);
        SessionSignIn prepareJavaSignIn(java::Version version);
        SessionSignIn prepareBedrockSignIn();
        void startConnectWorker(const ConnectionTarget& target, SessionSignIn signIn, uint64_t gen);
        void startAssetDownloads();
        void setStatusHint(const std::string& text);
        void captureCursor(bool captured);
        void openUrl(const std::string& url);
        bool pickFile(const char* kind);
        void takeScreenshot();
        void captureScreenshotPng(bool worldOnly);
        bool pendingWorldScreenshot = false;
        void vibrateBlockBroken();
        LocalBreakState localBreak() const;

        void renderThreadMain();
        void initRenderThread();
        bool presentStartup(ui::StartupStage stage);
        TimePoint startupUntil{};
        void recordFrameStats(bool submitted);
        // The [perf] lines: one about speed and what the frames spend their time on, every 10 s for five
        // minutes and then every 30 s, and at most two more about slow frames in between.
        void recordPerfLine(const FrameContext& f, bool submitted);
        void frameStep();
        bool pumpBatch();
        bool pumpExports();
        bool stopBatch(int code, const std::string& message);
        void applyRenderSettings();
        void restoreRenderSettings();
        struct Batch {
            enum class Phase { Start, Shaders, Exports, Done } phase = Phase::Start;
            Clock::time_point start{};
            size_t started = 0, failed = 0;
        } batch;
        void tearDownRenderThread();
        void beginFrame(FrameContext& f);
        void importDroppedFiles();
        void importSkinPack(const std::filesystem::path& file);
        void importSkinModel(const std::filesystem::path& file);
        void updateLook(FrameContext& f);
        void updateCameraEffects(FrameContext& f);
        void updateSleepingCamera(FrameContext& f);
        void restorePlayerCamera();
        void trackDamage();
        void updateSession(FrameContext& f);
        void updateRiding(GameSession& live, const std::vector<entity::CollisionActor>& entities);
        void updateViewSettings(FrameContext& f);
        void applyRendererSwitch();
        void updateChat(FrameContext& f);
        void findChatSender(GameSession& live, java::RichChat& line);
        void updateHudAndScreens(FrameContext& f);
        void updateProfileImages(const GameSession* live);
        bool syncEmbeddedPause();
        void updateTouch(FrameContext& f);
        bool endFrame(FrameContext& f);
        void paceFrame(FrameContext& f);

        void registerScreens();
        void updateServerLayer(ui::Hud& hud, GameSession* live, int fbW, int fbH);
        void updateChatClicks(ui::Hud& hud, GameSession* live, int fbW, int fbH);

        const Binding& BindingOf(Action a) const {
            return pause.optionsUi.bindDevice == 1 ? options.GetPadKey(a) : options.GetKey(a);
        }
        void setBindingOf(Action a, const Binding& b) {
            if (pause.optionsUi.bindDevice == 1)
                options.SetPadKey(a, b);
            else
                options.SetKey(a, b);
        }

        bool worldCovered() const;
        bool holdsPicture() const;
        void leaveToServerList(ui::Hud& hud);
        int frameGenMultiplier();
        platform::GameSignals gameSignals;
        int effectiveFrameLimit();
        bool frameGenScreenSafe();

        void applyActiveAccount();
        void prewarmSignIn();
        services::AccountService& Accounts() {
            return *appServices.accounts;
        }
        void buildDiscordService();
        void updateDiscord();
        static unsigned generationThreads();
        void joinSingleplayer(const std::string& worldDir = {}, uint64_t seed = 0, int gameMode = -1,
                              bool persistent = true, const std::string& extraConfig = {});
        // A world from the world list: an existing one by folder, or a new one with its creation settings. root is
        // the server data directory holding worlds/<folder>; empty means the world list's own.
        void joinWorld(const screen::WorldLaunch& world, const std::string& root = {});
        void rejoinConnection();
        // A few seconds into a singleplayer world, one frame without the HUD becomes its preview icon.
        bool updateWorldIcon();
        void requestWorldIcon();
        // Whether the token is of the form on screen and it still waits for an answer.
        bool FormTaken(uint64_t token) const;
        abi::Status pluginApplicationOp(abi::Op op, abi::Reader& r, abi::Writer& w);
        // Devices, packs, the server list and the system.
        abi::Status pluginSystemOp(abi::Op op, abi::Reader& r, abi::Writer& w);
        std::unique_ptr<platform::DesktopServices> desktop; // from the first question on
        abi::Status pluginScreenOp(abi::Op op, abi::Reader& r, abi::Writer& w);
        const char* screenRoute() const;
        bool serverScreen() const;
        bool screenTypes() const;
        bool openScreenRoute(std::string_view route);
        void startBenchmark(bench::Settings settings);
        void updateBenchmark(FrameContext& f);
        void finishBenchmark();

        // The session while this thread owns it, not a connection or transfer worker.
        GameSession* OwnedSession() const {
            return sessionReady && session && !session->Connection().transferring ? session.get() : nullptr;
        }

        worldview::Stage stage() {
            return {*renderer, *levelRenderer, *loop};
        }

        ControlBridge::Context ControlContext() {
            return {input,          inputManager,        player,        camera, platform, session.get(),
                    OwnedSession(), levelRenderer.get(), renderer.get()};
        }

        LaunchArgs args;
        AppPlatform* platform = nullptr;
        Options options;
        double benchmarkModGfxMs = 0;
        std::string runningRenderer, notifiedRenderer, switchingRenderer;
        std::chrono::steady_clock::time_point rendererSwitchStarted{};
        DeveloperSettings appliedDeveloper{};
        Input input;
        InputManager inputManager{input, options};
        ControlBridge controlBridge;

        std::unique_ptr<RenderContext> renderer;
        std::unique_ptr<ThreadPool> worldWorkers; // chunk meshes and the terrain of a local world
        std::unique_ptr<LevelRenderer> levelRenderer;
        std::unique_ptr<ui::Hud> hud;
        ui::HudState hudState;
        HandRenderer handRenderer;
        ui::UiAssets& uiAssets = ui::UiAssets::Instance();
        BlockPalette& blockPalette = BlockPalette::Instance();
        ui::McFont& uiFont = ui::McFont::Instance();
        ServerPacks& serverPacks = ServerPacks::Instance();
        entity::EntityRenderer entityRenderer{uiAssets, uiFont, blockPalette.Registry(), serverPacks,
                                              material::Registry::Instance()};
        WeatherRenderer weather;
        particle::ParticleSystem particles;
        particle::DataParticles dataParticles;
        const Level* particleLevel = nullptr;
        FogDefs fogDefs;
        audio::AudioEngine audioEngine;
        audio::SoundSystem sounds{audioEngine, true};
        std::unique_ptr<ThreadPool> workers;
        std::unique_ptr<ThreadPool> connectionWorker;
        std::unique_ptr<ThreadPool> samplesWorker;
        std::thread renderThread;
        std::atomic<bool> renderRunning{false};
        std::atomic<bool> renderReady{false};
        FrameGenPacer fgPacer;
        int fgActive = 1;
        uint64_t benchmarkGeneratedSeen = 0;
        uint64_t titleGeneratedSeen = 0;
        Clock::time_point nextFrameGenLog{};
        int frameGenShownCap() const;

        Camera camera;
        LocalPlayer player;
        BlockLightFlicker blockLight;
        float rainLevel = 0.0f, thunderLevel = 0.0f;
        float previousRainLevel = 0.0f, previousThunderLevel = 0.0f;

        bool cameraDetached = false;
        bool cameraModeForced = false, cameraOverridden = false;
        bool modDetachForced = false;
        PerspectiveMode modDetachSavedMode = PerspectiveMode::FirstPerson;
        std::chrono::steady_clock::time_point modDetachClock;
        const GameSession* sleepSession = nullptr;
        double sleepStart = -1.0, lastSleepFrame = 0.0;
        void updateServerCameraEffects();
        float cameraPlayerView[5] = {0, 0, 0, 0, 0};
        PerspectiveMode cameraSavedMode = PerspectiveMode::FirstPerson;

        std::unique_ptr<FrameLoop> loop;

        ui::HudAnimation hudAnim;
        float hudPartial = 0.0f;
        bool uiClickWasDown = false;
        TexturePack& texturePack = TexturePack::Instance();
        LightRegistry& lightRegistry = LightRegistry::Instance();
        audio::AudioDirector CreateAudioDirector();
        audio::AudioDirector audioDirector = CreateAudioDirector();
        interaction::Player CreatePlayerInteraction();
        interaction::Player interaction = CreatePlayerInteraction();
        ui::ChatLog chat;
        debug::Overlay CreateDebugOverlay();
        debug::Overlay debugOverlay = CreateDebugOverlay();
        TimePoint playersAt;

        entity::EntityTracker previewEntities;
        std::optional<entity::Entity> dollSelf;

        screen::Manager screens;
        screen::Host CreateScreenHost();
        screen::Host screenHost = CreateScreenHost();
        screen::CallbackScreen& replayScreen =
            screens.Emplace<screen::CallbackScreen>(screen::Id::Replay, screen::Traits{false});
        screen::CallbackScreen& chatScreen =
            screens.Emplace<screen::CallbackScreen>(screen::Id::Chat, screen::Traits{false});

        struct ServerLayer {
            bool shown = false;
            std::string signature;
            // What the signature was made from. The rows stay in the scoreboard.
            ui::ServerLayerData data;
            std::shared_ptr<const session::ScoreboardView> scoreboard;
            int width = 0, height = 0;
        } serverLayer;
        ui::Notifications notifications;
        uint64_t notificationGeneration = 0;
        uint64_t betaNoticeWorld = 0;
        struct Toast {
            std::string text, title, message;
            TimePoint at;
        } toast;

        ShaderPackCache shaderPackCache;
        packs::PackManager CreatePackManager();
        packs::PackManager packManager = CreatePackManager();
        screen::EmoteScreen& emoteScreen =
            screens.Emplace<screen::EmoteScreen>(screenHost, options.emotePages, [this] {
                options.Save();
            });
        screen::BedScreen& bed =
            screens.Emplace<screen::BedScreen>(screen::Id::Bed, screen::Traits{false}, screenHost);
        session::ScreenAnimation screenAnimation;

        screen::CreditsScreen& credits =
            screens.Emplace<screen::CreditsScreen>(screen::Id::Credits, screen::Traits{true}, screenHost);

        screen::DeathScreen& death =
            screens.Emplace<screen::DeathScreen>(screen::Id::Death, screen::Traits{true}, screenHost);

        screen::FormScreen& form =
            screens.Emplace<screen::FormScreen>(screen::Id::Form, screen::Traits{true}, screenHost);

        screen::InventoryScreen& inventory = screens.Emplace<screen::InventoryScreen>(
            screen::Id::Inventory, screen::Traits{true}, screenHost, uiAssets);

        std::atomic<bool> fontsDownloaded{false};
        std::atomic<bool> themeFontsDownloaded{false};

        screen::TitleScreen& titleScreen =
            screens.Emplace<screen::TitleScreen>(screen::Id::Title, screen::Traits{true});
        ui::TitleModel title;
        ui::PanoramaBackdrop panorama{options, renderer, uiAssets, texturePack, serverPacks};

        screen::AssetDownloadScreen& asset =
            screens.Emplace<screen::AssetDownloadScreen>(screen::Id::Asset, screen::Traits{false});

        screen::LoadingScreen& loading =
            screens.Emplace<screen::LoadingScreen>(screen::Id::Loading, screen::Traits{true});

        screen::DisconnectScreen& disconnect =
            screens.Emplace<screen::DisconnectScreen>(screen::Id::Disconnect, screen::Traits{true});

        AppServices appServices;

        replay::ReplayController replayCtl;
        report::Setup reportSetup;
        report::System loggedSystem;
        TimePoint nextSystemCheck{};
        std::string playedEdition;
        report::History reportHistory;
        std::future<std::optional<report::Answers>> reportAnswers;
        std::future<std::vector<std::pair<report::Draft, report::Outcome>>> sentCrashes;
        std::future<bool> reportDeletion;
        std::string deletingReport;
        bool deletionFailed = false; // the next start tries again
        bool toldReportNews = false;
        report::Sender CreateReportSender();
        report::Sender reportSender = CreateReportSender();
        screen::PauseHost CreatePauseHost();
        screen::PauseHost pauseHost = CreatePauseHost();
        screen::PauseScreen& pause = screens.Emplace<screen::PauseScreen>(
            screen::Id::Pause, screen::Traits{true}, screenHost, pauseHost);
        std::unique_ptr<GameSession> session;
        std::vector<std::unique_ptr<GameSession>> retiredSessions;
#ifdef PERLIN_SINGLEPLAYER
        EmbeddedServer singleplayerServer;
        struct LocalLaunch {
            std::string dir, extra;
            uint64_t seed = 0;
            int mode = -1;
            bool persistent = true;
        } localLaunch;
#endif
        std::chrono::steady_clock::time_point pluginPauseUntil{};
        frame::Profiler* pluginProfiler = nullptr;
        abi::BenchmarkState pluginBenchmark{};
        std::optional<bench::Settings> queuedBenchmark;
        std::unique_ptr<bench::Driver> benchmark;
        bool benchmarkCliStarted = false;
        bench::Telemetry benchmarkTelemetry;
        std::vector<entity::Entity> sceneActors;
        std::chrono::steady_clock::time_point sceneStarted{};
        screen::ConnectionPorts::VersionOverride versionOverride;
        std::unique_ptr<Transport> pendingSingleplayer;
        bool inSingleplayer = false;
        std::string worldIconPath;
        storage::LinkedWorld launchWorld;
        WorldIconCapture worldIcon;
        std::mutex statusMutex;
        std::string statusHint;
        bool onlineThisRun = false;
        std::atomic<bool> sessionReady{false};
        std::atomic<uint64_t> connectGeneration{0};
        bool retireCancelledJoin = false;
        std::atomic<int> connectsInFlight{0};
        std::mutex connectWorkMutex;
        ModWindow modWindow{platform};
        mods::UiRequest modUi;
        ModHost CreateModHost();
        ModHost modHost = CreateModHost();
        struct FrameLocals {
            bool anyShotDone = false;
            int anyShotFrames = 0;
            float glideLostFor = 0.0f;
            bool wasSeated = false;
            bool rideViewLocked = false;
            entity::Entity lastSeat, seatVehicle;
            std::vector<entity::CollisionActor> collisionActors;
            std::vector<physics::Box> mobScratch;
            TouchState touchState;
            Clock::time_point nextMemorySample{};
            StreamingMemory terrainMemory;
            Clock::time_point lastTrim = Clock::now();
            int appliedFullscreen = -1;
            bool appliedBorderless = false;
            display::FullscreenMode appliedFullscreenMode;
            Clock::time_point fullscreenSettle{};
            Clock::time_point minimizedSince{};
            bool trimmed = false;
        } frameLocals;
        TaskGroup tasks;
        ReplayHostAdapter CreateReplayHost();
        ReplayHostAdapter replayHost = CreateReplayHost();
        replay::Studio CreateReplayStudio();
        replay::Studio replayStudio = CreateReplayStudio();
        servers::ServerBrowser CreateServerBrowser();
        servers::ServerBrowser serverBrowser = CreateServerBrowser();
        screen::ReplayLibrary CreateReplayLibrary();
        screen::ReplayLibrary replayLibrary = CreateReplayLibrary();
        screen::WorldLibrary CreateWorldLibrary();
        screen::WorldLibrary worldLibrary = CreateWorldLibrary();
        TitlePortsImpl CreateTitlePorts();
        TitlePortsImpl titlePorts = CreateTitlePorts();
        ConnectionPortsImpl CreateConnectionPorts();
        ConnectionPortsImpl connectionPorts = CreateConnectionPorts();
        screen::AssetDownloadController CreateAssetController();
        screen::AssetDownloadController assetController = CreateAssetController();
        screen::LoadingController CreateLoadingController();
        screen::LoadingController loadingController = CreateLoadingController();
        screen::DisconnectController CreateDisconnectController();
        screen::DisconnectController disconnectController = CreateDisconnectController();
        screen::TitleController CreateTitleController();
        screen::TitleController titleController = CreateTitleController();
        LightBandCache lightCache{packManager.Lights()};
        worldview::ViewEnvironment CreateViewEnvironment();
        worldview::ViewEnvironment view = CreateViewEnvironment();
        worldview::GameTick CreateGameTick();
        worldview::GameTick gameTick = CreateGameTick();
        screen::HudScreen CreateHudScreen();
        screen::HudScreen hudScreen = CreateHudScreen();
        worldview::PreviewScene CreatePreviewScene();
        worldview::PreviewScene previewScene = CreatePreviewScene();
        worldview::LocalPlayerView CreateLocalPlayerView();
        worldview::LocalPlayerView localPlayerView = CreateLocalPlayerView();
        worldview::EntityPass CreateEntityPass();
        worldview::EntityPass entityPass = CreateEntityPass();
        worldview::LevelPass CreateLevelPass();
        worldview::LevelPass levelPass = CreateLevelPass();
        worldview::FrameParamsBuilder CreateFrameParams();
        worldview::FrameParamsBuilder frameParams = CreateFrameParams();
    };
}
