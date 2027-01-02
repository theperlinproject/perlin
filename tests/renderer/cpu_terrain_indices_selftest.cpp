#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>

using namespace perlin::gpu;

namespace {
    constexpr std::array<uint32_t, 6> pattern{0, 1, 2, 0, 2, 3};
    struct IndexRun {
        uint32_t page, first, count;
    };

    constexpr uint32_t es32 = (3u << 22) | (2u << 12);
    static_assert(GlesBaseVertex(es32));
    static_assert(!GlesBaseVertex((3u << 22) | (1u << 12)));
    static_assert(LocalGlesTerrainRun(es32, 1, 600000, kLocalIndexCount));
    static_assert(!LocalGlesTerrainRun(0, 1, 0, 6));
    static_assert(!LocalGlesTerrainRun(es32 - 1, 1, 0, 6));
    static_assert(!LocalGlesTerrainRun(es32, 2, 0, 6));
    static_assert(!LocalGlesTerrainRun(es32, 1, 0, kLocalIndexCount + 6));
    static_assert(!LocalGlesTerrainRun(es32, 1, 1, 6));

    TEST(CpuTerrainIndices, RunLimits) {
        EXPECT_FALSE(CanUseLocalCpuRun(1, 6));
        EXPECT_FALSE(CanUseLocalCpuRun(0, 0));
        EXPECT_FALSE(CanUseLocalCpuRun(0, 7));
        EXPECT_FALSE(CanUseLocalCpuRun(0, kLocalIndexCount + 6));
        EXPECT_FALSE(CanUseLocalCpuRun(UINT32_MAX - 3, 12));
        EXPECT_TRUE(CanUseLocalCpuRun(0, kLocalIndexCount));
        EXPECT_TRUE(BatchCpuTerrainRuns(4, true, true, 4));
        EXPECT_FALSE(BatchCpuTerrainRuns(3, true, true, 4));
        EXPECT_FALSE(BatchCpuTerrainRuns(4, true, true, 3));
        EXPECT_FALSE(BatchCpuTerrainRuns(5, false, false, 10));
        EXPECT_TRUE(BatchCpuTerrainRuns(2, true, false, 2));
    }

    TEST(CpuTerrainIndices, OrderedBlendKeepsGapsOrderAndVertexLayouts) {
        std::vector<BlendBatch> batches;
        const auto stride = [](uint32_t page) {
            return page < 2 ? 16u : 20u;
        };
        const std::array<IndexRun, 5> runs{{{0, 6, 12}, {1, 0, 6}, {0, 12, 12}, {2, 0, 6}, {0, 6, 6}}};
        const auto plan = [&](uint64_t budget) {
            return PlanBlendedTerrain(std::span<const IndexRun>(runs), 24, budget, false, stride, batches);
        };
        EXPECT_EQ(plan(464), 464u);
        ASSERT_EQ(batches.size(), 4u);
        EXPECT_EQ(batches[0].page, 0u);
        EXPECT_EQ(batches[0].indices, 18u);
        EXPECT_EQ(batches[0].vertexOffset, 0u);
        EXPECT_EQ(batches[1].indices, 12u);
        EXPECT_EQ(batches[1].vertexOffset, 192u);
        EXPECT_EQ(batches[2].page, 2u);
        EXPECT_EQ(batches[2].vertexOffset, 320u);
        EXPECT_EQ(batches[3].page, 0u);
        EXPECT_EQ(batches[3].vertexOffset, 400u);
        EXPECT_EQ(plan(463), 0u);
        EXPECT_TRUE(batches.empty());
    }

