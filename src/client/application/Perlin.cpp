#include "util/JsonValue.hpp"
#include <filesystem>
#include <random>
#include <stb_image_write.h>
#include "client/application/PerlinInternal.hpp"
#include "client/systems/resources/ThemeFontCache.hpp"
#include "client/application/LaunchOverrides.hpp"
#include "client/systems/storage/CacheStorage.hpp"
#include "client/services/update/Updater.hpp"
#include "network/Http.hpp"
#include "network/java/JavaTarget.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/services/account/JavaLogin.hpp"
#include "util/Log.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "util/Resources.hpp"
#include "util/ServerAddress.hpp"
#include "client/systems/storage/LegacyWorld.hpp"
#include "util/ResourcePaths.hpp"
#include "world/level/block/BlockPalette.hpp"

#ifdef __EMSCRIPTEN__
#include <cstdlib>
// clang-format off
EM_JS(char*, perlin_js_auth_relay, (), {
    var relay = Module["perlinAuthRelay"] || "";
    var size = lengthBytesUTF8(relay) + 1;
    var ptr = _malloc(size);
    stringToUTF8(relay, ptr, size);
    return ptr;
});
// clang-format on
// clang-format off
EM_JS(char*, perlin_js_signaling_relay, (), {
    var relay = Module["perlinSignalingRelay"] || "";
    var size = lengthBytesUTF8(relay) + 1;
    var ptr = _malloc(size);
    stringToUTF8(relay, ptr, size);
    return ptr;
});
// clang-format on
#endif

namespace perlin {
    LocalBreakState Perlin::LocalBreak() const {
        return {interaction.localCrack.active, interaction.localCrack.x, interaction.localCrack.y,
                interaction.localCrack.z, interaction.localCrack.progress};
    }

    bool Perlin::AcceptEula() {
        if (options.eulaAccepted)
            return true;
        if (args.acceptEula) {
            options.eulaAccepted = true;
            options.Save();
            return true;
        }
        if (args.headless) {
            Log("headless", "Accept the EULA explicitly with --accept-eula before running unattended");
            return false;
        }
        if (!platform->ConfirmDialog("Minecraft EULA",
                                     "This software uses Minecraft assets under the Mojang EULA.\n\n"
                                     "Do you accept the Minecraft EULA?"))
            return false;
        options.eulaAccepted = true;
        options.Save();
        return true;
    }

    void Perlin::PlatformFramebufferSize(int& w, int& h) {
        platform->GetFramebufferSize(w, h);
    }

    void Perlin::PlatformSetClipboard(const std::string& text) {
        if (platform)
            platform->SetClipboard(text);
    }

    void Perlin::NotifyResourcesReloaded() {
        mods::ModManager::Instance().Queue(abi::Event::ResourcesReloaded, {});
    }

    void Perlin::BindClipboard() {
        ui::TextEdit::SetClipboard(
            [this] {
                return platform ? platform->GetClipboard() : std::string();
            },
            [this](const std::string& text) {
                if (platform)
                    platform->SetClipboard(text);
            });
    }

    void Perlin::LoadConfiguration() {
        options = Options::Load();
#ifdef __ANDROID__
        if (platform::LowMemoryAndroid()) {
            options.ApplyLowMemoryAndroidDefaults();
            Log("android", "Low-memory profile: {} chunks, {}% resolution, fancy graphics {}, clouds {}",
                options.renderDistance, options.renderResolution, options.fancyGraphics, options.clouds);
        }
#endif
        runningRenderer = notifiedRenderer = options.renderer;
        update::Start(options.autoUpdate && !std::getenv("PERLIN_NO_UPDATE") && !args.hidden);
#ifdef __EMSCRIPTEN__
        if (char* relay = perlin_js_auth_relay()) {
            http::SetWebRelay(relay);
            Log("web", "Microsoft sign-in relay {}",
                *relay ? "available" : "unavailable (direct requests only)");
            std::free(relay);
        }
        if (char* relay = perlin_js_signaling_relay()) {
            http::SetWebSignalingRelay(relay);
            Log("web", "NetherNet signaling relay {}",
                *relay ? "available" : "unavailable (direct requests only)");
            std::free(relay);
        }
#endif
        i18n::Lang::Get().Configure(std::string(), paths::DataDir(), options.language);
        if (const char* test = PERLIN_ENV("PERLIN_TEST_SERVER_PACKS")) {
            auto& packs = ServerPacks::Instance();
            packs.SetRoot(paths::DataDir() + "/server_packs_extracted");
            std::stringstream list(test);
            for (std::string dir; std::getline(list, dir, ':');)
                if (!dir.empty())
                    packs.AddDirectory(dir);
        }
    }

