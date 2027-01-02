#pragma once
#include "client/systems/gfx/QuadIndices.hpp"
#include <algorithm>
#include <span>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <vector>

namespace perlin::gpu {
    // Leave 0xffff unused (also safe for backends with strip-cut state).
    inline constexpr uint32_t kLocalQuadCount = 16383;
    inline constexpr uint32_t kLocalIndexCount = kLocalQuadCount * kIndicesPerQuad;
    inline constexpr uint32_t kOptLocalIndices = 8u;
    constexpr uint32_t LocalRunCount(uint32_t count) noexcept {
        return count / kLocalIndexCount + (count % kLocalIndexCount != 0);
    }
    constexpr uint32_t LocalVertexBase(uint32_t first) noexcept {
        return first / kIndicesPerQuad * kVerticesPerQuad;
    }
    constexpr uint32_t LocalRunLength(uint32_t count) noexcept {
        return std::min(count, kLocalIndexCount);
    }
    constexpr bool CanUseLocalCpuRun(uint32_t first, uint32_t count) noexcept {
        return first % kIndicesPerQuad == 0 && count != 0 && count % kIndicesPerQuad == 0 &&
               count <= kLocalIndexCount && uint64_t{first} + count <= uint64_t{UINT32_MAX} + 1 &&
               LocalVertexBase(first) <= INT32_MAX;
    }
    // CPU-written arguments for a handful of draws cost more work than native direct calls on DX12.
    constexpr bool BatchCpuTerrainRuns(size_t count, bool multi, bool dx12, uint32_t limit) noexcept {
        const size_t minimumBatchSize = dx12 ? 4u : 2u;
        return multi && count >= minimumBatchSize && count <= limit;
    }
    // An oversized page still needs only ceil(count / limit) submissions. Keep
    // each command at its original position in one contiguous argument upload.
    constexpr bool PlanCpuIndirect(size_t count, bool multi, bool dx12, uint32_t limit) noexcept {
        return BatchCpuTerrainRuns(std::min<size_t>(count, limit), multi, dx12, limit);
    }

    template <class Submit>
    void SubmitIndirectRanges(size_t count, uint32_t limit, Submit submit) {
        if (!limit)
            return;
        for (size_t first = 0; first < count;) {
            const auto n = static_cast<uint32_t>(std::min<size_t>(count - first, limit));
            submit(first, n);
            first += n;
        }
    }

    // ES 3.2 guarantees base-vertex drawing. Keep indirect commands unchanged
    // because some ES multi-draw extensions reserve the base-vertex field.
    constexpr bool GlesBaseVertex(uint32_t version) {
        const auto major = (version >> 22) & 127u;
        const auto minor = (version >> 12) & 1023u;
        return major > 3 || (major == 3 && minor >= 2);
    }
    constexpr bool LocalGlesTerrainRun(uint32_t version, size_t runs, uint32_t first, uint32_t count) {
        return runs == 1 && GlesBaseVertex(version) && CanUseLocalCpuRun(first, count);
    }
    // Gather only small runs in submission order, with a bounded upload.
    // Never include the gaps between visible runs.
    struct QuadBatch {
        size_t runs = 0;
        uint32_t indices = 0;
    };
    inline constexpr uint32_t kTransientRunIndices = 128 * kIndicesPerQuad;

    template <class Run>
    constexpr bool FitsGather(const Run& run, uint32_t page, uint32_t patternSize, uint32_t remaining,
                              uint32_t maxRunIndices) {
        return run.page == page && run.count && run.count <= maxRunIndices &&
               run.count % kIndicesPerQuad == 0 && run.first % kIndicesPerQuad == 0 &&
               uint64_t{run.first} + run.count <= patternSize && run.count <= remaining;
    }

    template <class Run>
    constexpr QuadBatch GatherableRuns(std::span<const Run> runs, uint32_t patternSize, uint32_t budget,
                                       uint32_t maxRunIndices = kTransientRunIndices) {
        QuadBatch batch;
        for (const auto& run : runs) {
            if (!FitsGather(run, runs.front().page, patternSize, budget - batch.indices, maxRunIndices))
                break;
            batch.indices += run.count;
            ++batch.runs;
        }
        return batch;
    }

    template <class Run> void GatherQuadIndices(uint8_t* dst, std::span<const Run> runs) {
        for (const auto& run : runs) {
            WriteQuadSuffix(dst, run.first / kIndicesPerQuad, (run.first + run.count) / kIndicesPerQuad);
            dst += run.count * sizeof(uint32_t);
        }
    }

    struct TransientQuadBatch {
        QuadBatch draw;
        uint32_t origin = 0;
        bool local = false;