    TEST(CpuTerrainIndices, BlendRequiresSavingsAndCompleteValidQuads) {
        std::vector<BlendBatch> batches;
        std::vector<IndexRun> runs(128, {0, 0, 6});
        const auto stride = [](uint32_t page) {
            return page < 2 ? 16u : 0u;
        };
        const auto plan = [&](uint32_t patternSize) {
            return PlanBlendedTerrain(std::span<const IndexRun>(runs), patternSize, 8192, true, stride,
                                      batches);
        };
        EXPECT_EQ(plan(768), 0u);
        for (size_t i = 0; i < runs.size(); ++i)
            runs[i].page = static_cast<uint32_t>(i % 2);
        EXPECT_EQ(plan(24), 8192u);
        EXPECT_EQ(batches.size(), 32u);
        EXPECT_EQ(plan(18), 0u);
        for (const auto invalid : {IndexRun{0, 1, 6}, IndexRun{0, 0, 5}, IndexRun{0, 0, 0},
                                   IndexRun{0, UINT32_MAX - 3, 6}, IndexRun{2, 0, 6}}) {
            runs.back() = invalid;
            EXPECT_EQ(plan(UINT32_MAX), 0u);
            EXPECT_TRUE(batches.empty());
        }
    }

    TEST(CpuTerrainIndices, LocalRunsMatchTheGlobalIndices) {
        std::mt19937 rng(74);
        for (unsigned i = 0; i < 100000; ++i) {
            const uint32_t first = (rng() % (INT32_MAX / 4 - kLocalQuadCount)) * 6;
            const uint32_t count = 6 * (1 + rng() % kLocalQuadCount);
            ASSERT_TRUE(CanUseLocalCpuRun(first, count));
            const uint32_t base = LocalVertexBase(first);
            for (uint32_t k : {0u, count - 1, static_cast<uint32_t>(rng() % count)}) {
                const uint32_t local = k / 6 * 4 + pattern[k % 6];
                const uint32_t global = (first + k) / 6 * 4 + pattern[(first + k) % 6];
                ASSERT_LT(local, UINT16_MAX);
                ASSERT_EQ(base + local, global);
                ASSERT_LE(base, INT32_MAX);
            }
        }
    }

    TEST(CpuTerrainIndices, GatherLimits) {
        constexpr IndexRun runs[] = {{2, 60, 12}, {2, 6, 6}, {2, 48, 12}, {3, 0, 6}};
        const std::span<const IndexRun> ranges(runs);
        const auto batch = GatherableRuns(ranges, 72, 30);
        EXPECT_EQ(batch.runs, 3);
        EXPECT_EQ(batch.indices, 30);
        EXPECT_EQ(GatherableRuns(ranges, 72, 29).runs, 2);
        EXPECT_EQ(GatherableRuns(ranges, 71, 30).runs, 0);
        EXPECT_EQ(GatherableRuns(ranges, 72, 36).runs, 3);
        for (const IndexRun bad : {IndexRun{0, 1, 6}, IndexRun{0, 0, 5}, IndexRun{0, 0, 0},
                                   IndexRun{0, 0, 774}, IndexRun{0, UINT32_MAX - 3, 6}})
            EXPECT_EQ(GatherableRuns(std::span(&bad, 1), UINT32_MAX, 32768).runs, 0);
        std::array<uint32_t, 30> gathered{};
        GatherQuadIndices(reinterpret_cast<uint8_t*>(gathered.data()), ranges.first(batch.runs));
        size_t position = 0;
        for (const IndexRun& run : ranges.first(batch.runs))
            for (uint32_t k = run.first; k < run.first + run.count; ++k)
                EXPECT_EQ(gathered[position++], k / 6 * 4 + pattern[k % 6]);
    }

