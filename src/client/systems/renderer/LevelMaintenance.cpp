#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "util/RenderWorkerBudget.hpp"
#include "util/Env.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

namespace perlin {
    void LevelRenderer::Update(Level* level, float camX, float camZ, const Frustum& frustum,
                               Dimension dimension) {
        constexpr double unattendedBudgetMs = 250.0;
        if (!level)
            return;
        TerrainLighting desiredLighting = TerrainLighting::Java;
        if (!options.BedrockLighting())
            desiredLighting = options.BedrockRendering() ? TerrainLighting::BedrockStyleJavaLighting
                                                         : TerrainLighting::Java;
        else if (options.BedrockRendering())
            desiredLighting = dimension == Dimension::Nether ? TerrainLighting::BedrockStyleNether
                                                             : TerrainLighting::BedrockStyle;
        else
            desiredLighting =
                dimension == Dimension::Nether ? TerrainLighting::BedrockNether : TerrainLighting::Bedrock;
        if (desiredLighting != terrainLighting) {
            terrainLighting = desiredLighting;
            InvalidateMeshes(true);
        }
        if (const uint64_t format = context.MeshFormatEpoch(); format != meshFormatSeen) {
            meshFormatSeen = format;
            InvalidateMeshes();
        }
        if (const uint64_t remap = MesherBlockRemapEpoch(); remap != remapSeen) {
            remapSeen = remap;
            InvalidateMeshes(true);
        }
        if (const uint64_t lighting = lightRegistry.PluginEpoch(); lighting != pluginLightingSeen) {
            pluginLightingSeen = lighting;
            InvalidateMeshes(true);
        }
        if (options.cullInnerLeaves != cullLeavesApplied) {
            cullLeavesApplied = options.cullInnerLeaves;
            MesherSetCullInnerLeaves(cullLeavesApplied);
            InvalidateMeshes(true);
        }
        {
            const auto now = std::chrono::steady_clock::now();
            if (lastUpdate.time_since_epoch().count() != 0) {
                const double dt = std::chrono::duration<double, std::milli>(now - lastUpdate).count();
                if (pace == BuildPace::Smooth) {
                    if (dt > 0 && dt < 250)
                        frameEma = frameEma * 0.9 + dt * 0.1;
                    streamingPacer.Observe(dt, uploadedLastFrame, !pendingUploads.empty());
                }
            }
            uploadedLastFrame = false;
            frameUploads = 0;
            frameUploadBytes = 0;
            lastUpdate = now;
            static const double scale = [] {
                const char* v = PERLIN_ENV("PERLIN_WORLD_BUDGET");
                return v ? std::clamp(std::atof(v), 0.02, 0.5) : 0.12;
            }();
            const bool smooth = pace == BuildPace::Smooth;
            const double budget =
                smooth ? MeshMaintenanceMs(frameEma, options.EffectiveFpsCap(), scale) : unattendedBudgetMs;
            maintenanceDeadline = now + std::chrono::microseconds(static_cast<int64_t>(budget * 1000.0));
            uploadBudgetMs = smooth ? std::max(0.20, budget * 0.65 * streamingPacer.Scale()) : budget;
        }

        viewX = camX;
        viewZ = camZ;
        viewChunkX = static_cast<int>(std::floor(camX / 16.0f));
        viewChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        if (level != lastLevel || level->clearCounter.load() != lastClear) {
            lastLevel = level;
            lastClear = level->clearCounter.load();
            horizon.reset();
            ResetAll(*level);
            context.ClearChunkMeshes();
        }
        if (!options.HorizonRadius()) {
            if (horizon) {
                ClearHorizon();
                context.TrimChunkCaches();
            }
        } else if (!horizon) {
            // Enabling mid-session needs summaries for columns already uploaded.
            if (!meshKey.empty())
                InvalidateMeshes(true);
            horizon = std::make_unique<DistantTerrain>();
        }
        {
            frame::ProfileScope stage(frame::Profiler::MeshDemand);
            RefreshMeshDemand();
            ApplyDirty(*level);
        }
        {
            frame::ProfileScope stage(frame::Profiler::MeshUpload);
            UploadFinishedMeshes();
        }
        EvictFarMeshes();
        if (dirtyDeferred) {
            frame::ProfileScope stage(frame::Profiler::MeshDemand);
            ApplyDirty(*level);
        }
        if (static const int probeRadius =
                PERLIN_ENV("PERLIN_FILL_PROBE") ? std::atoi(PERLIN_ENV("PERLIN_FILL_PROBE")) : 0;
            probeRadius > 0)
            FillProbe(probeRadius, camX, camZ);
        frame::ProfileScope stage(frame::Profiler::MeshSchedule);
        Schedule(*level, camX, camZ, frustum);
        // Drawing an unfinished video frame costs more than finishing its terrain first.
        while (pace == BuildPace::Export && !inFlight.empty() && pendingUploads.empty() &&
               RemainingMs() > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            UploadFinishedMeshes();
            ApplyDirty(*level);
            Schedule(*level, camX, camZ, frustum);
        }
        if (horizon)
            UpdateHorizon();
    }

