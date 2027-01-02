#pragma once
#include "client/systems/config/Options.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/renderer/CustomSky.hpp"
#include "client/systems/renderer/Environment.hpp"
#include "client/systems/renderer/StreamingPacer.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/renderer/chunk/MeshJobLease.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "util/ThreadPool.hpp"
#include "util/ReusableObjectPool.hpp"
#include "world/level/Level.hpp"
#include "world/level/lighting/LightRegistry.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include "client/systems/renderer/chunk/MeshDemandView.hpp"

#include <cmath>
#include <atomic>
#include <chrono>
#include <limits>
#include <functional>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <concurrentqueue.h>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin {
    class LevelRenderer {
        struct AssetLoad;

    public:
        // Meshes chunks on `workers`, which it shares with the terrain of a local world.
        LevelRenderer(RenderContext& context, const Options& options, ThreadPool& workers);
        ~LevelRenderer();

        static unsigned MeshThreads();

        void Stop();
        ThreadPool* LightingWorkers() const {
            return workers.Size() ? &workers : nullptr;
        }

        void ReloadAssetsIfNeeded(bool worldRequested = true);
        // The crosshair image was cut from a Java texture pack.
        bool JavaCrosshair() const {
            return javaCrosshair;
        }
        void DeferVanillaAssets() {
            deferVanilla = true;
        }

        void WaitAssetJob() {
            if (previousAssetJob.valid())
                previousAssetJob.wait();
            if (assetJob.valid())
                assetJob.wait();
        }
        // A new renderer loads its assets after the job that the old one left running.
        std::future<AssetLoad> ReleaseAssetJob();
        void FollowAssetJob(std::future<AssetLoad> job);
        void ReloadResources(bool packsOpened = false);
        void RemeshAll() {
            InvalidateMeshes();
        }
        sky::Set& CustomSky() {
            return customSky;
        }

        void SetFastBuild(bool fast) {
            fastBuild = fast;
        }
        // Smooth keeps frames short for a player. Unattended builds as much as it can each frame, and
        // Export also waits for the workers, since a video frame has no deadline.
        enum class BuildPace { Smooth, Unattended, Export };
        void SetBuildPace(BuildPace next) {
            pace = next;
        }
        bool ServerBlocksSettled();
        bool AssetsBusy() const;
        struct LoadStatus {
            std::string message, detail;
            float progress = -1.0f;
        };
        LoadStatus AssetStatus() const;
        void SetGlassMode(int mode) {
            if (blocks->GlassMode() != mode) {
                const bool rebuild = blocks->NeedsGlassRebuild(mode);
                blocks->SetGlassMode(mode);
                if (rebuild)
                    ReloadResources();
                else
                    InvalidateMeshes();
            }
        }
        void SetBetterGrass(int mode) {
            if (blocks->BetterGrass() != mode) {
                blocks->SetBetterGrass(mode);
                InvalidateMeshes();
            }
        }
        void Update(Level* level, float camX, float camZ, const Frustum& frustum, Dimension dimension);
        void RebindLevel(Level* level) {
            lastLevel = level;
            lastClear = level ? level->clearCounter.load() : 0;
        }
        void Render(const Frustum& frustum, float camX, float camZ);
        void TickAnimation(uint64_t step);

        void OnLibrarySwap(std::function<void(const BlockLibrary*)> fn) {
            onLibrarySwap = std::move(fn);
        }

        std::shared_ptr<BlockLibrary> LiveBlocks() const {
            std::lock_guard lock(libraryMutex);
            return blocks;
        }
        const BlockLibrary& Blocks() const {
            return *blocks;
        }
        const BiomeTints& Tints() const {
            return *biomeTints;
        }
        std::shared_ptr<BiomeTints> LiveTints() const {
            return biomeTints;
        }
        TerrainLighting Lighting() const {
            return terrainLighting;
        }
        size_t PendingMeshes() const {
            return queue.size() - std::min(queueHead, queue.size());
        }
        size_t MeshesInFlight() const {
            return inFlight.size();
        }
        size_t PendingUploads() const {
            return pendingUploads.size();
        }
        size_t MaxMeshesInFlight() const {
            return maxInFlight;
        }
        // What a plugin asks of the pace. Negative keeps the choice of the game.
        struct BuildTune {
            int maxMeshing = -1, maxUploads = -1;
            float uploadMs = -1;
            bool pause = false;
            bool operator==(const BuildTune&) const = default;
        };
        void SetBuildTune(const BuildTune& tune) {
            buildTune = tune;
        }
        size_t FrameUploads() const {
            return frameUploads;
        }
        uint64_t FrameUploadBytes() const {
            return frameUploadBytes;
        }
        double UploadBudgetMs() const {
            return uploadBudgetMs;
        }
        // Meshes a loaded column again. The old mesh stays until the new one is there.
        bool RebuildColumn(const ChunkPos& pos);
        size_t MeshedChunks() const {
            return meshKey.size();
        }
        size_t UploadedChunks() const {
            return shown.size();
        }
        bool HasUploadedChunk(const Level& level, const ChunkPos& pos) const {
            return lastLevel == &level && lastClear == level.clearCounter.load() && shown.contains(pos);
        }
        size_t PendingChunkColumns() const {
            return wantKey.size() + inFlight.size();
        }
        enum class NearbyTerrain { Drawn, Building, Missing };
        // Building while a complete column near the camera is not drawn, Missing when none is in view.
        NearbyTerrain TerrainNear(const Level& level, float camX, float camZ) const;
        void BenchmarkMeshing(Level& level, int rounds);
        void PrintLoadProfile() const;
        bool TexturesLoaded() const {
            return atlasUploaded;
        }
        void CollectSpecials(float camX, float camZ, float range, std::vector<SpecialBlock>& out) const;

        void SetServerRadius(int chunks) {
            serverRadius = chunks;
        }
        int EffectiveDistance() const {
            return std::min(EffectiveViewDistance(options.renderDistance, serverRadius), gpuMeshRadius);
        }

    private:
        double RemainingMs() const;
        std::chrono::steady_clock::time_point lastUpdate{};
        std::chrono::steady_clock::time_point maintenanceDeadline{};
        double frameEma = 16.0;
        double uploadBudgetMs = 1.5;
        BuildTune buildTune;
        BuildPace pace = BuildPace::Smooth;
        size_t frameUploads = 0;
        uint64_t frameUploadBytes = 0;
        // Learns how much upload work per frame this machine absorbs without spikes.
        StreamingPacer streamingPacer;
        bool uploadedLastFrame = false;
        bool evictionPending = true;
        bool dirtyDeferred = false;
        struct FillProbeState {
            std::chrono::steady_clock::time_point start{};
            int cx = 0, cz = 0;
            double visibleMs = 0, settledMs = 0, lastLogMs = 0;
            bool remesh = false;
        } probe;
        void FillProbe(int radius, float camX, float camZ);
        std::atomic<uint64_t> probeJobs{0}, probeJobUs{0}, probeRemesh{0};
        struct ChunkInfo {
            uint64_t version = 0;
            uint64_t borderVersion = 0;
            bool streaming = false;
            uint64_t firstSeen = 0;
            uint64_t readyAt = 0;
        };

        struct MeshResult {
            ChunkPos pos;
            uint64_t key;
            uint32_t generation;
            std::shared_ptr<Tessellator> mesh;
            MeshUploadInfo upload;
            float ms = 0.0f;
        };

        struct Pending {
            float distance;
            float raw;
            ChunkPos pos;
            uint64_t key;
        };

        using PosSet = std::unordered_set<ChunkPos, ChunkPosHash>;
        template <class T> using PosMap = std::unordered_map<ChunkPos, T, ChunkPosHash>;

        void UploadFinishedMeshes();
        void OnMeshUploadFailure(std::chrono::steady_clock::time_point now);
        void ResetAll(Level& level);
        void ApplyDirty(Level& level);
        void Recompute(const ChunkPos& pos);
        bool UnderCamera(const ChunkPos& pos) const;
        // Where the player changes blocks. No plugin holds these columns back.
        bool BesidePlayer(const ChunkPos& pos) const;
        void Schedule(Level& level, float camX, float camZ, const Frustum& frustum);
        void InvalidateMeshes(bool keepVisible = false);
        void RemeshWaiting();
        bool fastBuild = false;
        PosSet remeshOutstanding;
        PosSet localEdits;
        std::chrono::steady_clock::time_point lastCustomBuild{};
        std::chrono::steady_clock::time_point firstWaitAt;
        struct LightingAssets {
            std::string rules;
            LightRegistry::BehaviorPack pack;
        };
        static LightingAssets ReadLighting(const std::string& packDir, const std::string& blocksDir);
        void ConfigureLighting(LightingAssets assets);
        void LoadSkyTextures();
        void FinishSkyTextures();
        struct SkyLoad {
            Texture sun, moon, clouds, endSky;
            sky::Set custom;
            bool complete = false, hasEndSky = false;
            uint32_t epoch = 0;
        };
        static SkyLoad ReadSky(const std::string& root, const std::vector<std::string>& serverDirs);

        uint32_t urgentTick = 0;
        RenderContext& context;
        const Options& options;
        LightRegistry& lightRegistry;

        std::shared_ptr<BlockLibrary> blocks = std::make_shared<BlockLibrary>();
        std::shared_ptr<BiomeTints> biomeTints = std::make_shared<BiomeTints>();
        mutable std::mutex libraryMutex;

        struct AssetLoad {
            LightingAssets lighting;
            bool blocksOk = false, tintsOk = false;
            long long blocksMs = 0, tintsMs = 0;
        };
        std::future<AssetLoad> assetJob, previousAssetJob;
        std::shared_ptr<BlockLibrary> stagedBlocks;

        std::shared_ptr<BlockLibrary> retiredBlocks;
        std::shared_ptr<BiomeTints> retiredTints;
        std::chrono::steady_clock::time_point retiredAt{};
        std::function<void(const BlockLibrary*)> onLibrarySwap;
        std::shared_ptr<BiomeTints> stagedTints;

        bool assetsStale = false;

        uint32_t assetEpoch = 0, stagedEpoch = 0;

        uint32_t builtForPacks = 0, stagedPacks = 0;

        bool AssetsCurrent() const;

        ThreadPool& workers;
        std::unique_ptr<ReusableObjectPool<Tessellator>> meshObjects;
        size_t meshThreads = 4, maxInFlight = 8;
        double meshJobMs = 0.0;
        uint64_t uploadBytes = 8ull << 20;
        std::atomic<bool> stopping{false};
        std::atomic<uint32_t> generation{0};

        // One outstanding job per position per generation. Producers need no
        // cross-column ordering. Only the render thread commits or invalidates.
        moodycamel::ConcurrentQueue<MeshResult> completedMeshes{256};
        void PublishMesh(MeshResult result) {
            if (completedMeshes.enqueue(std::move(result)))
                return;
            // An implicit producer may fail to allocate its first queue block.
            std::lock_guard lock(overflowMutex);
            overflow.push_back(std::move(result));
            hasOverflow.store(true, std::memory_order_release);
        }
        std::atomic_bool hasOverflow{false};
        std::mutex overflowMutex;
        std::vector<MeshResult> overflow;
        bool TakeMesh(MeshResult& result) {
            if (completedMeshes.try_dequeue(result))
                return true;
            if (!hasOverflow.load(std::memory_order_acquire))
                return false;
            std::lock_guard lock(overflowMutex);
            result = std::move(overflow.back());
            overflow.pop_back();
            hasOverflow.store(!overflow.empty(), std::memory_order_release);
            return true;
        }
        void DiscardMeshes() {
            MeshResult result{};
            while (TakeMesh(result)) {}
        }
        std::deque<MeshResult> pendingUploads;

        size_t reuseColumns = 16;
        size_t reuseBytes = 0, reuseBudget = 16ull << 20;
        std::mutex reuseMutex;
        std::vector<std::pair<ChunkPos, std::shared_ptr<MeshReuse>>> reuseCache;
        static size_t ReuseBytes(const MeshReuse& reuse);
        std::shared_ptr<MeshReuse> TakeReuse(const ChunkPos& pos);
        void KeepReuse(const ChunkPos& pos, std::shared_ptr<MeshReuse> reuse);
        void DropReuse(const ChunkPos* pos);
        PosMap<std::shared_ptr<std::atomic_bool>> inFlight;
        // Mesh jobs that are queued or running on the worker pool. A job's
        // token is released when its closure is destroyed, so dropped jobs
        // also count down. Custom block building mutates the live library and
        // may only run while this is zero.
        std::shared_ptr<MeshJobCounter> meshJobsOutstanding = std::make_shared<MeshJobCounter>();
        bool customBuildDraining = false;
        PosSet shown;
        PosMap<ChunkInfo> info;
        PosMap<uint64_t> meshKey;
        // A rebuild after a setting changed has the key of the mesh that it replaces.
        uint64_t meshVersion = 0;
        PosMap<std::vector<SpecialBlock>> specials;
        PosMap<MeshRequest> wantKey;
        uint64_t queueWakeMs = 0;
        std::vector<DirtyChunk> drained;
        std::vector<ChunkPos> touchedPositions, farPositions;
        std::vector<Pending> queue;
        size_t queueHead = 0;
        std::chrono::steady_clock::time_point queueBuilt{};
        int queueCamX = 0x7fffffff, queueCamZ = 0, queueRadius = -1;
        int serverRadius = 0;
        int gpuMeshRadius = std::numeric_limits<int>::max();
        std::chrono::steady_clock::time_point meshUploadRetryAt{};
        uint64_t remapSeen = 0, pluginLightingSeen = 0;
        TerrainLighting terrainLighting = TerrainLighting::Java;
        bool cullLeavesApplied = false;
        uint64_t meshFormatSeen = 0;
        int viewChunkX = 0, viewChunkZ = 0;
        float viewX = 0.0f, viewZ = 0.0f;
        std::chrono::steady_clock::time_point lastEvict{};
        MeshDemandView demandView;
        void RefreshMeshDemand();
        void EvictFarMeshes(bool force = false);
        bool queueForce = true;
        void RebuildQueue(float camX, float camZ, const Frustum& frustum, uint64_t now);
        struct LoadProfile {
            size_t rebuilds = 0, submitted = 0, uploaded = 0;
            double rebuildMs = 0, uploadMs = 0;
        } loadProfile;

        const Level* lastLevel = nullptr;
        uint64_t lastClear = 0;

        bool lightingConfigured = false;
        bool atlasUploaded = false;
        bool firstAtlas = true;
        bool deferVanilla = false;
        bool skyTexturesLoaded = false;
        bool skyAwaitsJob = false; // the running job reads the packs from before a reload
        std::future<SkyLoad> skyJob;
        size_t skyUploaded = 0; // textures of customSky
        sky::Set customSky;
        std::optional<int64_t> betaTintSeed;
        bool texturePackResolved = false;
        bool texturePackOpened = false;
        bool atlasLayoutChanged = false;

        uint32_t serverPackGeneration = 0;
        bool serverPackGenerationKnown = false, serverPackReloadPending = false;
        std::chrono::steady_clock::time_point serverPacksChangedAt;
        bool crosshairLoaded = false, javaCrosshair = false;
        bool tintsWereReady = false;
        int uploadedTiles = 0;
        std::chrono::steady_clock::time_point lastAssetAttempt;
    };
}