    TEST(CpuTerrainIndices, MetalBatchesFitTheRingAndKeepExactVertexOrder) {
        EXPECT_EQ(RangeGatherBytes(32), 128u << 10);
        EXPECT_EQ(RangeGatherBytes(SIZE_MAX), 384u << 10);
        // A far-away fifth run must not disqualify the first four, even
        // when they repeat and go backwards on the page.
        constexpr IndexRun runs[] = {{2, 600060, 12}, {2, 600000, 12}, {2, 600012, 12},
                                     {2, 600000, 12}, {2, 900000, 12}, {3, 900012, 12}};
        const std::span<const IndexRun> input(runs);
        const auto compact = PlanCompactQuads(input, 901000, 144);
        ASSERT_TRUE(compact.local);
        ASSERT_EQ(compact.draw.runs, 4u);
        EXPECT_EQ(compact.Bytes(), 96u);
        EXPECT_EQ(compact.origin, 600000u);
        const auto wide = PlanCompactQuads(input, 901000, 240);
        EXPECT_FALSE(wide.local);
        EXPECT_EQ(wide.draw.runs, 5u);
        EXPECT_EQ(PlanCompactQuads(input, 600070, 144).draw.runs, 0u);
        EXPECT_EQ(PlanCompactQuads(input, 901000, 0).draw.runs, 0u);
        std::array<uint16_t, 48> words{};
        GatherLocalQuads(reinterpret_cast<uint8_t*>(words.data()), input.first(4), compact.origin);
        size_t at = 0;
        for (const auto& run : input.first(4))
            for (uint32_t k = 0; k < run.count; ++k)
                EXPECT_EQ(words[at++] + LocalVertexBase(compact.origin),
                          LocalVertexBase(run.first + k) + pattern[k % 6]);
    }

    TEST(CpuTerrainIndices, LocalQuadBlocksPreserveTailsAndUnalignedDestinations) {
        std::array<uint8_t, 129 * 6 * sizeof(uint16_t) + 2> bytes{};
        for (uint32_t count = 0; count <= 129; ++count) {
            const uint32_t first = kLocalQuadCount - count;
            bytes.fill(0xa5);
            WriteLocalQuads(bytes.data() + 1, first, count);
            EXPECT_EQ(bytes.front(), 0xa5);
            EXPECT_EQ(bytes[1 + count * 6 * sizeof(uint16_t)], 0xa5);
            for (uint32_t i = 0; i < count * 6; ++i) {
                uint16_t index;
                std::memcpy(&index, bytes.data() + 1 + i * sizeof(index), sizeof(index));
                EXPECT_EQ(index, (first + i / 6) * 4 + pattern[i % 6]);
            }
        }
    }

    TEST(CpuTerrainIndices, MetalFragmentedPagesKeepDirectFallbacks) {
        std::mt19937 rng(308);
        std::array<IndexRun, 72> runs{};
        for (int test = 0; test < 2000; ++test) {
            for (auto& r : runs)
                r = {2, static_cast<uint32_t>(rng() % (test % 2 ? 60000 : 10000)) * 6,
                     static_cast<uint32_t>(rng() % 129 + 1) * 6};
            const std::span<const IndexRun> input(runs);
            const uint32_t budget = rng() % 100000;
            const auto batch = PlanCompactQuads(input, 360000, budget);
            const auto previous = GatherableRuns(input, 360000, budget / 4);
            EXPECT_GE(batch.draw.runs, previous.runs);
            EXPECT_LE(batch.Bytes(), budget);
            for (const auto& run : input.first(batch.draw.runs)) {
                EXPECT_LE(run.first + run.count, 360000u);
                EXPECT_LE(run.count, kTransientRunIndices);
                if (batch.local) {
                    EXPECT_GE(run.first, batch.origin);
                    EXPECT_LE(run.first + run.count - batch.origin, kLocalIndexCount);
                }
            }
        }
    }

    TEST(CpuTerrainIndices, GlesTransientBudgetIsInBytes) {
        std::array<IndexRun, 32> runs{};
        for (uint32_t i = 0; i < runs.size(); ++i)
            runs[i] = {1, 600000 + i * 510, 504};
        constexpr uint32_t budget = 32u << 10;
        const std::span<const IndexRun> input(runs);
        const auto wide = PlanTransientQuads(input, 620000, budget, false);
        EXPECT_FALSE(wide.local);
        EXPECT_EQ(wide.draw.runs, 16u);
        const auto compact = PlanTransientQuads(input, 620000, budget, true);
        EXPECT_TRUE(compact.local);
        EXPECT_EQ(compact.origin, 600000u);
        EXPECT_EQ(compact.draw.runs, runs.size());
        EXPECT_EQ(compact.Bytes(), wide.Bytes());
        EXPECT_LE(compact.Bytes(), budget);
        EXPECT_EQ(PlanTransientQuads(input, 620000, compact.Bytes() - 1, true).draw.runs, runs.size() - 1);
        runs[3].page = 2;
        EXPECT_EQ(PlanTransientQuads(input, 620000, budget, true).draw.runs, 3u);
        runs[2].first = 619998;
        EXPECT_LT(PlanTransientQuads(input, 620000, budget, true).draw.runs, 3u);
    }