    void Perlin::StartMods() {
        modHost.SetupMods();
        auto& manager = mods::ModManager::Instance();
        manager.SetApproved(options.approvedMods);
        manager.SetDisabled(options.disabledMods);
        manager.Start(paths::DataDir() + "/mods");
    }

    bool Perlin::StartControl() {
        if (!args.controlPort)
            return true;
        if (!controlBridge.Start(static_cast<uint16_t>(args.controlPort), replayStudio)) {
            std::cerr << "[control] could not bind localhost port " << args.controlPort << std::endl;
            return false;
        }
        if (args.hidden) {
            inputManager.SetControlActions({}, std::numeric_limits<uint64_t>::max());
            input.SetCaptured(true);
        }
        player.ObserveTicks([this](auto tick, const auto& state, const auto& movement) {
            controlBridge.Trace(tick, state, movement);
        });
        Log("control", "http://127.0.0.1:{}/?token={} (send X-Perlin-Token: {} with API requests)",
            args.controlPort, controlBridge.Token(), controlBridge.Token());
        return true;
    }

    void Perlin::StartInitialScreen() {
        if (!args.replayPath.empty())
            return;
        if (!PERLIN_ENV("PERLIN_PREVIEW")) {
            if (args.server.empty())
                titleScreen.active = true;
            else
                Connect();
        }
        if (PERLIN_ENV("PERLIN_PREVIEW_TITLE"))
            titleScreen.active = true;
    }

    bool Perlin::Initialize(AppPlatform* p) {
        platform = p;
        BindClipboard();
        const auto cleanup = storage::ApplyPending(paths::DataDir());
        if (cleanup.removed || cleanup.failed || !cleanup.journalSaved)
            Log("storage", "startup cleanup: {} removed, {} failed, journal saved={}", cleanup.removed,
                cleanup.failed, cleanup.journalSaved);
#ifdef __EMSCRIPTEN__
        if (cleanup.removed || cleanup.failed)
            // clang-format off
            EM_ASM({
                if (Module.perlinSaveState)
                    Module.perlinSaveState();
            });
        // clang-format on
#endif
        LoadConfiguration();
        StartMods();
        LoadAccounts();

        const bool firstSetup = !options.eulaAccepted;
        if (!AcceptEula())
            return false;
        if (firstSetup && !args.headless && !args.offline && !PERLIN_ENV("PERLIN_PREVIEW")) {
            options.onlineLogin = true;
            onlineThisRun = true;
            options.Save();
        }
        if (args.replayPath.empty() && (!args.headless || args.login || !args.server.empty()))
            PrewarmSignIn();

        renderer = platform->CreateRenderContext();
        if (!renderer)
            return false;
        if (!StartControl())
            return false;

        workers = std::make_unique<ThreadPool>(DefaultRenderWorkers().general, false, "perlin-work");
        connectionWorker = std::make_unique<ThreadPool>(1, false, "perlin-connect");
        if (!args.headless && args.replayPath.empty() && args.server.empty() &&
            !PERLIN_ENV("PERLIN_PREVIEW")) {
            Accounts().BackfillGamertags(Clock::now());
            serverBrowser.RefreshFeatured(false);
        }
        StartAssetDownloads();
        if (!args.headless)
            BuildDiscordService();
        RegisterScreens();
        StartInitialScreen();
        renderRunning = true;
#ifdef __EMSCRIPTEN__
        RenderThreadMain();
#else
        renderThread = std::thread(&Perlin::RenderThreadMain, this);
#endif
        return true;
    }