        constexpr uint32_t IndexBytes() const {
            return local ? 2u : 4u;
        }
        constexpr uint32_t Bytes() const {
            return draw.indices * IndexBytes();
        }
        constexpr std::optional<uint32_t> FirstIndex(uint64_t byteOffset) const {
            const auto first = byteOffset / IndexBytes();
            if (byteOffset % IndexBytes() || first > UINT32_MAX - draw.indices)
                return {};
            return static_cast<uint32_t>(first);
        }
    };

    // Include gaps and backwards runs when checking the vertex span.
    template <class Run>
    constexpr TransientQuadBatch PlanLocalQuads(std::span<const Run> runs, QuadBatch group) {
        uint32_t first = UINT32_MAX, end = 0;
        for (const auto& run : runs.first(group.runs)) {
            first = std::min(first, run.first);
            end = std::max(end, run.first + run.count);
        }
        if (CanUseLocalCpuRun(first, end - first))
            return {group, first, true};
        return {};
    }

    // Two tiny direct runs can share a single local index upload. Cap the
    // copy independently of the frame budget and preserve back-to-front order.
    template <class Run>
    constexpr TransientQuadBatch PlanDirectPair(std::span<const Run> runs, uint32_t patternSize,
                                                uint32_t byteBudget, bool limited) {
        if (runs.size() != 2)
            return {};
        const auto bytes = std::min(byteBudget, limited ? 48u : 192u);
        const auto group = GatherableRuns(runs, patternSize, bytes / sizeof(uint16_t));
        return group.runs == 2 ? PlanLocalQuads(runs, group) : TransientQuadBatch{};
    }

    // Never split one draw into several just to use smaller indices.
    template <class Run>
    constexpr TransientQuadBatch PlanTransientQuads(std::span<const Run> runs, uint32_t patternSize,
                                                    uint32_t byteBudget, bool allowLocal) {
        if (allowLocal) {
            const auto group = GatherableRuns(runs, patternSize, byteBudget / sizeof(uint16_t));
            if (group.runs < 3)
                return {};
            if (const auto batch = PlanLocalQuads(runs, group); batch.local)
                return batch;
        }
        return {GatherableRuns(runs, patternSize, byteBudget / sizeof(uint32_t))};
    }

    // Metal encodes each remaining range as a separate draw, and an OpenGL ES
    // driver needs about 10 microseconds for each of them. Allow up to
    // sixteen 32-bit quads per range in fragmented moving views. The cap
    // bounds ring traffic even when a server supplies very dense geometry.
    constexpr uint32_t RangeGatherBytes(size_t runs) {
        constexpr uint32_t bytesPerRun = 16 * kIndicesPerQuad * sizeof(uint32_t);
        return std::max(128u << 10, static_cast<uint32_t>(std::min<size_t>(runs, 1024)) * bytesPerRun);
    }

    // Stop at the first gap that would overflow a 16-bit vertex index. A
    // compact prefix can save hundreds of draws even when the complete
    // page spans millions of vertices. Never split a cheaper 32-bit batch.
    template <class Run>
    constexpr TransientQuadBatch PlanCompactQuads(std::span<const Run> runs, uint32_t patternSize,
                                                  uint32_t byteBudget) {
        const uint32_t capacity = byteBudget / sizeof(uint32_t);
        const auto wide = GatherableRuns(runs, patternSize, capacity);
        if (wide.runs == runs.size() || capacity - wide.indices >= kTransientRunIndices)
            return {wide};
        uint32_t first = UINT32_MAX, end = 0;
        QuadBatch local;
        for (const auto& run : runs) {
            if (!FitsGather(run, runs.front().page, patternSize,
                            byteBudget / sizeof(uint16_t) - local.indices, kTransientRunIndices))
                break;
            const auto lo = std::min(first, run.first);
            const auto hi = std::max(end, run.first + run.count);
            if (!CanUseLocalCpuRun(lo, hi - lo))
                break;
            first = lo;
            end = hi;
            ++local.runs;
            local.indices += run.count;
        }
        if (local.runs >= 3 && local.runs > wide.runs)
            return {local, first, true};
        return {wide};
    }

    // Replace one CPU-written indirect batch only as a whole. A partial gather
    // would need another draw and a second index binding for its tail.
    template <class Run>
    constexpr TransientQuadBatch PlanIndirectQuads(std::span<const Run> runs, uint32_t patternSize,
                                                   uint32_t byteBudget, uint32_t commandBytes) {
        if (runs.size() < 3 || runs.size() > byteBudget / (kIndicesPerQuad * sizeof(uint16_t)))
            return {};
        const auto bytes = std::min<uint64_t>(byteBudget, uint64_t{commandBytes} * runs.size());
        const auto group = GatherableRuns(runs, patternSize, static_cast<uint32_t>(bytes / sizeof(uint16_t)));
        return group.runs == runs.size() ? PlanLocalQuads(runs, group) : TransientQuadBatch{};
    }

