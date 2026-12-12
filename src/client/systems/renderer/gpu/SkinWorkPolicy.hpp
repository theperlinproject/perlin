#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <tuple>
#include <vector>

namespace perlin::gpu {
    // A small CPU budget avoids trading an unbounded number of GPU dispatches
    // for a CPU bottleneck. These are conservative starting values, not timings.
    struct SkinCpuBudget {
        static constexpr uint32_t maxMeshVertices = 192;
        static constexpr uint32_t frameVertices = 4096;
        uint32_t used = 0;
        // Preserve the existing limits until measured. Adapt only at frame
        // boundaries, using an EWMA of the actual CPU pose-generation cost.
        static constexpr uint32_t targetNs = 250000;
        uint32_t limit = frameVertices;
        uint32_t nsPerVertex = 0;
        uint64_t sampledNs = 0, sampledVertices = 0;
        void Observe(uint32_t vertices, uint64_t ns) noexcept {
            if (!vertices || !ns)
                return;
            sampledVertices += vertices;
            sampledNs += std::min<uint64_t>(ns, 10000000);
        }
        void Reset() noexcept {
            if (sampledVertices >= 64) {
                const auto sample =
                    static_cast<uint32_t>(std::clamp<uint64_t>(sampledNs / sampledVertices, 1, 100000));
                nsPerVertex = nsPerVertex ? (nsPerVertex * 7 + sample + 4) / 8 : sample;
                // Leave a small exploration budget so recovery from a slow
                // sample does not permanently disable the measured path.
                limit = std::clamp(targetNs / nsPerVertex, 192u, frameVertices);
            }
            sampledNs = sampledVertices = 0;
            used = 0;
        }
        bool Take(uint32_t vertices, bool forceGpu) noexcept {
            if (forceGpu || !vertices || vertices > maxMeshVertices || vertices > limit - used)
                return false;
            used += vertices;
            return true;
        }
    };

    struct SkinBatchInput {
        uint32_t skin, bones, count;
        uint64_t offset, bytes;
    };
    // Reordering compute jobs is legal: the output slices are disjoint and
    // all of them are consumed only after the final vertex-buffer barrier.
    inline void OrderSkinBatches(std::span<const SkinBatchInput> jobs, std::vector<uint32_t>& order) {
        order.resize(jobs.size());
        for (uint32_t i = 0; i < order.size(); ++i)
            order[i] = i;
        const auto less = [&](uint32_t a, uint32_t b) {
            const auto& x = jobs[a];
            const auto& y = jobs[b];
            return std::tie(x.skin, x.bones, x.count, x.offset, a) <
                   std::tie(y.skin, y.bones, y.count, y.offset, b);
        };
        if (!std::is_sorted(order.begin(), order.end(), less))
            std::sort(order.begin(), order.end(), less);
    }
    inline bool SameSkinBatch(const SkinBatchInput& a, const SkinBatchInput& b) noexcept {
        return a.skin == b.skin && a.bones == b.bones && a.count == b.count;
    }
    struct SkinBatchRange {
        uint64_t offset = 0, bytes = 0;
        bool valid = false;
    };
    inline SkinBatchRange SkinBonesRange(std::span<const SkinBatchInput> jobs,
                                         std::span<const uint32_t> order) noexcept {
        if (order.empty())
            return {};
        uint64_t lo = UINT64_MAX, hi = 0;
        for (auto i : order) {
            if (i >= jobs.size())
                return {};
            const auto& job = jobs[i];
            if (!SameSkinBatch(jobs[order.front()], job) || !job.bytes || job.offset % 16 || job.bytes % 16 ||
                job.offset > UINT64_MAX - job.bytes)
                return {};
            lo = std::min(lo, job.offset);
            hi = std::max(hi, job.offset + job.bytes);
        }
        if (hi - lo > UINT32_MAX)
            return {};
        return {lo, hi - lo, true};
    }
}