    void Perlin::StartAssetDownloads() {
        if (!BedrockSamples::Available(options.bedrockSamplesDir))
            assets::Samples().stage = assets::Stage::Checking;
        if (!MojangFonts::Available(paths::DataDir()))
            assets::Client().stage = assets::Stage::Checking;
        workers->Submit(
            [this] {
                if (!BedrockSamples::Ensure(options.bedrockSamplesDir))
                    return;
                BlockPalette& palette = BlockPalette::Instance();
                palette.LoadVanillaDefinitions(options.bedrockSamplesDir +
                                               "/repo/metadata/vanilladata_modules/mojang-blocks.json");
                if (!palette.SequenceLoaded()) {
                    std::string table;
                    if (resources::Read(resources::path::kBlockStates, table))
                        palette.LoadServerStatesText(table, "block_states.json");
                    if (std::string versions; resources::Read(resources::path::kBlockVersions, versions))
                        palette.LoadVersionDeltas(versions);
                }
            },
            true);
        workers->Submit([this] {
            if (MojangFonts::Ensure(paths::DataDir()))
                fontsDownloaded = true;
        });
        workers->Submit([this] {
            themefonts::Ensure(paths::DataDir(), [this] {
                themeFontsDownloaded = true;
            });
        });
    }

    void Perlin::ResetLoadingForConnect() {
        loading.done = false;
        loading.startAt = {};
        loading.readyArmed = false;
        loading.chunkBase = 0;
        view.ResetForConnect();
    }

    bool Perlin::ResolveConnectTarget(std::string& host, uint16_t& port, SignalingRoute& signaling) {
        if (!args.stun.empty())
            NetherNet::SetIceServers(args.stun);
        const std::shared_ptr<friendworld::Lease>& friendLease = serverBrowser.FriendLease();
        inSingleplayer = !friendLease && pendingSingleplayer != nullptr;
        if (friendLease) {
            host = friendLease->worldName.empty() ? "friend" : friendLease->worldName;
            port = 0;
        } else if (pendingSingleplayer) {
            host = "singleplayer";
            port = 1;
        } else if (java::IsTarget(options.server)) {
            if (!java::ParseTarget(options.server, host, port)) {
                Log("java", "invalid Java server address");
                return false;
            }
        } else {
            const auto target = ParseServerTarget(options.server, args.secure);
            if (!target) {
                Log("perlin", "invalid server address '{}'", options.server);
                return false;
            }
            host = target->host;
            port = target->gamePort;
            signaling = target->signaling;
        }
        return true;
    }

    void Perlin::ConfigureSession(SignalingRoute signaling) {
        const std::shared_ptr<friendworld::Lease>& friendLease = serverBrowser.FriendLease();
        session = std::make_unique<GameSession>();
        if (!pendingSingleplayer && !friendLease && java::IsTarget(options.server)) {
            const auto version = java::VersionForTarget(options.server);
            session->SelectJavaVersion(version);
            const bool modern = version == java::Version::Release1201;

            if (modern && levelRenderer && levelRenderer->Tints().Ready()) {
                const auto& tints = levelRenderer->Tints();
                for (int id = 0; id <= UINT8_MAX; ++id) {
                    const auto name = tints.NameForId(id);
                    if (tints.IdForName(name) == id)
                        session->javaWorld.SetBiomeName(id, name);
                }
            }
        }

        if (pendingSingleplayer)
            session->SetInjectedTransport(std::move(pendingSingleplayer));
        else if (!friendLease && versionOverride.protocol > 0 && versionOverride.server == options.server)
            session->SetProtocolOverride(versionOverride.protocol, versionOverride.version);
        if (!session->IsJava())
            session->SetRecordTap(replayCtl.NewSessionTap());
        session->SetPacketHandler([this](uint32_t id, const std::vector<uint8_t>& body) {
            if (!modHost.modWantPackets.load() || body.size() > 65536)
                return;
            std::lock_guard lock(modHost.modMutex);
            if (modHost.modPackets.size() < 2000)
                modHost.modPackets.emplace_back(id, body);
        });
        session->SetPlayerName(options.playerName);
        session->SetNetherNetSignaling(signaling);
        session->SetFriendLease(friendLease);
        session->SetChunkRadius(options.renderDistance);
        session->SetMaxViewDistance(std::max(32, options.renderDistance));
        session->SetJoinOlderServers(options.joinOlderServers);
    }