    inline void WriteLocalQuads(uint8_t* dst, uint32_t firstQuad, uint32_t quads) {
        // Four quads fill three 128-bit vectors without padding the index stream.
        constexpr uint16_t pattern[] = {
            0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11, 12, 13, 14, 12, 14, 15,
        };
        uint32_t q = 0;
        for (; quads - q >= 4; q += 4) {
            const auto base = (firstQuad + q) * kVerticesPerQuad;
            uint16_t indices[4 * kIndicesPerQuad];
            for (size_t i = 0; i < std::size(indices); ++i)
                indices[i] = static_cast<uint16_t>(base + pattern[i]);
            std::memcpy(dst + size_t{q} * kIndicesPerQuad * sizeof(uint16_t), indices, sizeof(indices));
        }
        for (; q < quads; ++q) {
            const uint16_t b = static_cast<uint16_t>((firstQuad + q) * kVerticesPerQuad);
            const uint16_t indices[kIndicesPerQuad] = {b, uint16_t(b + 1), uint16_t(b + 2),
                                                       b, uint16_t(b + 2), uint16_t(b + 3)};
            std::memcpy(dst + size_t{q} * sizeof(indices), indices, sizeof(indices));
        }
    }

    template <class Run> void GatherLocalQuads(uint8_t* dst, std::span<const Run> runs, uint32_t origin) {
        for (const auto& run : runs) {
            WriteLocalQuads(dst, (run.first - origin) / kIndicesPerQuad, run.count / kIndicesPerQuad);
            dst += run.count * sizeof(uint16_t);
        }
    }

    struct BlendBatch {
        uint32_t page, indices;
        uint64_t vertexOffset;
    };

    struct BlendSavings {
        size_t minSpans = 32;
        uint64_t maxBytesPerSavedDraw = UINT64_MAX;
    };

    // Preserve primitive order across pages. A change of vertex layout or the
    // end of the shared quad pattern starts a fresh draw at the next vertex.
    template <class Run, class PageStride>
    uint64_t PlanBlendedTerrain(std::span<const Run> runs, uint32_t patternSize, uint64_t budget,
                                bool requireSavings, PageStride strideFor, std::vector<BlendBatch>& batches,
                                BlendSavings savings = {}) {
        batches.clear();
        uint64_t bytes = 0;
        size_t spans = 0;
        uint32_t lastPage = UINT32_MAX, lastStride = 0;
        for (const Run& run : runs) {
            const uint32_t stride = strideFor(run.page);
            const uint64_t size = uint64_t{LocalVertexBase(run.count)} * stride;
            if (!size || run.first % kIndicesPerQuad || run.count % kIndicesPerQuad ||
                uint64_t{run.first} + run.count > patternSize || size > budget - bytes) {
                batches.clear();
                return 0;
            }
            if (run.page != lastPage) {
                ++spans;
                lastPage = run.page;
            }
            if (batches.empty() || stride != lastStride || run.count > patternSize - batches.back().indices) {
                batches.push_back({run.page, 0, bytes});
                lastStride = stride;
            }
            batches.back().indices += run.count;
            bytes += size;
        }
        // Even indirect draws need a new binding at each page boundary.
        // Leave small or already well-batched streams on their original path.
        if (requireSavings && (spans < savings.minSpans || batches.size() > spans / 4 ||
                               spans <= batches.size() ||
                               bytes / (spans - batches.size()) > savings.maxBytesPerSavedDraw)) {
            batches.clear();
            return 0;
        }
        return bytes;
    }

    struct GatheredTerrainBatch {
        size_t firstRun, runCount;
        uint32_t firstIndex, indexCount;
    };

    // Preserve submission order, including changes of vertex page. Keep
    // unprofitable or oversized ranges in the original direct draw stream.
    template <class Run>
    uint32_t PlanGatheredTerrain(std::span<const Run> runs, uint32_t patternSize, uint32_t budget,
                                 std::vector<GatheredTerrainBatch>& batches) {
        batches.clear();
        uint32_t indices = 0;
        for (size_t first = 0; first + 2 < runs.size() && budget - indices >= 3 * kIndicesPerQuad;) {
            const auto group = GatherableRuns(runs.subspan(first), patternSize, budget - indices, budget);
            if (group.runs < 3) {
                ++first;
                continue;
            }
            batches.push_back({first, group.runs, indices, group.indices});
            first += group.runs;
            indices += group.indices;
        }
        return indices;
    }

    // Upper bound for any partition of total indices into at most runs nonempty ranges.
    constexpr uint32_t LocalRunBound(uint32_t total, uint32_t runs) noexcept {
        return total && runs ? runs + (total - 1) / kLocalIndexCount : 0;
    }
}
