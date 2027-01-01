#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cstdlib>

namespace perlin {
    // Urgent submissions admit centres within 40 blocks. Probe the local
    // square before rebuilding a large backlog for a saturated mesh pool.
    template <class Ready> bool HasUrgentMesh(int x, int z, Ready&& ready) {
        for (int dx = -3; dx <= 3; ++dx)
            for (int dz = -3; dz <= 3; ++dz)
                if (ready(x + dx, z + dz))
                    return true;
        return false;
    }

    // Keep the frame, network coordinator and driver runnable while decoding and
    // meshing. Decode count excludes its coordinating thread (which also works).
    struct RenderWorkerBudget {
        unsigned mesh, decode, generation, assets, general;
        uint64_t uploadBytes;
    };
    constexpr RenderWorkerBudget ChooseRenderWorkers(unsigned logical, bool mobile, bool browser = false,
                                                     bool addressSpaceLimited = false) {
        const unsigned cores = std::max(1u, logical);
        const unsigned available = cores > 2 ? cores - 2 : 1u;
        const unsigned decode = browser || cores <= 4 ? 0u : std::min(4u, available / 4);
        const unsigned generation = std::clamp(available / 3, 1u, mobile ? 3u : 8u);
        const unsigned mesh = std::clamp(available - decode - std::min(generation, available - decode - 1),
                                         1u, mobile ? 4u : 16u);
        RenderWorkerBudget budget{browser ? 1u : mesh,
                                  decode,
                                  browser ? 1u : generation,
                                  std::clamp(available / 2, 1u, mobile || browser ? 2u : 6u),
                                  std::clamp(available / 3, 1u, 4u),
                                  (cores <= 4 || mobile || browser ? 4ull
                                   : cores <= 8                    ? 8ull
                                                                   : 16ull)
                                      << 20};
        // Frame jobs share the startup pool. Bursts can use otherwise idle
        // cores, while each dispatch bounds helpers by its actual workload.
        if (!mobile && !browser && !addressSpaceLimited && sizeof(void*) >= 8)
            budget.general = std::min(8u, available);
        if (browser) {
            budget.mesh = cores >= 12 ? 3u : cores >= 6 ? 2u : 1u;
            budget.generation = cores >= 8 ? 2u : 1u;
            budget.uploadBytes = (cores >= 8 ? 8ull : 4ull) << 20;
        }
        if (addressSpaceLimited) {
            // Each worker owns a stack, decoder state and potentially a mesh.
            budget.mesh = std::min(budget.mesh, 2u);
            budget.decode = std::min(budget.decode, 1u);
            budget.generation = std::min(budget.generation, 2u);
            budget.assets = 1;
            budget.general = std::min(budget.general, 2u);
            budget.uploadBytes = std::min<uint64_t>(budget.uploadBytes, 4ull << 20);
        }
        return budget;
    }
    inline unsigned WorkerOverride(const char* value, unsigned fallback, unsigned minimum, unsigned maximum) {
        if (!value || !*value)
            return fallback;
        char* end = nullptr;
        const long n = std::strtol(value, &end, 10);
        return end != value && *end == '\0' && n >= static_cast<long>(minimum) &&
                       n <= static_cast<long>(maximum)
                   ? static_cast<unsigned>(n)
                   : fallback;
    }
    // Large parallel loops amortize the shared atomic cursor while retaining
    // at least sixteen dynamically scheduled ranges per participating worker.
    constexpr std::size_t ParallelWorkGrain(std::size_t count, std::size_t participants) {
        return std::clamp(count / std::max<std::size_t>(1, participants) / 16, std::size_t{1},
                          std::size_t{16});
    }
    // Sorting only the useful prefix retains the best ready jobs without
    // spending comparison work ordering the whole view-distance footprint.
    template <class Container, class Compare>
    void SelectMeshQueue(Container& queue, std::size_t limit, Compare cmp) {
        if (queue.size() > limit) {
            std::nth_element(queue.begin(), queue.begin() + limit, queue.end(), cmp);
            queue.resize(limit);
        }
        std::sort(queue.begin(), queue.end(), cmp);
    }
    // This is a *tuning* budget, not a claim about OS RAM or GPU memory.
    constexpr uint64_t AddressSpaceTuningBytes(uint64_t hostBytes, bool addressSpaceLimited) {
        constexpr uint64_t ceiling = 2ull << 30;
        return addressSpaceLimited ? (hostBytes ? std::min(hostBytes, ceiling) : ceiling) : hostBytes;
    }
    // Limit initial terrain arena allocations on systems with shared, scarce RAM.
    constexpr uint64_t TerrainPageBytes(uint64_t hostBytes, unsigned cores, bool mobile) {
        if (hostBytes && hostBytes <= (2ull << 30))
            return 16ull << 20;
        if ((hostBytes && hostBytes <= (4ull << 30)) || mobile || (cores && cores <= 4))
            return 32ull << 20;
        return 256ull << 20;
    }
    // Budget from real frame cadence and the chosen FPS cap; don't give chunk
    // uploads an increasingly large slice merely because the GPU is struggling.
    constexpr double MeshMaintenanceMs(double frameMs, int fpsCap, double fraction = 0.12) {
        const double target = fpsCap > 0 ? 1000.0 / fpsCap : 1000.0 / 120.0;
        return std::clamp(std::min(frameMs, target) * fraction, 0.35, 2.5);
    }
    // Mesh jobs are handed out once per frame. Hand out what the workers finish in that time, so that
    // they do not wait for the next frame when frames are long.
    constexpr std::size_t MeshJobsInFlight(std::size_t workers, double frameMs, double jobMs, bool mobile) {
        const std::size_t fewest = workers * 2, most = workers * (mobile ? 4 : 12);
        if (!(jobMs > 0.0) || !(frameMs > 0.0))
            return fewest;
        const double perWorker = std::min(frameMs / std::max(jobMs, 0.05), 64.0) + 1.0;
        return std::clamp(static_cast<std::size_t>(perWorker * static_cast<double>(workers)), fewest, most);
    }
    constexpr bool CanUploadMesh(uint64_t used, uint64_t next, uint64_t budget, std::size_t count) {
        // Always allow one oversized mesh so it can never starve.
        return count == 0 || (used <= budget && next <= budget - used);
    }
}
