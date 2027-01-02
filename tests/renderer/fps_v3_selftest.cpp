#include "client/systems/gfx/MeshPlaneChannels.hpp"
#include "client/systems/resources/AnimationFrame.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasMipCache.hpp"
#include "client/systems/renderer/gpu/passes/InstanceCoalescing.hpp"
#include "client/systems/renderer/gpu/transfer/UniformStore.hpp"
#include "client/systems/renderer/RangeAllocator.hpp"
#include <gtest/gtest.h>
#include <array>
#include <random>
using namespace perlin;
namespace {
    struct Draw {
        uint64_t pipeline = 1, uniformChunk = 1, uniformOffset = 0, textures = 1, vertices = 1,
                 vertexOffset = 0, indices = 1, indexOffset = 0, indexType = 1, first = 0, count = 6,
                 instances = 1, instanceOffset = 0;
        uint32_t indirectDraws = 0, countBuffer = 0, instanceCount = 1;
        bool scissor = false, builtinInstances = true, compactParticles = false, cullable = false;
        float bounds[4]{};
        uint32_t runCount = 0;
        int32_t baseVertex = 0;
        struct {
            int x = 0, y = 0, width = 0, height = 0;
        } rect;
    };
}
TEST(FpsV3, SortKeys) {
    std::mt19937 rng(20261202);
    for (int i = 0; i < 500000; ++i) {
        int16_t at[6], a[6], b[6], other[6], oa[6], ob[6];
        int dx = rng() % 16, dy = rng() % 16;
        for (int k = 0; k < 6; ++k) {
            at[k] = rng() % 256;
            a[k] = oa[k] = int(rng() % 511) - 255;
            b[k] = ob[k] = int(rng() % 511) - 255;
            other[k] = at[k] + dx * a[k] + dy * b[k];
        }
        if (i % 3 == 1)
            ++other[rng() % 6];
        if (i % 3 == 2)
            ++oa[rng() % 6];
        EXPECT_EQ(mesh::ContinueChannels(at, a, b, other, oa, ob, dx, dy), (i % 3 == 0));
    }
}

TEST(FpsV3, UniformRevisions) {
    gpu::UniformStore u;
    conduit::program_info p{32, {{"a", 0, 16}, {"b", 16, 16}}};
    const auto& binder = u.For(p, 0);
    EXPECT_EQ(u.Revision(binder), 0);
    u.Vec4("a", 1, 2, 3, 4);
    auto rev = u.Revision(binder);
    EXPECT_GT(rev, 0);
    u.Vec4("unrelated", 4, 3, 2, 1);
    EXPECT_EQ(u.Revision(binder), rev);
    u.Vec4("a", 1, 2, 3, 4);
    EXPECT_EQ(u.Revision(binder), rev);
    u.SetI("b", 123);
    EXPECT_GT(u.Revision(binder), rev);
    uint8_t actual[32];
    u.Write(binder, actual);
    float f[4] = {1, 2, 3, 4};
    EXPECT_FALSE(std::memcmp(actual, f, 16));
    int n = 123;
    EXPECT_FALSE(std::memcmp(actual + 16, &n, 4));
    for (int i = 20; i < 32; ++i)
        EXPECT_FALSE(actual[i]);
}

TEST(FpsV3, OpaqueOrderIgnoresBlendedKeysAndChecksEveryOpaqueBinding) {
    using gpu::OpaqueOrder;
    struct Layer {
        bool reorderable;
        std::array<uint32_t, 7> state;
    };
    Layer layers[] = {{true, {}}, {true, {}}, {false, {42}}, {false, {12}}};
    const auto classify = [&] {
        return gpu::ClassifyOpaqueOrder(std::span<const Layer>(layers), 2, [](const Layer& layer) {
            return layer.state;
        });
    };
    EXPECT_EQ(classify(), OpaqueOrder::Ordered);
    std::swap(layers[1], layers[2]);
    EXPECT_EQ(classify(), OpaqueOrder::Partition);
    std::swap(layers[0], layers[3]);
    EXPECT_EQ(classify(), OpaqueOrder::Partition);
    for (auto& word : layers[3].state) {
        word = 1;
        EXPECT_EQ(classify(), OpaqueOrder::Group);
        word = 0;
    }
    std::array<Layer, 36> run{};
    const auto classifyRun = [&] {
        return gpu::ClassifyOpaqueOrder(std::span<const Layer>(run), 32, [](const Layer& layer) {
            return layer.state;
        });
    };
    for (size_t i = 0; i < 32; ++i)
        run[i].reorderable = true;
    EXPECT_EQ(classifyRun(), OpaqueOrder::Ordered);
    std::swap(run[1], run[32]);
    EXPECT_EQ(classifyRun(), OpaqueOrder::Partition);
    for (size_t i = 2; i < 33; ++i) {
        run[i].state[6] = 2;
        EXPECT_EQ(classifyRun(), OpaqueOrder::Group);
        run[i].state[6] = 0;
    }
}