    void Perlin::LoadSessionSkin() {
        auto skin = options.skin, cape = options.cape;
        const auto* active = Accounts().Active();
        const auto* edition = Accounts().ForEdition(session->IsJava());
        if (edition && active && edition->id != active->id) {
            // A linked profile stores the same local appearance on both editions.
            skin = edition->skinKnown ? edition->skin : std::string();
            cape = edition->skinKnown ? edition->cape : std::string();
        }
        SkinConfig skinConfig = MakeSkinConfig(args.skin.empty() ? skin : args.skin,
                                               args.cape.empty() ? cape : args.cape, options.skinSlim);
        if (args.slimArms) {
            skinConfig.slimArms = true;
            skinConfig.autoSlim = false;
        }
        LoadedSkin loadedSkin;
        std::string skinError;
        if (!LoadSkinConfig(skinConfig, loadedSkin, skinError)) {
            Log("perlin", "skin: {} - using the default skin", skinError);
            SetStatusHint(i18n::Tr("perlin.status.skin_failed", {skinError}));
            skinConfig.skinPath.clear();
            skinConfig.capePath.clear();
            LoadSkinConfig(skinConfig, loadedSkin, skinError);
        } else if (loadedSkin.hasSkin() || loadedSkin.hasCape()) {
            Log("perlin", "skin {}{}{}",
                (loadedSkin.hasSkin() ? skinConfig.skinPath : std::string("(default)")),
                (loadedSkin.hasCape() ? ", cape " + skinConfig.capePath : std::string()),
                (loadedSkin.slimArms ? ", slim arms" : ""));
        }
        if (session->IsJava() && edition && !edition->linkedId.empty() &&
            (loadedSkin.hasSkin() || loadedSkin.hasCape()))
            session->javaPlayer.SetLocalAppearance(true);
        session->SetSkin(std::move(loadedSkin));
    }

    void Perlin::AttachSessionAccount() {
        session->SetPackDirectory(paths::DataDir() + "/server_packs");
        ServerPacks::Instance().SetRoot(paths::DataDir() + "/server_packs_extracted");

        connectLogin = {};
        const auto* account = Accounts().ForEdition(session->IsJava());
        if (account && !account->name.empty() && (account->microsoft || args.playerName.empty()))
            session->SetPlayerName(account->name);
        if (session->IsJava()) {
            onlineThisRun = account && account->IsJava() && !args.offline;
            if (onlineThisRun)
                connectLogin = Accounts().OpenConnectLogin(account);
            return;
        }
        const auto* active = Accounts().Active();
        // Preserve ordinary Bedrock startup/CLI overrides; a linked Java selection uses
        // its independently authenticated Bedrock counterpart instead.
        onlineThisRun = !args.offline && (active && active->IsJava() ? (account && account->microsoft)
                                                                     : (options.onlineLogin || args.login));
        if (!onlineThisRun)
            return;
        if (inSingleplayer) {
            // A local join can reuse a cached Bedrock identity without starting a sign-in flow.
            session->SetEmbeddedAccountCacheKey(account && account->microsoft ? Accounts().AuthPath(*account)
                                                                              : Accounts().ActiveAuthPath());
            return;
        }
        connectLogin = Accounts().OpenConnectLogin(account);
        session->SetAccount(connectLogin.login->Native(), connectLogin.authPath);
    }

