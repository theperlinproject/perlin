#include "client/systems/gfx/CloudMask.hpp"
#include "client/systems/renderer/chunk/DirtyMeshColumns.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/ThreadPool.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/AndroidFrameBudget.hpp"
#include "util/Platform.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/resources/ClientAssets.hpp"
#include "util/PerformancePolicy.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/resources/BedrockSamples.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/ui/Crosshair.hpp"
#include <iostream>
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "util/Paths.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>
#include "util/Log.hpp"

namespace perlin {
    namespace {
        constexpr auto kAssetRetry = std::chrono::seconds(1);

        std::string ReadText(const std::string& path) {
            std::ifstream file(path, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(file)), {});
        }

    }

    LevelRenderer::LevelRenderer(RenderContext& context, const Options& options, ThreadPool& workers)
        : context(context), options(options), lightRegistry(LightRegistry::Instance()), workers(workers) {
        blocks->SetFancy(options.fancyGraphics);
        BlockLibrary::SetLiveTilePx(blocks->OwnTilePx());
        const auto policy = DefaultRenderWorkers();
        const unsigned threads = MeshThreads();
        meshThreads = threads;
        maxInFlight = MeshJobsInFlight(threads, 0.0, 0.0, platform::kMobile);
        const size_t mostInFlight = MeshJobsInFlight(threads, 1000.0, 1.0, platform::kMobile);
        overflow.reserve(mostInFlight + 3);
        // Retain more reusable working memory on large machines, not more
        // simultaneously executing jobs. Low-end/mobile devices keep a small cap.
        const unsigned cores = HardwareThreads();
        unsigned defaultMiB = platform::kMobile || cores <= 4 ? 16u : cores <= 8 ? 48u : 96u;
#ifdef __ANDROID__
        if (platform::LowMemoryAndroid())
            defaultMiB = 8;
#endif
        const unsigned poolMiB = WorkerOverride(PERLIN_ENV("PERLIN_MESH_CACHE_MIB"), defaultMiB, 0, 512);
        meshObjects =
            std::make_unique<ReusableObjectPool<Tessellator>>(mostInFlight + 2, size_t(poolMiB) << 20);
        reuseBudget = size_t(poolMiB) << 20;
        reuseColumns = poolMiB ? std::clamp<size_t>(poolMiB, 16, 128) : 0;
        reuseCache.reserve(reuseColumns);
        uploadBytes =
            static_cast<uint64_t>(WorkerOverride(PERLIN_ENV("PERLIN_MESH_UPLOAD_MIB"),
                                                 static_cast<unsigned>(policy.uploadBytes >> 20), 1, 128))
            << 20;
        Log("render", "mesh workers {}, decode helpers {}, generation {}, in-flight {}, upload {} MiB/frame",
            threads, policy.decode, policy.generation, maxInFlight, uploadBytes >> 20);
    }

    unsigned LevelRenderer::MeshThreads() {
        return WorkerOverride(PERLIN_ENV("PERLIN_MESH_THREADS"), DefaultRenderWorkers().mesh, 1, 64);
    }

    LevelRenderer::~LevelRenderer() {
        Stop();
    }

    void LevelRenderer::Stop() {
        stopping = true;
        meshJobsOutstanding->Wait();
        // The light rules outlive this renderer, and light workers may still ask them.
        if (std::exchange(lightingConfigured, false))
            lightRegistry.SetDerivedOpacity({});
    }

    std::future<LevelRenderer::AssetLoad> LevelRenderer::ReleaseAssetJob() {
        return std::move(assetJob.valid() ? assetJob : previousAssetJob);
    }

    void LevelRenderer::FollowAssetJob(std::future<AssetLoad> job) {
        previousAssetJob = std::move(job);
    }

    LevelRenderer::LightingAssets LevelRenderer::ReadLighting(const std::string& packDir,
                                                              const std::string& blocksDir) {
        const std::string path = packDir + "/light.json";
        std::string rules = ReadText(path);
        if (rules.empty()) {
            rules = resources::ReadRequiredText(resources::path::kLight);
            if (!rules.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(packDir, ec);
                std::ofstream(path, std::ios::binary) << rules;
            }
        }
        return {std::move(rules), LightRegistry::ReadBehaviorPack(blocksDir)};
    }

    void LevelRenderer::ConfigureLighting(LightingAssets assets) {
        LightRegistry& registry = lightRegistry;
        if (!assets.rules.empty())
            registry.LoadRules(assets.rules);
        registry.ApplyBehaviorPack(std::move(assets.pack));

        registry.SetDerivedOpacity([this](uint16_t id) {
            return BlockLightOpacity(*LiveBlocks(), id);
        });
        registry.SetOcclusion([](uint16_t id, FaceOcclusion& out) {
            return BlockFaceOcclusion(id, out);
        });
        lightingConfigured = true;
    }

    void LevelRenderer::LoadSkyTextures() {
        if (skyTexturesLoaded)
            return;
        const std::string root = options.bedrockSamplesDir + "/repo/resource_pack/";
        auto& pack = TexturePack::Instance();
        auto& serverPacks = ServerPacks::Instance();

        if (!crosshairLoaded) {
            const auto loadOverride = [&](const char* file, Texture& out,
                                          TexturePack::Match* match = nullptr) {
                for (const std::string& dir : serverPacks.Directories())
                    if (LoadTexture(dir + "/" + file, out) && out.width > 0)
                        return true;
                return pack.LoadCandidates({file}, out, match) && out.width > 0;
            };
            TexturePack::Match crossMatch{};
            Texture cross, track, fill, ready, bedrock;
            const std::string javaAssets = clientassets::Directory(paths::DataDir()) + "/";
            Texture icons;
            if (loadOverride("textures/ui/cross_hair.png", cross, &crossMatch)) {
                bedrock = cross;
            } else if (loadOverride("textures/gui/icons.png", icons)) {
                cross = bedrock = ui::BedrockCursorFromIcons(icons);
            } else {
                LoadTexture(javaAssets + "crosshair.png", cross);
                if ((!LoadTexture(root + "textures/ui/cross_hair.png", bedrock) || bedrock.width <= 0) &&
                    LoadTexture(root + "textures/gui/icons.png", icons))
                    bedrock = ui::BedrockCursorFromIcons(icons);
            }
            if (!loadOverride("textures/ui/attack_track.png", track))
                LoadTexture(javaAssets + "attack_track.png", track);
            if (!loadOverride("textures/ui/attack_fill.png", fill))
                LoadTexture(javaAssets + "attack_fill.png", fill);
            if (!loadOverride("textures/ui/attack_ready.png", ready))
                LoadTexture(javaAssets + "attack_ready.png", ready);
            context.UploadCrosshair(ui::CursorAtlas(cross, track, fill, ready, bedrock));
            javaCrosshair = crossMatch.java;
            crosshairLoaded = true;
        }
        if (skyJob.valid()) {
            skyAwaitsJob = true;
            return;
        }
        skyJob = std::async(std::launch::async, [root, dirs = serverPacks.Directories(), epoch = assetEpoch,
                                                 prioritize = fastBuild] {
            if (!prioritize)
                LowerThreadPriority();
            SkyLoad sky = ReadSky(root, dirs);
            sky.epoch = epoch;
            return sky;
        });
    }

    LevelRenderer::SkyLoad LevelRenderer::ReadSky(const std::string& root,
                                                  const std::vector<std::string>& serverDirs) {
        const auto load = [&](const char* file, Texture& out) {
            for (const std::string& dir : serverDirs)
                if (LoadTexture(dir + "/" + file, out) && out.width > 0)
                    return true;
            if (TexturePack::Instance().Load(file, out))
                return true;
            return LoadTexture(root + file, out);
        };
        SkyLoad sky;
        if (!load("textures/environment/sun.png", sky.sun) ||
            !load("textures/environment/moon_phases.png", sky.moon) ||
            !load("textures/environment/clouds.png", sky.clouds))
            return sky;
        // Keep both masks for live style switches. Java samples alpha, Bedrock samples red.
        ConvertCloudMasks(sky.clouds.pixels);
        sky.custom = sky::Load(serverDirs);
        sky.hasEndSky = load("end_sky.png", sky.endSky);
        sky.complete = true;
        return sky;
    }

    void LevelRenderer::FinishSkyTextures() {
        // A large sky takes over 100 MB, so each frame sends one texture.
        if (skyUploaded < customSky.textures.size()) {
            context.UploadCustomSkyTexture(skyUploaded, customSky.textures[skyUploaded]);
            customSky.textures[skyUploaded++] = {};
            return;
        }
        if (!skyJob.valid() || skyJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        SkyLoad sky = skyJob.get();
        if (sky.epoch != assetEpoch) {
            if (std::exchange(skyAwaitsJob, false))
                LoadSkyTextures();
            return;
        }
        if (!sky.complete)
            return;
        context.UploadSkyTextures(sky.sun, sky.moon, sky.clouds);
        customSky = std::move(sky.custom);
        context.ResizeCustomSky(customSky.textures.size());
        skyUploaded = 0;
        if (sky.hasEndSky)
            context.UploadEndSkyTexture(sky.endSky);
        skyTexturesLoaded = true;
    }

    void LevelRenderer::InvalidateMeshes(bool keepVisible) {
        lightRegistry.Invalidate();
        MesherInvalidateCaches();
        meshKey.clear();
        inFlight.clear();
        generation++;
        DropReuse(nullptr);
        DiscardMeshes();
        pendingUploads.clear();
        if (!keepVisible) {
            context.ClearChunkMeshes();
            shown.clear();
        }
        localEdits.clear();
        wantKey.clear();
        demandView = {};
        queue.clear();
        queueHead = 0;
        queueForce = true;
    }

    bool LevelRenderer::AssetsCurrent() const {
        return (atlasUploaded || uploadedTiles == 0) && !assetsStale && !assetJob.valid() &&
               !serverPackReloadPending && builtForPacks == ServerPacks::Instance().Generation();
    }

    void LevelRenderer::ReloadResources(bool packsOpened) {
        deferVanilla = false;
        assetsStale = true;
        texturePackOpened = packsOpened;
        assetEpoch++;
        ServerBlocks::Instance().Requeue();
        texturePackResolved = false;
        lastAssetAttempt = {};
        crosshairLoaded = false;
        skyTexturesLoaded = false;
        skyAwaitsJob = false;
    }

    void LevelRenderer::ReloadAssetsIfNeeded(bool worldRequested) {
        FinishSkyTextures();
        auto& texturePack = TexturePack::Instance();
        const auto seed = options.BetaRendering() ? options.betaSeed : std::nullopt;
        if (seed != betaTintSeed) {
            betaTintSeed = seed;
            ReloadResources(true);
        }
        if (deferVanilla) {
            if (!worldRequested)
                return;
            deferVanilla = false;
            texturePackOpened = options.texturePacks.empty() && !texturePack.Active();
        }
        ServerBlocks& serverBlocks = ServerBlocks::Instance();
        const ServerPacks& serverPacks = ServerPacks::Instance();
        if (retiredBlocks && std::chrono::steady_clock::now() - retiredAt > std::chrono::seconds(10)) {
            std::shared_ptr<BlockLibrary> oldBlocks;
            std::shared_ptr<BiomeTints> oldTints;
            {
                std::lock_guard lock(libraryMutex);
                oldBlocks = std::move(retiredBlocks);
                oldTints = std::move(retiredTints);
            }
            std::thread([blocksGone = std::move(oldBlocks), tintsGone = std::move(oldTints)]() mutable {
                LowerThreadPriority();
                blocksGone.reset();
                tintsGone.reset();
            }).detach();
        }
        if (const uint32_t packs = serverPacks.Generation(); !serverPackGenerationKnown) {
            serverPackGeneration = packs;
            serverPackGenerationKnown = true;
        } else if (packs != serverPackGeneration) {
            serverPackGeneration = packs;
            serverPacksChangedAt = std::chrono::steady_clock::now();
            serverPackReloadPending = true;
        }

        // A mounted batch is ready to build while the loading screen is waiting for its atlas.
        if (serverPackReloadPending && !serverPacks.Mounting() &&
            (fastBuild ||
             std::chrono::steady_clock::now() - serverPacksChangedAt > std::chrono::milliseconds(300))) {
            serverPackReloadPending = false;
            Log("packs", "server packs changed: reloading block textures");
            ReloadResources();
        }
        const bool complete =
            !assetsStale && !assetJob.valid() && atlasUploaded && blocks->Complete() && biomeTints->Ready();
        if (complete) {

            const auto now = std::chrono::steady_clock::now();

            const bool packsSettling = serverPackReloadPending || serverPacks.Mounting();
            const bool wantCustomBuild =
                !packsSettling && serverBlocks.Pending() &&
                (fastBuild || now - lastCustomBuild >= std::chrono::milliseconds(60)) &&
                blocks->PrepareCustom(options.bedrockSamplesDir + "/repo/resource_pack");
            // ApplyCustom grows the live appearance table, geometry and atlas
            // that mesh workers read without a lock. Running it while workers
            // are meshing corrupted memory and crashed on servers with many
            // custom blocks, so stop dispatching and wait for them to drain.
            if (wantCustomBuild && meshJobsOutstanding->Pending() > 0) {
                customBuildDraining = true;
            } else if (wantCustomBuild) {
                customBuildDraining = false;
                lastCustomBuild = now;
                const double budget = platform::CustomBlockBudgetMs(fastBuild);
                if (blocks->ApplyCustom(options.bedrockSamplesDir + "/repo/resource_pack", budget) &&
                    blocks->TilesLoaded() > uploadedTiles) {
                    const int tiles = blocks->TilesLoaded();
                    if (!context.AppendAtlasTiles(blocks->AtlasPixels().data(), BlockLibrary::TilePx(),
                                                  uploadedTiles, tiles))
                        context.UploadAtlas(blocks->AtlasPixels().data(), BlockLibrary::TilePx(), tiles);
                    uploadedTiles = tiles;
                }
                // Behind the loading screen the workers stay free until every block is built. Each slice
                // had to wait for the chunks that were handed out after the one before, and those had to
                // be built again.
                customBuildDraining = fastBuild && serverBlocks.Pending();
            } else {
                customBuildDraining = false;
            }
            RemeshWaiting();
            return;
        }

        const std::string packDir = options.resourcePackDir + "/Perlin";
        const std::string vanillaDir = options.bedrockSamplesDir + "/repo/resource_pack";
        bool blocksOk = false, tintsOk = false;
        if (assetJob.valid()) {
            if (assetJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            AssetLoad result = assetJob.get();
            Log("startup", "asset pass: blocks {} ms, tints {} ms (in the background)", result.blocksMs,
                result.tintsMs);
            if (PERLIN_ENV("PERLIN_PREVIEW"))
                Log("preview", "blocksOk={} tintsOk={}", result.blocksOk, result.tintsOk);

            if (stagedEpoch != assetEpoch || !result.blocksOk) {
                if (stagedEpoch != assetEpoch) {
                    stagedBlocks.reset();
                    stagedTints.reset();
                }
                serverBlocks.Requeue();
                lastAssetAttempt = {};
                return;
            }
            {
                std::lock_guard lock(libraryMutex);
                retiredBlocks = std::exchange(blocks, std::move(stagedBlocks));
                retiredTints = std::exchange(biomeTints, std::move(stagedTints));
                retiredAt = std::chrono::steady_clock::now();
            }
            BlockLibrary::SetLiveTilePx(blocks->OwnTilePx());
            builtForPacks = stagedPacks;
            atlasLayoutChanged = true;

            serverBlocks.TakeWaitingChunks();
            if (onLibrarySwap)
                onLibrarySwap(blocks.get());
            assetsStale = false;
            atlasUploaded = false;
            tintsWereReady = false;
            uploadedTiles = 0;
            blocksOk = true;
            tintsOk = result.tintsOk;
            if (!lightingConfigured)
                ConfigureLighting(std::move(result.lighting));
        } else if (!assetsStale && blocks->Complete()) {

            blocksOk = true;
            tintsOk = biomeTints->EnsureLoaded(vanillaDir, serverPacks.HasServerPacks());
        } else {
            if (previousAssetJob.valid()) {
                if (previousAssetJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                    return;
                previousAssetJob = std::future<AssetLoad>();
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - lastAssetAttempt < kAssetRetry)
                return;
            lastAssetAttempt = now;
            if (!BedrockSamples::Available(options.bedrockSamplesDir)) {
                if (PERLIN_ENV("PERLIN_PREVIEW"))
                    Log("preview", "samples not available at {}", options.bedrockSamplesDir);
                return;
            }
            if (!texturePackResolved) {
                texturePackResolved = true;
                if (!texturePackOpened) {
                    std::string error;
                    texturePack.OpenStack(paths::DataDir() + "/texturepacks", options.texturePacks, error);
                    if (!error.empty())
                        Log("textures", "{} (using default textures)", error);
                }
                texturePackOpened = false;
                BlockLibrary::SetMaxTiles(context.MaxAtlasTiles(BlockLibrary::TilePx()));
                stagedBlocks.reset();
            }
            LoadSkyTextures();
            if (!stagedBlocks || stagedEpoch != assetEpoch) {
                stagedBlocks = std::make_shared<BlockLibrary>();
                stagedBlocks->SetFancy(options.fancyGraphics);
                stagedBlocks->SetTexturePack(texturePack.Active(), context.VanillaTilePixels());
                stagedBlocks->SetGlassMode(blocks->GlassMode());
                stagedBlocks->SetBetterGrass(blocks->BetterGrass());
                stagedTints = std::make_shared<BiomeTints>();
                if (betaTintSeed)
                    stagedTints->SetBetaSeed(*betaTintSeed);
                stagedEpoch = assetEpoch;
                stagedPacks = serverPacks.Generation();
                serverBlocks.Requeue();
            }

            const bool hasServerPacks = serverPacks.HasServerPacks();
            assetJob = std::async(
                std::launch::async,
                [lib = stagedBlocks, tints = stagedTints, packDir, vanillaDir, hasServerPacks,
                 prioritize = fastBuild, needLighting = !lightingConfigured,
                 blocksDir = options.bedrockSamplesDir + "/repo/behavior_pack/blocks"] {
                    if (!prioritize)
                        LowerThreadPriority();
                    AssetLoad r;
                    const auto t0 = std::chrono::steady_clock::now();
                    r.blocksOk = lib->EnsureLoaded(packDir, vanillaDir);

                    if (r.blocksOk)
                        lib->ApplyCustom(vanillaDir);
                    const auto t1 = std::chrono::steady_clock::now();
                    r.tintsOk = r.blocksOk && tints->EnsureLoaded(vanillaDir, hasServerPacks);
                    const auto t2 = std::chrono::steady_clock::now();
                    r.blocksMs = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
                    r.tintsMs = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
                    if (r.blocksOk && needLighting)
                        r.lighting = ReadLighting(packDir, blocksDir);
                    return r;
                });
            return;
        }
        if (!blocksOk)
            return;

        const bool upload = !atlasUploaded || blocks->TilesLoaded() > uploadedTiles;
        if (!upload && !(tintsOk && !tintsWereReady))
            return;

        // Late biome tints change meshed vertex colors, not the source tile images.
        tintsWereReady = tintsOk;
        if (upload) {
            const int tiles = blocks->TilesLoaded();
            const int tilePx = BlockLibrary::TilePx();
            const auto* pixels = blocks->AtlasPixels().data();
            int end = tiles;
#ifdef __ANDROID__
            // Only stage the cold atlas. A hot replacement must remain atomic for existing meshes.
            if (firstAtlas && platform::LowMemoryAndroid() && options.shaderPack.empty())
                end = platform::AtlasBatchEnd(uploadedTiles, tiles, tilePx);
#endif
            if (firstAtlas && uploadedTiles > 0) {
                if (!context.AppendAtlasTiles(pixels, tilePx, uploadedTiles, end)) {
                    context.UploadAtlas(pixels, tilePx, tiles);
                    end = tiles;
                }
            } else if (end < tiles) {
                context.UploadAtlasPrefix(pixels, tilePx, end, tiles);
            } else {
                context.UploadAtlas(pixels, tilePx, tiles);
            }
            uploadedTiles = end;
            if (end < tiles)
                return;
            firstAtlas = false;
            atlasUploaded = true;
        }
        InvalidateMeshes(!std::exchange(atlasLayoutChanged, false));
    }

}