TEST(FpsV3, InstancesCoalesce) {
    Draw x, y;
    y.instanceOffset = 160;
    EXPECT_TRUE(gpu::CanCoalesceInstances(x, y, 160));
    y.textures++;
    EXPECT_FALSE(gpu::CanCoalesceInstances(x, y, 160));
    y.textures--;
    x.scissor = y.scissor = true;
    y.rect.x = 1;
    EXPECT_FALSE(gpu::CanCoalesceInstances(x, y, 160));
    y.rect.x = 0;
    y.instanceOffset++;
    EXPECT_FALSE(gpu::CanCoalesceInstances(x, y, 160));
    y.instanceOffset--;
    x.instanceCount = 2;
    y.instanceOffset = 320;
    EXPECT_TRUE(gpu::CanCoalesceInstances(x, y, 160));
    y.indirectDraws = 1;
    EXPECT_FALSE(gpu::CanCoalesceInstances(x, y, 160));
    y.indirectDraws = 0;
    EXPECT_TRUE(gpu::CanCoalesceBuiltinInstances(x, y, 160, true));
    y.builtinInstances = false;
    EXPECT_FALSE(gpu::CanCoalesceBuiltinInstances(x, y, 160, false));
    y.builtinInstances = true;
    y.compactParticles = true;
    EXPECT_FALSE(gpu::CanCoalesceBuiltinInstances(x, y, 160, false));
    y.compactParticles = false;
    x.cullable = y.cullable = true;
    y.bounds[0] = 1;
    EXPECT_FALSE(gpu::CanCoalesceBuiltinInstances(x, y, 160, true));
    EXPECT_TRUE(gpu::CanCoalesceBuiltinInstances(x, y, 160, false));
    y.bounds[0] = 0;
    EXPECT_TRUE(gpu::CanCoalesceBuiltinInstances(x, y, 160, true));
}

TEST(FpsV3, DirectInstancingPreservesOrderAndStateBoundaries) {
    constexpr uint64_t stride = 128;
    std::array<Draw, 256> draws{};
    for (size_t i = 0; i < draws.size(); ++i) {
        draws[i].instanceOffset = (i + 1) * stride;
        draws[i].textures = (i / 64) % 2 + 1;
        draws[i].cullable = true;
        draws[i].bounds[0] = static_cast<float>(i);
    }
    const auto input = draws;
    EXPECT_EQ(gpu::CoalesceBuiltinInstances(std::span<Draw>(draws), stride, true), draws.size());
    const auto count = gpu::CoalesceBuiltinInstances(std::span<Draw>(draws), stride, false);
    ASSERT_EQ(count, 4u);
    size_t original = 0;
    for (const Draw& draw : std::span(draws).first(count)) {
        EXPECT_FALSE(draw.cullable);
        ASSERT_EQ(draw.instanceCount, 64u);
        for (uint32_t i = 0; i < draw.instanceCount; ++i) {
            EXPECT_EQ(draw.instanceOffset + i * stride, input[original].instanceOffset);
            EXPECT_EQ(draw.textures, input[original].textures);
            ++original;
        }
    }
    EXPECT_EQ(original, input.size());
}

TEST(FpsV3, DirectInstancingDoesNotCrossHolesOrIndirectAndCustomDraws) {
    constexpr uint64_t stride = 128;
    std::array<Draw, 9> draws{};
    for (size_t i = 0; i < draws.size(); ++i)
        draws[i].instanceOffset = (i + (i >= 7)) * stride;
    draws[1].builtinInstances = false;
    draws[3].countBuffer = 1;
    draws[5].compactParticles = true;
    const auto count = gpu::CoalesceBuiltinInstances(std::span<Draw>(draws), stride, false);
    ASSERT_EQ(count, 8u);
    for (size_t i = 0; i < 7; ++i)
        EXPECT_EQ(draws[i].instanceCount, 1u);
    EXPECT_EQ(draws[7].instanceOffset, 8 * stride);
    EXPECT_EQ(draws[7].instanceCount, 2u);
}