    void Perlin::StartConnectWorker(const std::string& host, uint16_t port, uint64_t gen) {
        std::vector<GameSession*> retired;
        retired.reserve(retiredSessions.size());
        for (auto& old : retiredSessions)
            retired.push_back(old.get());
        connectsInFlight++;
        const bool accepted =
            connectionWorker &&
            connectionWorker->TrySubmit([this, host, port, gen, s = session.get(), connect = connectLogin,
                                         retired = std::move(retired)] {
                struct InFlight {
                    std::atomic<int>& n;
                    ~InFlight() {
                        n--;
                    }
                } inFlight{connectsInFlight};
                std::lock_guard serial(connectWorkMutex);
                const auto current = [&] {
                    return connectGeneration.load() == gen && !s->Cancelled();
                };
                if (!current())
                    return;
                // The objects remain owned by retiredSessions while connectsInFlight is nonzero.
                // Stop transfer threads and their chunk workers before shared registries can be reused.
                for (auto* old : retired)
                    old->Retire();
                if (!current())
                    return;
                if (connect.login) {
                    const auto outcome = Accounts().SignInForConnect(
                        connect, [this, &current](const std::string& url, const std::string& code) {
                            if (!current())
                                return;
                            Log("auth", "To sign in, open {} and enter the code {}", url, code);
                            platform->ShowSignInCode(url, code);
                            SetStatusHint(i18n::Tr("perlin.status.sign_in", {url, code}));
                        });
                    if (!current())
                        return;
                    if (!outcome.signedIn) {
                        Log("auth", "sign-in failed: {}", outcome.error);
                        SetStatusHint({});
                        s->FailConnect("sign-in failed: " + outcome.error);
                        return;
                    }
                    SetStatusHint({});
                    if (s->IsJava()) {
                        auto javaLogin = std::dynamic_pointer_cast<services::JavaLogin>(connect.login);
                        if (!javaLogin || !javaLogin->Profile().Valid()) {
                            s->FailConnect("No verified Java profile");
                            return;
                        }
                        auto profile = javaLogin->Profile();
                        s->SetPlayerName(profile.name);
                        s->javaPlayer.SetProfileId(profile.uuid);
                        s->javaPlayer.SetProfileTextures(profile.textures);
                        s->javaPlayer.SetAuthorization(
                            [s, profile = std::move(profile)](const std::string& hash, std::string& error) {
                                if (!java::JoinServer(profile, hash, error))
                                    return false;

                                if (s->ServerProtocol() == 763)
                                    s->javaPlayer.PrepareChat(profile.accessToken);

                                return true;
                            });
                    }
                }
                const bool connected = s->Connect(host, port);
                if (!current()) {
                    s->Retire();
                    return;
                }
                if (connected)
                    sessionReady = true;
                else if (s->GetState() != GameSession::State::Failed)
                    s->FailConnect(s->LastError());
            });
        if (!accepted) {
            --connectsInFlight;
            session->FailConnect("connection work queue is unavailable");
        }
    }

    void Perlin::Connect() {
        ResetLoadingForConnect();
        SetStatusHint({});
        sessionReady = false;
        std::string host;
        uint16_t port = 0;
        SignalingRoute signaling;
        if (!ResolveConnectTarget(host, port, signaling))
            return;
        particleLevel = nullptr;
        const uint64_t gen = ++connectGeneration;
        if (session) {
            session->CancelConnect();
            retiredSessions.push_back(std::move(session));
        }
        replayStudio.FinishRecording("the connection was reset");
        ConfigureSession(signaling);
        // Covers direct CLI joins and retries as well as the server browser.
        if (!inSingleplayer) {
            auto error = Accounts().EditionError(session->IsJava());
            if (!error.empty()) {
                Log("accounts", "{}", error);
                session->FailConnect(error);
                return;
            }
        }
        LoadSessionSkin();
        AttachSessionAccount();
        StartConnectWorker(host, port, gen);
    }

