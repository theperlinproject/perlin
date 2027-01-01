#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "util/RenderWorkerBudget.hpp"
#include "util/Env.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <span>
#include <thread>

namespace perlin {
    void LevelRenderer::Update(Level* level, float camX, float camZ, const Frustum& frustum,
                               Dimension dimension) {
        constexpr double unattendedBudgetMs = 250.0;
        if (!level)
            return;
        TerrainLighting desiredLighting = TerrainLighting::Java;
        if (options.BetaRendering())
            desiredLighting = TerrainLighting::Beta173;
        else if (options.BedrockRendering())
            desiredLighting = dimension == Dimension::Nether ? TerrainLighting::BedrockStyleNether
                                                             : TerrainLighting::BedrockStyle;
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
            InvalidateMeshes(true);
        }
        if (const bool mergeWater = options.shaderPack.empty(); mergeWater != Tessellator::MergeWater()) {
            Tessellator::SetMergeWater(mergeWater);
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
            const bool tuned = pace != BuildPace::Export && buildTune.uploadMs > 0;
            double budget =
                smooth ? MeshMaintenanceMs(frameEma, options.EffectiveFpsCap(), scale) : unattendedBudgetMs;
            if (tuned)
                budget = smooth ? std::max<double>(budget, buildTune.uploadMs) : buildTune.uploadMs;
            maintenanceDeadline = now + std::chrono::microseconds(static_cast<int64_t>(budget * 1000.0));
            uploadBudgetMs = tuned    ? buildTune.uploadMs
                             : smooth ? std::max(0.20, budget * 0.65 * streamingPacer.Scale())
                                      : budget;
        }

        viewX = camX;
        viewZ = camZ;
        viewChunkX = static_cast<int>(std::floor(camX / 16.0f));
        viewChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        if (level != lastLevel || level->clearCounter.load() != lastClear) {
            lastLevel = level;
            lastClear = level->clearCounter.load();
            ResetAll(*level);
            context.ClearChunkMeshes();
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
        const auto diameter = static_cast<size_t>(2 * reach + 1);
        if (specials.size() < diameter * diameter) {
            for (const auto& [pos, blocks] : specials)
                if (std::abs(pos.x - cx) <= reach && std::abs(pos.z - cz) <= reach)
                    out.insert(out.end(), blocks.begin(), blocks.end());
            return;
        }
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
        // Keep the usual tick on the stack, flushing larger resource packs in order.
        std::array<RenderContext::AtlasUpdate, 128> updates;
        size_t count = 0;
        const auto shown = [&](int tile) {
            return context.DrawsAtlasTile(tile);
        };
        const auto upload = [&](int tile, const uint8_t* rgba) {
            updates[count++] = {tile, rgba};
            if (count == updates.size()) {
                context.UpdateAtlasRegions(updates, workers);
                count = 0;
            }
        };
        blocks->PollAnimation(step, upload, shown);
        if (count)
            context.UpdateAtlasRegions(std::span(updates).first(count), workers);
    }
}