    TEST(CpuTerrainIndices, LocalGatherPreservesGapsRepeatsAndReverseOrder) {
        constexpr uint32_t origin = 600000;
        IndexRun runs[] = {{1, origin + kLocalIndexCount - 6, 6},
                           {1, origin + 12, 12},
                           {1, origin, 6},
                           {1, origin + 12, 12}};
        const std::span<const IndexRun> input(runs);
        const auto plan = PlanTransientQuads(input, UINT32_MAX, 144, true);
        ASSERT_TRUE(plan.local);
        ASSERT_EQ(plan.origin, origin);
        ASSERT_EQ(plan.draw.runs, input.size());
        ASSERT_EQ(plan.draw.indices, 36u);
        std::array<uint16_t, 36> gathered{};
        GatherLocalQuads(reinterpret_cast<uint8_t*>(gathered.data()), input, plan.origin);
        size_t offset = 0;
        for (const auto& run : runs)
            for (uint32_t k = run.first; k < run.first + run.count; ++k) {
                EXPECT_LT(gathered[offset], UINT16_MAX);
                EXPECT_EQ(LocalVertexBase(plan.origin) + gathered[offset], k / 6 * 4 + pattern[k % 6]);
                ++offset;
            }

        runs[0].first += 6;
        const auto wide = PlanTransientQuads(input, UINT32_MAX, 144, true);
        EXPECT_FALSE(wide.local);
        EXPECT_EQ(wide.draw.runs, input.size());
        EXPECT_EQ(wide.Bytes(), 144u);
        for (auto& run : runs)
            run = {1, UINT32_MAX - 9, 6};
        EXPECT_FALSE(PlanTransientQuads(input, UINT32_MAX, 144, true).local);
    }

    TEST(CpuTerrainIndices, DesktopDirectBatchKeepsMovingRangesInOrder) {
        constexpr uint32_t budget = 128u << 10;
        std::array<IndexRun, 1024> runs{};
        for (uint32_t i = 0; i < runs.size(); ++i)
            runs[i] = {3, 600000 + (1023 - i) * 90, 60};
        const std::span<const IndexRun> input(runs);
        const auto batch = PlanTransientQuads(input, 700000, budget, true);
        ASSERT_TRUE(batch.local);
        ASSERT_EQ(batch.draw.runs, runs.size());
        EXPECT_EQ(batch.Bytes(), 122880u);
        std::vector<uint16_t> indices(batch.draw.indices);
        GatherLocalQuads(reinterpret_cast<uint8_t*>(indices.data()), input, batch.origin);
        size_t at = 0;
        for (const auto& run : runs)
            for (uint32_t k = run.first; k < run.first + run.count; ++k)
                ASSERT_EQ(LocalVertexBase(batch.origin) + indices[at++], k / 6 * 4 + pattern[k % 6]);

        runs[512].page = 4;
        EXPECT_EQ(PlanTransientQuads(input, 700000, budget, true).draw.runs, 512u);
        EXPECT_EQ(PlanTransientQuads(input, 700000, budget, false).draw.runs, 512u);
    }