    void LevelRenderer::ClearHorizon() {
        if (!horizon)
            return;
        for (const auto& [pos, draw] : horizon->Resident())
            context.RemoveDistantTile(pos.x, pos.z);
        horizon.reset();
    }

    void LevelRenderer::UpdateHorizon() {
        using Clock = std::chrono::steady_clock;
        constexpr auto budget = std::chrono::microseconds(250);
        constexpr int tilesPerFrame = 4;
        const auto deadline = std::min(maintenanceDeadline, Clock::now() + budget);
        horizon->Select({viewChunkX, viewChunkZ}, EffectiveDistance(), options.HorizonRadius());
        for (ChunkPos pos : horizon->Removed())
            context.RemoveDistantTile(pos.x, pos.z);
        DistantTerrain::Draw draw;
        for (int i = 0; pace == BuildPace::Export || (i < tilesPerFrame && Clock::now() < deadline); ++i) {
            if (!horizon->Next(draw, horizonMesh))
                break;
            context.PrepareChunkMesh(horizonMesh);
            context.UpdateDistantTile(draw.origin.x, draw.origin.z, draw.WidthChunks(), horizonMesh,
                                      ++meshVersion);
        }
    }

    LevelRenderer::NearbyTerrain LevelRenderer::TerrainNear(const Level& level, float camX,
                                                            float camZ) const {
        const int cx = static_cast<int>(std::floor(camX / 16.0f)),
                  cz = static_cast<int>(std::floor(camZ / 16.0f));
        constexpr int nearbyColumns = 4;
        const int radius = std::min(nearbyColumns, EffectiveDistance());
        for (int z = cz - radius - 1; z <= cz + radius + 1; ++z)
            for (int x = cx - radius - 1; x <= cx + radius + 1; ++x)
                if (InJavaViewDistance(cx, cz, x, z, radius) && level.ColumnReady(x, z) &&
                    !HasUploadedChunk(level, {x, z}))
                    return NearbyTerrain::Building;
        const bool inView = std::ranges::any_of(shown, [&](const ChunkPos& pos) {
            return InJavaViewDistance(cx, cz, pos.x, pos.z, EffectiveDistance());
        });
        return inView ? NearbyTerrain::Drawn : NearbyTerrain::Missing;
    }

    void LevelRenderer::CollectSpecials(float camX, float camZ, float range,
                                        std::vector<SpecialBlock>& out) const {
        if (specials.empty())
            return;
        const int reach = static_cast<int>(std::ceil(range / 16.0f)) + 1;
        const int cx = static_cast<int>(std::floor(camX / 16.0f)),
                  cz = static_cast<int>(std::floor(camZ / 16.0f));
        for (int dz = -reach; dz <= reach; dz++)
            for (int dx = -reach; dx <= reach; dx++) {
                const auto it = specials.find(ChunkPos{cx + dx, cz + dz});
                if (it != specials.end())
                    out.insert(out.end(), it->second.begin(), it->second.end());
            }
    }

    void LevelRenderer::Render(const Frustum& frustum, float camX, float camZ) {
        context.SetChunkCullRadius(EffectiveDistance());
        context.DrawChunkMeshes(frustum, camX, camZ);
    }

    void LevelRenderer::TickAnimation(uint64_t step) {
        if (!atlasUploaded)
            return;
        blocks->PollAnimation(step, [&](int tile, const uint8_t* rgba) {
            context.UpdateAtlasRegion(tile, rgba);
        });
    }
}