    void Perlin::CaptureCursor(bool captured) {
        platform->SetCursorCaptured(captured);
    }

    void Perlin::OpenUrl(const std::string& url) {
        if (platform)
            platform->OpenUrl(url);
    }

    bool Perlin::PickFile(const char* kind) {
        return platform && platform->PickFile(kind);
    }

    void Perlin::SetStatusHint(const std::string& text) {
        std::lock_guard lock(statusMutex);
        statusHint = text;
    }

    void Perlin::VibrateBlockBroken() {
        if (options.padVibration && platform && input.PadConnected())
            platform->Vibrate(24);
    }

    void Perlin::StopRenderThread() {
        replayStudio.FinishRecording("the game closed");
        renderRunning = false;
        if (renderThread.joinable())
            renderThread.join();
        modHost.modLive = nullptr;
        modHost.modLevel = nullptr;
        modHost.modHud = nullptr;
    }

    void Perlin::StopServices() {
        appServices.Stop();
        mods::ModManager::Instance().Stop();
        tasks.Shutdown();
    }

    void Perlin::OnBackground() {
        options.Save();
    }

    void Perlin::Shutdown() {
        controlBridge.Stop();
        StopRenderThread();
        if (session)
            session->CancelConnect();
        for (auto& old : retiredSessions)
            old->CancelConnect();
        StopServices();
        if (connectionWorker)
            connectionWorker->Stop();
        if (workers)
            workers->Stop();
        if (session)
            session->Retire();
        for (auto& old : retiredSessions)
            old->Retire();
        options.Save();
    }

    void Perlin::TakeScreenshot() {
        const std::string dir = paths::DataDir() + "/screenshots";
        paths::EnsureDir(dir);
        const std::time_t now = std::time(nullptr);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H.%M.%S", std::localtime(&now));
        renderer->RequestScreenshot(dir + "/" + stamp + ".bmp");
    }

    void Perlin::JoinWorld(const screen::WorldLaunch& world) {
        title.worldMessage.clear();
        if (!world.fresh && screen::IsLegacyExternalWorld(std::filesystem::path(paths::DataDir()) /
                                                          "singleplayer" / "worlds" / world.folder)) {
            title.worldMessage = screen::kLegacyWorldMessage;
            titleScreen.signature.clear();
            return;
        }
#ifndef PERLIN_SINGLEPLAYER
        title.worldMessage = "Perlite is not included in this build.";
        titleScreen.signature.clear();
        return;
#endif
        const auto quoted = [](const std::string& text) {
            std::string out = "\"";
            for (const unsigned char c : text) {
                if (c == '"' || c == '\\')
                    out += '\\';
                if (c < 0x20) {
                    char esc[8];
                    std::snprintf(esc, sizeof esc, "\\u%04x", c);
                    out += esc;
                    continue;
                }
                out += static_cast<char>(c);
            }
            return out + "\"";
        };
        const std::string dir = paths::DataDir() + "/singleplayer";
        std::string extra =
            ",\"world_folder\":" + quoted(world.folder) + ",\"level_name\":" + quoted(world.name);
        uint64_t seed = 0;
        int mode = -1;
        if (world.fresh) {
            extra += ",\"difficulty\":" + std::to_string(std::clamp(world.difficulty, 0, 3));
            extra += std::string(",\"allow_cheats\":") + (world.cheats ? "true" : "false");
            extra += std::string(",\"bonus_chest\":") + (world.bonusChest ? "true" : "false");
            if (world.hardcore)
                extra += ",\"hardcore\":true";
            if (world.flat && !world.flatLayers.empty())
                extra += ",\"flat_layers\":\"" + world.flatLayers + "\"";
            extra += std::string(",\"generate_structures\":") + (world.structures ? "true" : "false");
            extra += std::string(",\"generator\":") + (world.flat ? "\"flat\"" : "\"vanilla\"");
            if (!world.seedText.empty()) {
                extra += ",\"seed_text\":" + quoted(world.seedText);
            } else {
                // a blank seed is a random one, as the game picks it
                std::random_device rd;
                do
                    seed = ((static_cast<uint64_t>(rd()) << 32) | rd()) & 0x7FFFFFFFFFFFFFFFull;
                while (seed == 0);
            }
            mode = world.gameMode;
        }
        worldIconPath = dir + "/worlds/" + world.folder + "/world_icon.jpeg";
        worldIconStage = 1;
        worldIconReadyAt = {};
        JoinSingleplayer(dir, seed, mode, true, extra);
    }