    TEST(CpuTerrainIndices, IndirectReplacementConsumesWholeBatchWithinArgumentBytes) {
        constexpr uint32_t commandBytes = 5 * sizeof(uint32_t);
        IndexRun runs[] = {{2, 600060, 12}, {2, 600000, 6}, {2, 600060, 12}};
        const auto plan = [&](uint32_t budget) {
            return PlanIndirectQuads(std::span<const IndexRun>(runs), 800000, budget, commandBytes);
        };
        const auto batch = plan(60);
        ASSERT_EQ(batch.draw.runs, 3u);
        ASSERT_TRUE(batch.local);
        EXPECT_EQ(batch.origin, 600000u);
        EXPECT_EQ(batch.Bytes(), 3 * commandBytes);
        EXPECT_EQ(plan(59).draw.runs, 0u);
        // Even when the layer has room, reject extra traffic or a partial replacement.
        runs[1].count = 12;
        EXPECT_EQ(plan(4096).draw.runs, 0u);
        runs[1] = {2, 600000, 6};
        for (const auto invalid : {IndexRun{1, 600000, 6}, IndexRun{2, 600001, 6}, IndexRun{2, 790002, 6},
                                   IndexRun{2, 799998, 6}}) {
            runs[2] = invalid;
            EXPECT_EQ(plan(4096).draw.runs, 0u);
        }
    }

    TEST(CpuTerrainIndices, DrawOffsetSelectsExactRingBytesForEitherIndexWidth) {
        for (const bool local : {false, true}) {
            const TransientQuadBatch batch{{3, 54}, 0, local};
            const uint64_t stride = local ? 2 : 4;
            const uint64_t last = UINT32_MAX - batch.draw.indices;
            for (const uint64_t first : std::array<uint64_t, 4>{0, 1, 200000, last}) {
                const auto offset = batch.FirstIndex(first * stride);
                ASSERT_TRUE(offset);
                EXPECT_EQ(*offset, first);
                EXPECT_FALSE(batch.FirstIndex(first * stride + 1));
            }
            EXPECT_FALSE(batch.FirstIndex((last + 1) * stride));
            EXPECT_FALSE(batch.FirstIndex(UINT64_MAX));
        }
    }

    TEST(CpuTerrainIndices, PersistentBatchesPreserveGapsPagesAndSubmissionOrder) {
        constexpr IndexRun runs[] = {{2, 60, 12}, {1, 120, 1200}, {1, 6, 6},   {1, 84, 6},
                                     {2, 72, 12}, {3, 0, 6},      {3, 48, 12}, {3, 30, 6},
                                     {2, 18, 12}, {2, 42, 6},     {2, 54, 6}};
        const std::span<const IndexRun> input(runs);
        std::vector<GatheredTerrainBatch> batches;
        const uint32_t count = PlanGatheredTerrain(input, 1320, 1236, batches);
        ASSERT_EQ(count, 1236);
        ASSERT_EQ(batches.size(), 2);
        EXPECT_EQ(batches[0].firstRun, 1);
        EXPECT_EQ(batches[0].runCount, 3);
        EXPECT_EQ(batches[0].firstIndex, 0);
        EXPECT_EQ(batches[0].indexCount, 1212);
        EXPECT_EQ(batches[1].firstRun, 5);
        EXPECT_EQ(batches[1].runCount, 3);
        EXPECT_EQ(batches[1].firstIndex, 1212);
        EXPECT_EQ(batches[1].indexCount, 24);

        std::array<uint32_t, 1320> sharedPattern{};
        perlin::WriteQuadIndices(sharedPattern.data(), 0, sharedPattern.size() / perlin::kIndicesPerQuad);
        std::vector<uint32_t> gathered(count);
        for (const auto& batch : batches) {
            const auto source = input.subspan(batch.firstRun, batch.runCount);
            auto* dst = gathered.data() + batch.firstIndex;
            GatherQuadIndices(reinterpret_cast<uint8_t*>(dst), source);
            for (const auto& run : source) {
                EXPECT_EQ(run.page, source.front().page);
                EXPECT_EQ(std::memcmp(dst, sharedPattern.data() + run.first, run.count * sizeof(uint32_t)),
                          0);
                dst += run.count;
            }
        }
        EXPECT_EQ(PlanGatheredTerrain(input, 1320, 24, batches), 24);
        ASSERT_EQ(batches.size(), 1);
        EXPECT_EQ(batches.front().firstRun, 5);
    }

