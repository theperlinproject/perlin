#include "client/application/ClientApplication.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/storage/LegacyWorld.hpp"
#include "util/JsonText.hpp"
#include "util/Paths.hpp"
#include "util/RenderWorkerBudget.hpp"
#include "util/ThreadPool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <random>
#include <stb_image_write.h>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    void ClientApplication::joinWorld(const screen::WorldLaunch& world, const std::string& root) {
        title.worldMessage.clear();
        const std::string dir = root.empty() ? paths::DataDir() + "/singleplayer" : root;
        if (!world.fresh &&
            screen::IsLegacyExternalWorld(std::filesystem::path(dir) / "worlds" / world.folder)) {
            title.worldMessage = screen::kLegacyWorldMessage;
            titleScreen.signature.clear();
            return;
        }
#ifndef PERLIN_SINGLEPLAYER
        title.worldMessage = "Perlite is not included in this build.";
        titleScreen.signature.clear();
        return;
#endif
        std::string extra =
            ",\"world_folder\":" + json::Quote(world.folder) + ",\"level_name\":" + json::Quote(world.name);
        uint64_t seed = 0;
        int mode = -1;
        if (world.fresh) {
            extra += ",\"difficulty\":" + std::to_string(std::clamp(world.difficulty, 0, 3));
            extra += std::string(",\"allow_cheats\":") + (world.cheats ? "true" : "false");
            extra += std::string(",\"bonus_chest\":") + (world.bonusChest ? "true" : "false");
            if (world.hardcore)
                extra += ",\"hardcore\":true";
            if (world.flat && !world.flatLayers.empty())
                extra += ",\"flat_layers\":" + json::Quote(world.flatLayers);
            extra += std::string(",\"generate_structures\":") + (world.structures ? "true" : "false");
            extra += std::string(",\"generator\":") + (world.flat ? "\"flat\"" : "\"vanilla\"");
            if (!world.seedText.empty()) {
                extra += ",\"seed_text\":" + json::Quote(world.seedText);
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
        worldIcon.Start(options.showHud);
        joinSingleplayer(dir, seed, mode, true, extra);
    }

    void ClientApplication::updateWorldIcon() {
        if (!worldIcon.Active())
            return;
        const bool ready = OwnedSession() && !worldCovered();
        const bool obstructed =
            !ready || !inSingleplayer || !renderer || screens.AnyCoveringOpen() || chat.IsOpen();
        if (worldIcon.Advance(Clock::now(), ready, obstructed, options.showHud))
            requestWorldIcon();
    }

    // a frame without the HUD and hand, cropped to 16:9 and kept as the world's JPEG preview
    void ClientApplication::requestWorldIcon() {
        renderer->RequestFrameCapture(
            [this, path = worldIconPath](uint32_t w, uint32_t h, uint32_t pitch, const uint8_t* bgra, bool) {
                if (!w || !h || !bgra)
                    return;
                const auto save = [path, rgb = WorldIconPixels(bgra, w, h, pitch)] {
                    const std::string temp = path + ".tmp";
                    if (stbi_write_jpg(temp.c_str(), kWorldIconWidth, kWorldIconHeight, 3, rgb.data(), 90)) {
                        std::error_code ec;
                        std::filesystem::rename(temp, path, ec);
                    }
                };
                if (!tasks.Run(save))
                    save();
            });
    }

    void ClientApplication::rejoinConnection() {
        if (!inSingleplayer) {
            connect();
            return;
        }
#ifdef PERLIN_SINGLEPLAYER
        // A loopback transport is single-use. Never route a local retry through
        // the remote server address or the Microsoft authentication flow.
        if (connectsInFlight.load() != 0 || (session && session->Connection().transferring))
            return;
        if (session)
            session->Disconnect();
        const auto launch = localLaunch;
        joinSingleplayer(launch.dir, launch.seed, launch.mode, launch.persistent, launch.extra);
#endif
    }

#ifdef PERLIN_SINGLEPLAYER
    namespace {
        unsigned TerrainWorkers(unsigned poolSize) {
            unsigned count = DefaultRenderWorkers().generation;
            // Each generation job yields to queued meshes after one chunk. Let terrain use half
            // the mesh slots on desktop without adding threads to the shared world pool.
            if (platform::kDesktop && poolSize > count)
                count = std::min(8u, count + (poolSize - count) / 2);
            return WorkerOverride(std::getenv("PERLIN_GENERATION_THREADS"), count, 1, 64);
        }
    }
#endif

    unsigned ClientApplication::generationThreads() {
#ifdef PERLIN_SINGLEPLAYER
        return TerrainWorkers(0);
#else
        return 0;
#endif
    }

    void ClientApplication::joinSingleplayer(const std::string& worldDir, uint64_t seed, int gameMode,
                                             bool persistent, const std::string& extraConfig) {
#ifdef PERLIN_SINGLEPLAYER
        serverBrowser.ReleaseFriendLease();
        localLaunch = {worldDir, extraConfig, seed, gameMode, persistent};
        setStatusHint({});
        if (!singleplayerServer.Running()) {
            const std::string dir = worldDir.empty() ? paths::DataDir() + "/singleplayer" : worldDir;
            paths::EnsureDir(dir);
            const std::string threads =
                "\"max_threads\":" +
                std::to_string(TerrainWorkers(static_cast<unsigned>(worldWorkers->Size())));
            std::string extra;
            if (seed)
                extra += ",\"seed\":" + std::to_string(static_cast<int64_t>(seed & 0x7FFFFFFFFFFFFFFFull));
            if (gameMode >= 0)
                extra += ",\"gamemode\":" + std::to_string(gameMode);
            if (!persistent)
                extra += ",\"world_storage\":\"none\"";
            extra += extraConfig;
            // The embedding host supplies only enabled, approved server mods, never a remote server.
            const std::string config = "{" + threads + extra + ",\"max_view_distance\":0,\"host_plugins\":" +
                                       mods::ModManager::Instance().LocalServerPluginsJson() + "}";
            singleplayerServer.StartAsync(dir, config, *worldWorkers);
        }
        pendingSingleplayer = singleplayerServer.Connect();
        if (!pendingSingleplayer) {
            ++connectGeneration;
            resetLoadingForConnect();
            setStatusHint("Singleplayer could not open a connection.");
            inSingleplayer = true;
            sessionReady = false;
            if (session) {
                session->Connection().Cancel();
                retiredSessions.push_back(std::move(session));
            }
            session = std::make_unique<bedrock::GameSession>();
            session->Connection().Fail("local server could not open a connection");
            titleScreen.active = false;
            return;
        }
        titleScreen.active = false;
        connect();
#else
        setStatusHint("This build has no singleplayer: it was built with PERLIN_SINGLEPLAYER=OFF.");
#endif
    }
}
