#include "client/systems/renderer/chunk/DirtyMeshColumns.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/ThreadPool.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "util/PerformancePolicy.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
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

    LevelRenderer::LevelRenderer(RenderContext& context, const Options& options)
        : context(context), options(options), lightRegistry(LightRegistry::Instance()) {
        blocks->SetFancy(options.fancyGraphics);
        BlockLibrary::SetLiveTilePx(blocks->OwnTilePx());
        const auto policy = DefaultRenderWorkers();
        const unsigned threads = WorkerOverride(PERLIN_ENV("PERLIN_MESH_THREADS"), policy.mesh, 1, 64);
        maxInFlight = threads * 2;
        done.reserve(maxInFlight + 3);
        drainedDone.reserve(maxInFlight + 3);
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
            std::make_unique<ReusableObjectPool<Tessellator>>(maxInFlight + 2, size_t(poolMiB) << 20);
        reuseBudget = size_t(poolMiB) << 20;
        reuseColumns = poolMiB ? std::clamp<size_t>(poolMiB, 16, 128) : 0;
        reuseCache.reserve(reuseColumns);
        uploadBytes =
            static_cast<uint64_t>(WorkerOverride(PERLIN_ENV("PERLIN_MESH_UPLOAD_MIB"),
                                                 static_cast<unsigned>(policy.uploadBytes >> 20), 1, 128))
            << 20;
        // Let the OS place workers; hard pinning on heterogeneous phones can
        // concentrate all meshing on the same two cores and starve the frame.
        meshPool = std::make_unique<ThreadPool>(threads, true, "perlin-mesh", false, maxInFlight + 3);
        Log("render", "mesh workers {}, decode helpers {}, generation {}, in-flight {}, upload {} MiB/frame",
            threads, policy.decode, policy.generation, maxInFlight, uploadBytes >> 20);
    }

    LevelRenderer::~LevelRenderer() {
        Stop();
    }

    void LevelRenderer::Stop() {
        stopping = true;
        if (meshPool)
            meshPool->Stop();
    }

    void LevelRenderer::ConfigureLighting(const std::string& packDir) {
        LightRegistry& registry = lightRegistry;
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
        if (!rules.empty())
            registry.LoadRules(rules);
        registry.LoadBehaviorPack(options.bedrockSamplesDir + "/repo/behavior_pack/blocks");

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
        Texture sun, moon, clouds;
        auto load = [&](const char* file, Texture& out) {
            for (const std::string& dir : ServerPacks::Instance().Directories())
                if (LoadTexture(dir + "/" + file, out) && out.width > 0)
                    return true;
            if (TexturePack::Instance().Load(file, out))
                return true;
            return LoadTexture(root + file, out);
        };
        if (!crosshairLoaded) {

            Texture cross;
            bool found = load("textures/ui/cross_hair.png", cross) && cross.width > 0;
            if (!found) {
                Texture icons;
                const int atlasWidth = 256;
                if (LoadTexture(root + "textures/gui/icons.png", icons) &&
                    icons.width >= ui::kCrosshairSize) {
                    const int size = std::max(1, icons.width * ui::kCrosshairSize / atlasWidth);
                    if (size <= icons.height) {
                        cross.width = cross.height = size;
                        cross.pixels.resize(static_cast<size_t>(size) * size * 4);
                        for (int y = 0; y < size; y++)
                            std::copy_n(icons.pixels.data() + static_cast<size_t>(y) * icons.width * 4,
                                        static_cast<size_t>(size) * 4,
                                        cross.pixels.data() + static_cast<size_t>(y) * size * 4);
                        found = true;
                    }
                }
            }
            if (found) {
                Texture track, fill, ready;
                auto& pack = TexturePack::Instance();
                pack.Load("textures/ui/attack_track.png", track);
                pack.Load("textures/ui/attack_fill.png", fill);
                pack.Load("textures/ui/attack_ready.png", ready);
                context.UploadCrosshair(ui::CursorAtlas(cross, track, fill, ready));
                crosshairLoaded = true;
            }
        }
        if (!load("textures/environment/sun.png", sun) ||
            !load("textures/environment/moon_phases.png", moon) ||
            !load("textures/environment/clouds.png", clouds))
            return;

        unsigned char lowest = 255, highest = 0;
        for (size_t i = 3; i < clouds.pixels.size(); i += 4) {
            lowest = std::min(lowest, clouds.pixels[i]);
            highest = std::max(highest, clouds.pixels[i]);
        }
        const bool byAlpha = lowest != highest;
        for (size_t i = 0; i < clouds.pixels.size(); i += 4) {
            const unsigned char mask = byAlpha ? clouds.pixels[i + 3] : clouds.pixels[i];
            clouds.pixels[i] = clouds.pixels[i + 1] = clouds.pixels[i + 2] = 255;
            clouds.pixels[i + 3] = mask >= 10 ? 255 : 0;
        }

        context.UploadSkyTextures(sun, moon, clouds);
        customSky = sky::Load(ServerPacks::Instance().Directories());
        context.UploadCustomSkyTextures(customSky.textures);
        for (Texture& t : customSky.textures)
            t = Texture{};
        Texture endSky;
        if (load("end_sky.png", endSky))
            context.UploadEndSkyTexture(endSky);
        skyTexturesLoaded = true;
    }

    void LevelRenderer::InvalidateMeshes(bool keepVisible) {
        lightRegistry.Invalidate();
        MesherInvalidateCaches();
        meshKey.clear();
        inFlight.clear();
        generation++;
        DropReuse(nullptr);
        {
            std::lock_guard lock(doneMutex);
            done.clear();
        }
        pendingUploads.clear();
        if (!keepVisible) {
            context.ClearChunkMeshes();
            shown.clear();
        }
        wantKey.clear();
        demandView = {};
        queue.clear();
        queueHead = 0;
        queueForce = true;
    }

    bool LevelRenderer::AssetsCurrent() const {
        return !assetsStale && !assetJob.valid() && !serverPackReloadPending &&
               builtForPacks == ServerPacks::Instance().Generation();
    }

    void LevelRenderer::ReloadResources(bool packsOpened) {
        assetsStale = true;
        texturePackOpened = packsOpened;
        assetEpoch++;
        ServerBlocks::Instance().Requeue();
        texturePackResolved = false;
        lastAssetAttempt = {};
        crosshairLoaded = false;
        skyTexturesLoaded = false;
    }

    void LevelRenderer::ReloadAssetsIfNeeded() {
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

        if (serverPackReloadPending && !serverPacks.Mounting() &&
            std::chrono::steady_clock::now() - serverPacksChangedAt > std::chrono::milliseconds(300)) {
            serverPackReloadPending = false;
            Log("packs", "server packs changed: reloading block textures");
            ReloadResources();
        }
        const bool complete =
            !assetsStale && !assetJob.valid() && atlasUploaded && blocks->Complete() && biomeTints->Ready();
        if (complete) {

            const auto now = std::chrono::steady_clock::now();

            const bool packsSettling = serverPackReloadPending || serverPacks.Mounting();
            if (!packsSettling && serverBlocks.Pending() &&
                (fastBuild || now - lastCustomBuild >= std::chrono::milliseconds(60))) {
                lastCustomBuild = now;
                if (blocks->ApplyCustom(options.bedrockSamplesDir + "/repo/resource_pack",
                                        fastBuild ? 40.0 : 6.0) &&
                    blocks->TilesLoaded() > uploadedTiles) {
                    const int tiles = blocks->TilesLoaded();
                    if (!context.AppendAtlasTiles(blocks->AtlasPixels().data(), BlockLibrary::TilePx(),
                                                  uploadedTiles, tiles))
                        context.UploadAtlas(blocks->AtlasPixels().data(), BlockLibrary::TilePx(), tiles);
                    uploadedTiles = tiles;
                }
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
            const AssetLoad result = assetJob.get();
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
        } else if (!assetsStale && blocks->Complete()) {

            blocksOk = true;
            tintsOk = biomeTints->EnsureLoaded(vanillaDir, serverPacks.HasServerPacks());
        } else {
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
                    TexturePack::Instance().OpenStack(paths::DataDir() + "/texturepacks",
                                                      options.texturePacks, error);
                    if (!error.empty())
                        Log("textures", "{} (using default textures)", error);
                }
                texturePackOpened = false;
                BlockLibrary::SetMaxTiles(context.MaxAtlasLayers(BlockLibrary::TilePx()));
                stagedBlocks.reset();
            }
            LoadSkyTextures();
            if (!stagedBlocks || stagedEpoch != assetEpoch) {
                stagedBlocks = std::make_shared<BlockLibrary>();
                stagedBlocks->SetFancy(options.fancyGraphics);
                stagedBlocks->SetTexturePack(TexturePack::Instance().Active());
                stagedBlocks->SetGlassMode(blocks->GlassMode());
                stagedBlocks->SetBetterGrass(blocks->BetterGrass());
                stagedTints = std::make_shared<BiomeTints>();
                stagedEpoch = assetEpoch;
                stagedPacks = serverPacks.Generation();
                serverBlocks.Requeue();
            }

            const bool hasServerPacks = serverPacks.HasServerPacks();
            assetJob = std::async(std::launch::async, [lib = stagedBlocks, tints = stagedTints, packDir,
                                                       vanillaDir, hasServerPacks] {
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
                return r;
            });
            return;
        }
        if (!blocksOk)
            return;
        if (!lightingConfigured)
            ConfigureLighting(packDir);

        const bool changed =
            !atlasUploaded || blocks->TilesLoaded() > uploadedTiles || (tintsOk && !tintsWereReady);
        if (!changed)
            return;

        tintsWereReady = tintsOk;
        uploadedTiles = blocks->TilesLoaded();
        context.UploadAtlas(blocks->AtlasPixels().data(), BlockLibrary::TilePx(), blocks->TilesLoaded());
        atlasUploaded = true;
        InvalidateMeshes(!std::exchange(atlasLayoutChanged, false));
    }

}
