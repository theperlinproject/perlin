#include "client/systems/renderer/LevelRenderer.hpp"
#include "util/Env.hpp"
#include "world/level/chunk/ViewDistance.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace perlin {
    void LevelRenderer::PrintLoadProfile() const {
        std::printf(
            "[loadprof] submitted %zu, uploaded %zu (%.3f ms each), queue rebuilds %zu (%.3f ms each)\n",
            loadProfile.submitted, loadProfile.uploaded,
            loadProfile.uploadMs / std::max<size_t>(1, loadProfile.uploaded), loadProfile.rebuilds,
            loadProfile.rebuildMs / std::max<size_t>(1, loadProfile.rebuilds));
    }

    void LevelRenderer::FillProbe(int radius, float camX, float camZ) {
        const auto now = std::chrono::steady_clock::now();
        const int ccx = static_cast<int>(std::floor(camX / 16.0f)),
                  ccz = static_cast<int>(std::floor(camZ / 16.0f));
        if (info.empty() || probe.start.time_since_epoch().count() == 0 ||
            std::max(std::abs(ccx - probe.cx), std::abs(ccz - probe.cz)) > radius) {
            probe = {};
            probe.start = now;
            probe.cx = ccx;
            probe.cz = ccz;
        }
        int total = 0, visible = 0, settled = 0;
        for (int dz = -radius; dz <= radius; dz++)
            for (int dx = -radius; dx <= radius; dx++) {
                if (!InJavaViewDistance(0, 0, dx, dz, radius))
                    continue;
                const ChunkPos p{ccx + dx, ccz + dz};
                total++;
                if (!shown.contains(p))
                    continue;
                visible++;
                if (!wantKey.contains(p) && !inFlight.contains(p))
                    settled++;
            }
        const double ms = std::chrono::duration<double, std::milli>(now - probe.start).count();
        if (!probe.visibleMs && visible == total)
            probe.visibleMs = ms;
        if (!probe.settledMs && settled == total) {
            probe.settledMs = ms;
            std::printf("[fill] r=%d %d columns: all visible %.0f ms, all settled %.0f ms%s\n", radius, total,
                        probe.visibleMs, probe.settledMs, probe.remesh ? " (remesh)" : "");
            std::fflush(stdout);
            static int rounds =
                PERLIN_ENV("PERLIN_FILL_REMESH") ? std::atoi(PERLIN_ENV("PERLIN_FILL_REMESH")) : 0;
            if (rounds > 0) {
                rounds--;
                InvalidateMeshes();
                probe.start = std::chrono::steady_clock::now();
                probe.visibleMs = probe.settledMs = probe.lastLogMs = 0;
                probe.remesh = true;
            }
        }
        if (!probe.settledMs && ms - probe.lastLogMs >= 500.0) {
            probe.lastLogMs = ms;
            const size_t finished = completedMeshes.size_approx() + pendingUploads.size();
            const uint64_t jobs = probeJobs.load();
            int unknown = 0, streaming = 0, gapWait = 0, nbrStreaming = 0;
            const uint64_t nowMs = Level::NowMs();
            for (int dz = -radius; dz <= radius; dz++)
                for (int dx = -radius; dx <= radius; dx++) {
                    const ChunkPos p{ccx + dx, ccz + dz};
                    if (!InJavaViewDistance(0, 0, dx, dz, radius) || shown.contains(p) ||
                        inFlight.contains(p))
                        continue;
                    const auto self = info.find(p);
                    if (self == info.end()) {
                        unknown++;
                        continue;
                    }
                    if (self->second.streaming) {
                        streaming++;
                        continue;
                    }
                    for (int ny = -1; ny <= 1; ny++)
                        for (int nx = -1; nx <= 1; nx++) {
                            const auto n = info.find(ChunkPos{p.x + nx, p.z + ny});
                            if (n == info.end() && nowMs - self->second.readyAt < 80) {
                                gapWait++;
                                nx = ny = 2;
                            } else if (n != info.end() && n->second.streaming &&
                                       nowMs - n->second.firstSeen < 400) {
                                nbrStreaming++;
                                nx = ny = 2;
                            }
                        }
                }
            std::printf(
                "[fill] %.0f ms: visible %d/%d settled %d known %zu want %zu inflight %zu done %zu scale %.2f "
                "jobs %llu remesh %llu avg %.1f ms | hidden: unknown %d streaming %d gap %d nbr %d\n",
                ms, visible, total, settled, info.size(), wantKey.size(), inFlight.size(), finished, 1.0,
                static_cast<unsigned long long>(jobs), static_cast<unsigned long long>(probeRemesh.load()),
                jobs ? static_cast<double>(probeJobUs.load()) / 1000.0 / static_cast<double>(jobs) : 0.0,
                unknown, streaming, gapWait, nbrStreaming);
            std::fflush(stdout);
        }
    }

    void LevelRenderer::BenchmarkMeshing(Level& level, int rounds) {
        const auto start = std::chrono::steady_clock::now();
        size_t quads = 0;
        for (int r = 0; r < rounds; r++)
            for (const auto& entry : meshKey) {
                Tessellator mesh;
                mesh.Begin();
                BuildChunkMesh(level, entry.first, mesh, blocks.get(), biomeTints.get(), nullptr,
                               terrainLighting, nullptr, cullLeavesApplied);
                mesh.End();
                quads += mesh.Vertices().size();
            }
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("[meshbench] %d rounds x %zu chunks: %.1f ms total, %.3f ms/chunk, %zu vertices\n",
                    rounds, meshKey.size(), ms,
                    ms / std::max<size_t>(1, static_cast<size_t>(rounds) * meshKey.size()), quads);
    }
}