    TEST(CpuTerrainIndices, GatheredRunsMatchTheSharedPattern) {
        std::mt19937 rng(74);
        // Compare disjoint, overlapping and repeated ranges against the real shared pattern.
        constexpr uint32_t sharedQuads = 1024;
        constexpr uint32_t maxQuadsPerRun = 128;
        std::array<uint32_t, sharedQuads * 6> shared{};
        perlin::WriteQuadIndices(shared.data(), 0, sharedQuads);
        std::array<IndexRun, 16> randomRuns{};
        std::array<uint32_t, 16 * maxQuadsPerRun * 6> output{};
        for (unsigned sample = 0; sample < 10000; ++sample) {
            for (auto& run : randomRuns) {
                const uint32_t quads = 1 + rng() % maxQuadsPerRun;
                run = {0, static_cast<uint32_t>(rng() % (sharedQuads + 1 - quads)) * 6, quads * 6};
            }
            const std::span<const IndexRun> input(randomRuns);
            const auto all = GatherableRuns(input, shared.size(), output.size());
            ASSERT_EQ(all.runs, input.size());
            GatherQuadIndices(reinterpret_cast<uint8_t*>(output.data()), input);
            size_t offset = 0;
            for (const IndexRun& run : input) {
                ASSERT_EQ(std::memcmp(output.data() + offset, shared.data() + run.first,
                                      run.count * sizeof(uint32_t)),
                          0);
                offset += run.count;
            }
            EXPECT_EQ(offset, all.indices);
        }
    }
}

TEST(CpuTerrainIndices, OversizedPagesSplitAtDeviceLimitInOrder) {
    EXPECT_TRUE(PlanCpuIndirect(4097, true, true, 256));
    EXPECT_FALSE(PlanCpuIndirect(4097, false, true, 256));
    EXPECT_FALSE(PlanCpuIndirect(4097, true, false, 0));
    EXPECT_FALSE(PlanCpuIndirect(4097, true, true, 3));
    size_t next = 0, calls = 0;
    SubmitIndirectRanges(4097, 256, [&](size_t first, uint32_t count) {
        EXPECT_EQ(first, next);
        EXPECT_EQ(count, calls < 16 ? 256u : 1u);
        next += count;
        ++calls;
    });
    EXPECT_EQ(calls, 17u);
    EXPECT_EQ(next, 4097u);
}

TEST(CpuTerrainIndices, SmallOrderedWaterBatchesRespectCopyCost) {
    std::vector<IndexRun> runs;
    for (uint32_t i = 0; i < 12; ++i)
        runs.push_back({i % 2, 0, 6});
    std::vector<BlendBatch> batches;
    auto plan = [&](BlendSavings savings) {
        return PlanBlendedTerrain(std::span<const IndexRun>(runs), 1024, 4096, true,
                                  [](uint32_t) { return 16u; }, batches, savings);
    };
    EXPECT_EQ(plan({8, 1024}), 768u);
    ASSERT_EQ(batches.size(), 1u);
    EXPECT_EQ(batches[0].indices, 72u);
    EXPECT_EQ(plan({24, 1024}), 0u);
    EXPECT_EQ(plan({8, 32}), 0u);
    EXPECT_TRUE(batches.empty());
}

TEST(CpuTerrainIndices, DirectPairKeepsOrderAndRespectsLimitedBudget) {
    std::array<IndexRun, 2> runs{{{0, 120, 18}, {0, 6, 12}}};
    const auto input = std::span<const IndexRun>(runs);
    const auto batch = PlanDirectPair(input, 256, 192, false);
    ASSERT_TRUE(batch.local);
    ASSERT_EQ(batch.draw.runs, 2u);
    EXPECT_EQ(batch.origin, 6u);
    EXPECT_EQ(batch.Bytes(), 60u);
    EXPECT_FALSE(PlanDirectPair(input, 256, 192, true).local);
    EXPECT_FALSE(PlanDirectPair(input, 256, 59, false).local);
    runs[0].count = 6;
    EXPECT_TRUE(PlanDirectPair(input, 256, 192, true).local);
    runs[0].page = 1;
    EXPECT_FALSE(PlanDirectPair(input, 256, 192, true).local);
}