TEST(FpsV3, RandomRanges) {
    std::mt19937 rng(20261202);
    // Differential check of every output byte, including low-alpha handling,
    // repeated samples, rounding, and interpolation to the same source frame.
    for (int i = 0; i < 20000; ++i) {
        const size_t bytes = 4 * (1 + i % 33);
        std::vector<uint8_t> a(bytes), b(bytes), dst(bytes), expected(bytes);
        for (size_t c = 0; c < a.size(); ++c) {
            a[c] = rng() % 256;
            b[c] = rng() % 256;
            dst[c] = rng() % 256;
            if (i % 4 == 0 && c % 4 == 3)
                a[c] = rng() % 3;
            if (i % 7 == 0 && c % 4 == 3)
                b[c] = rng() % 3;
        }
        const uint64_t ticks = i < 10000 ? 1 + rng() % 20 : i < 15000 ? 16383 + rng() % 3 : 1 + rng() % 65536;
        const uint64_t sub = rng() % ticks;
        const auto* next = i % 5 == 0 ? a.data() : b.data();
        for (size_t c = 0; c < a.size(); c += 4) {
            if (!sub)
                std::memcpy(expected.data() + c, a.data() + c, 4);
            else if (a[c + 3] <= 2 || next[c + 3] <= 2)
                std::memcpy(expected.data() + c, (a[c + 3] <= 2 ? next : a.data()) + c, 4);
            else
                for (size_t k = c; k < c + 4; ++k)
                    expected[k] =
                        static_cast<uint8_t>((a[k] * (ticks - sub) + next[k] * sub + ticks / 2) / ticks);
        }
        if (i % 3 == 0)
            dst = expected;
        const bool changed = dst != expected;
        EXPECT_EQ(UpdateAnimationFrame(dst.data(), a.data(), next, a.size(), ticks, sub), changed);
        EXPECT_EQ(dst, expected);
        EXPECT_FALSE(UpdateAnimationFrame(dst.data(), a.data(), next, a.size(), ticks, sub));
    }
}

TEST(FpsV3, AnimatedMips) {
    gpu::AnimatedMipCache cache(4096, 2);
    const gpu::TileMips first{{1, 2, 3, 4}, {5}}, second{{4, 3, 2, 1}, {5}};
    EXPECT_EQ(cache.Get(1,
                        [&] {
                            return first;
                        }),
              first);
    EXPECT_EQ(cache.Get(2,
                        [&] {
                            return second;
                        }),
              second);
    EXPECT_TRUE(cache.Find(1));
    EXPECT_EQ(*cache.Find(1), first);
    EXPECT_EQ((*cache.Find(1))[1], (*cache.Find(2))[1]);
    EXPECT_EQ(cache.Get(3,
                        [&] {
                            return first;
                        }),
              first);
    EXPECT_FALSE(cache.Find(1)); // eviction must force a full upload, not reuse stale bytes
    cache.clear();
    EXPECT_FALSE(cache.Find(2));
}

TEST(FpsV3, BestFit) {
    RangeAllocator arena(128);
    uint32_t o;
    EXPECT_EQ(arena.BestFitSize(32), 128);
    EXPECT_TRUE(arena.Alloc(32, o));
    EXPECT_EQ(o, 0);
    EXPECT_TRUE(arena.Alloc(32, o));
    EXPECT_EQ(o, 32);
    arena.Free(0, 32);
    EXPECT_EQ(arena.BestFitSize(32), 32);
    EXPECT_EQ(arena.BestFitSize(33), 64);
}

TEST(FpsV3, AdjacentHudTrianglesRequireIdenticalState) {
    Draw a, b;
    b.first = 6;
    EXPECT_TRUE(gpu::JoinHudTriangles(a, b));
    EXPECT_EQ(a.count, 12u);
    b.first = 12;
    for (int change = 0; change < 10; ++change) {
        Draw other = b;
        switch (change) {
        case 0: other.first++; break;
        case 1: other.textures++; break;
        case 2: other.scissor = true; break;
        case 3: other.instanceOffset++; break;
        case 4: other.baseVertex++; break;
        case 5: other.builtinInstances = false; break;
        case 6: other.uniformChunk++; break;
        case 7: other.indirectDraws++; break;
        case 8: other.count = 4; break;
        case 9: other.vertexOffset++; break;
        }
        EXPECT_FALSE(gpu::JoinHudTriangles(a, other));
        EXPECT_EQ(a.count, 12u);
    }
}

TEST(FpsV3, UploadFailureReplaysOnlyTheRequestedIndirectCommands) {
    struct Entry {
        uint32_t command[5];
        float bounds[4]{};
    };
    const Entry source[]{{{3, 2, 1, 0, 0}}, {{6, 4, 12, 17, 3}}, {{18, 7, 9, 1, 23}}};
    std::vector<std::array<int64_t, 5>> draws;
    const auto emit = [&](auto... args) { draws.push_back({int64_t(args)...}); };
    const auto entries = std::span<const Entry>(source);
    EXPECT_TRUE(gpu::ReplayUiArguments(entries, 20, 2, emit));
    EXPECT_FALSE(gpu::ReplayUiArguments(entries, 4, 2, emit));
    EXPECT_FALSE(gpu::ReplayUiArguments(entries, 40, 2, emit));
    EXPECT_FALSE(gpu::ReplayUiArguments(entries, UINT64_MAX, 1, emit));
    ASSERT_EQ(draws.size(), 2u);
    for (size_t i = 0; i < 2; ++i)
        for (size_t k = 0; k < 5; ++k)
            EXPECT_EQ(draws[i][k], source[i + 1].command[k]);
}