    void Perlin::UpdateWorldIcon() {
        // 2: the HUD is hidden; the capture waits two frames so no screen built with the HUD is still drawn
        if (worldIconStage >= 2 && worldIconStage < 4) {
            worldIconStage++;
            return;
        }
        if (worldIconStage == 4) {
            worldIconStage = 5;
            RequestWorldIcon();
            return;
        }
        if (worldIconStage == 5) {
            options.showHud = worldIconHud;
            worldIconStage = 6;
            return;
        }
        if (worldIconStage != 1 || !inSingleplayer || !sessionReady || !renderer || WorldCovered() ||
            screens.AnyCoveringOpen() || chat.IsOpen()) {
            if (worldIconStage == 1 && (!sessionReady || WorldCovered()))
                worldIconReadyAt = {};
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (worldIconReadyAt == std::chrono::steady_clock::time_point{})
            worldIconReadyAt = now;
        if (now - worldIconReadyAt < std::chrono::seconds(4))
            return;
        worldIconHud = options.showHud;
        options.showHud = false;
        worldIconStage = 2;
    }

    // a frame without the HUD and hand, cropped to 16:9 and kept as the world's JPEG preview
    void Perlin::RequestWorldIcon() {
        const std::string path = worldIconPath;
        renderer->RequestFrameCapture(
            [path](uint32_t w, uint32_t h, uint32_t pitch, const uint8_t* bgra, bool) {
                if (!w || !h || !bgra)
                    return;
                uint32_t cw = w, ch = w * 9 / 16;
                if (ch > h) {
                    ch = h;
                    cw = h * 16 / 9;
                }
                const uint32_t x0 = (w - cw) / 2, y0 = (h - ch) / 2;
                constexpr uint32_t kOutW = 384, kOutH = 216;
                std::vector<uint8_t> rgb(static_cast<size_t>(kOutW) * kOutH * 3);
                for (uint32_t y = 0; y < kOutH; y++)
                    for (uint32_t x = 0; x < kOutW; x++) {
                        // box filter over the source pixels this output pixel covers
                        const uint32_t sx0 = x0 + x * cw / kOutW,
                                       sx1 = std::max(sx0 + 1, x0 + (x + 1) * cw / kOutW);
                        const uint32_t sy0 = y0 + y * ch / kOutH,
                                       sy1 = std::max(sy0 + 1, y0 + (y + 1) * ch / kOutH);
                        uint32_t sum[3] = {0, 0, 0}, n = 0;
                        for (uint32_t sy = sy0; sy < sy1 && sy < h; sy++)
                            for (uint32_t sx = sx0; sx < sx1 && sx < w; sx++, n++) {
                                const uint8_t* p =
                                    bgra + static_cast<size_t>(sy) * pitch + static_cast<size_t>(sx) * 4;
                                sum[0] += p[2];
                                sum[1] += p[1];
                                sum[2] += p[0];
                            }
                        uint8_t* o = &rgb[(static_cast<size_t>(y) * kOutW + x) * 3];
                        for (int c = 0; c < 3; c++)
                            o[c] = static_cast<uint8_t>(n ? sum[c] / n : 0);
                    }
                const std::string temp = path + ".tmp";
                if (stbi_write_jpg(temp.c_str(), kOutW, kOutH, 3, rgb.data(), 90)) {
                    std::error_code ec;
                    std::filesystem::rename(temp, path, ec);
                }
            });
    }

    void Perlin::RejoinConnection() {
        if (!inSingleplayer) {
            Connect();
            return;
        }
#ifdef PERLIN_SINGLEPLAYER
        // A loopback transport is single-use. Never route a local retry through
        // the remote server address or the Microsoft authentication flow.
        if (connectsInFlight.load() != 0 || (session && session->Transferring()))
            return;
        if (session)
            session->Disconnect();
        const auto launch = localLaunch;
        JoinSingleplayer(launch.dir, launch.seed, launch.mode, launch.persistent, launch.extra);
#endif
    }

    void Perlin::JoinSingleplayer(const std::string& worldDir, uint64_t seed, int gameMode, bool persistent,
                                  const std::string& extraConfig) {
#ifdef PERLIN_SINGLEPLAYER
        serverBrowser.ReleaseFriendLease();
        localLaunch = {worldDir, extraConfig, seed, gameMode, persistent};
        SetStatusHint({});
        if (!singleplayerServer)
            singleplayerServer = std::make_unique<EmbeddedServer>();
        if (!singleplayerServer->Running()) {
            const std::string dir = worldDir.empty() ? paths::DataDir() + "/singleplayer" : worldDir;
            paths::EnsureDir(dir);

            for (const char* name : {resources::path::kBlockStates, resources::path::kBlockDestroy,
                                     resources::path::kExtraItems}) {
                std::string bytes;
                const std::string path = dir + "/" + std::filesystem::path(name).filename().string();
                std::error_code ec;
                if (resources::Read(name, bytes) && (!std::filesystem::exists(path, ec) ||
                                                     std::filesystem::file_size(path, ec) != bytes.size()))
                    std::ofstream(path, std::ios::binary) << bytes;
            }

            const unsigned genThreads = WorkerOverride(std::getenv("PERLIN_GENERATION_THREADS"),
                                                       DefaultRenderWorkers().generation, 1, 64);
            const std::string threads = "\"max_threads\":" + std::to_string(genThreads);
            std::string extra;
            if (seed)
                extra += ",\"seed\":" + std::to_string(static_cast<int64_t>(seed & 0x7FFFFFFFFFFFFFFFull));
            if (gameMode >= 0)
                extra += ",\"gamemode\":" + std::to_string(gameMode);
            if (!persistent)
                extra += ",\"world_storage\":\"none\"";
            extra += extraConfig;
            // The embedding host supplies only enabled, approved server mods, never a remote server.
            const std::string config =
                "{" + threads + extra +
                ",\"max_view_distance\":0,\"block_data_dir\":" + json::Value(dir).Dump() +
                ",\"host_plugins\":" + mods::ModManager::Instance().LocalServerPluginsJson() + "}";
            // World load and plugin initialization run on the local server thread.
            singleplayerServer->StartAsync(dir, config);
        }
        pendingSingleplayer = singleplayerServer->Connect();
        if (!pendingSingleplayer) {
            ++connectGeneration;
            ResetLoadingForConnect();
            SetStatusHint("Singleplayer could not open a connection.");
            inSingleplayer = true;
            sessionReady = false;
            if (session) {
                session->CancelConnect();
                retiredSessions.push_back(std::move(session));
            }
            session = std::make_unique<GameSession>();
            session->FailConnect("local server could not open a connection");
            titleScreen.active = false;
            return;
        }
        titleScreen.active = false;
        Connect();
#else
        SetStatusHint("This build has no singleplayer: it was built with PERLIN_SINGLEPLAYER=OFF.");
#endif
    }
}
