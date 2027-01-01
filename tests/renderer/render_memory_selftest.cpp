#include "client/systems/renderer/RangeAllocator.hpp"
#include "util/ReusableObjectPool.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "render/chunk/GreedyRectangles.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainVertexPacking.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace perlin;

// Independent bitmap oracle: smallest adequate free run, then lowest address.
TEST(RenderMemory, AllocatorTest) {
    constexpr uint32_t cap = 4096;
    RangeAllocator a(cap);
    std::vector<uint8_t> used(cap);
    std::vector<std::pair<uint32_t, uint32_t>> live;
    std::mt19937 rng(314159);
    for (unsigned step = 0; step < 30000; ++step) {
        if (!live.empty() && (rng() & 1)) {
            size_t i = rng() % live.size();
            auto [off, n] = live[i];
            a.Free(off, n);
            std::fill_n(used.begin() + off, n, 0);
            live[i] = live.back();
            live.pop_back();
        } else {
            uint32_t n = 1 + rng() % 97, off = 0;
            uint32_t best = cap + 1, where = cap;
            for (uint32_t i = 0; i < cap;) {
                if (used[i]) {
                    ++i;
                    continue;
                }
                uint32_t start = i;
                while (i < cap && !used[i])
                    ++i;
                if (i - start >= n && i - start < best) {
                    best = i - start;
                    where = start;
                }
            }
            const bool ok = a.Alloc(n, off);
            EXPECT_EQ(ok, (where != cap));
            if (ok) {
                EXPECT_EQ(off, where);
                std::fill_n(used.begin() + off, n, 1);
                live.emplace_back(off, n);
            }
        }
        EXPECT_EQ(a.FreeTotal(), std::count(used.begin(), used.end(), 0));
    }
    for (auto [off, n] : live)
        a.Free(off, n);
    EXPECT_TRUE(a.Unused());
    EXPECT_EQ(a.FreeBlocks(), 1);
    EXPECT_EQ(a.LargestFree(), cap);
    a.Free(0, 100);
    a.Free(cap - 1, 2);
    EXPECT_EQ(a.FreeTotal(), cap);
    EXPECT_EQ(a.FreeBlocks(), 1);
}

// Fragmented workload: alternating 4/64-element allocations, release every
// small span, then repeatedly allocate a large tail span and free it.
TEST(RenderMemory, AllocatorBench) {
    constexpr uint32_t n = 12000, cap = n * 68 + 8192;
    RangeAllocator a(cap);
    std::vector<uint32_t> smallOffsets;
    std::map<uint32_t, uint32_t> firstFit;
    uint32_t off = 0;
    for (uint32_t i = 0; i < n; ++i) {
        EXPECT_TRUE(a.Alloc(4, off));
        smallOffsets.push_back(off);
        EXPECT_TRUE(a.Alloc(64, off));
    }
    for (uint32_t x : smallOffsets) {
        a.Free(x, 4);
        firstFit[x] = 4;
    }
    firstFit[n * 68] = 8192;
    for (unsigned j = 0; j < 5000; ++j) {
        for (auto const& [o, len] : firstFit) {
            if (len >= 256) {
                EXPECT_EQ(o, n * 68);
                break;
            }
        }
    }
    for (unsigned j = 0; j < 5000; ++j) {
        EXPECT_TRUE(a.Alloc(256, off));
        EXPECT_EQ(off, n * 68);
        a.Free(off, 256);
    }
}

TEST(RenderMemory, IdTest) {
    FrameIdSet ids;
    std::unordered_set<uint32_t> ref;
    std::mt19937 rng(42);
    for (unsigned round = 0; round < 300; ++round) {
        ids.Clear();
        ref.clear();
        for (unsigned i = 0; i < 4000; ++i) {
            const uint32_t x = rng() % 2000;
            EXPECT_EQ(ids.Insert(x), ref.insert(x).second);
        }
        EXPECT_EQ(ids.Insert(UINT32_MAX), ref.insert(UINT32_MAX).second);
    }
}

namespace {
    void Build(Tessellator& t, unsigned side, bool retain) {
        t.Begin();
        t.Reserve(side * side);
        t.EnterSection(0);
        const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float uv[4][2] = {{0, 0}, {1.f / 128, 0}, {1.f / 128, 1.f / 128}, {0, 1.f / 128}};
        for (unsigned z = 0; z < side; ++z)
            for (unsigned x = 0; x < side; ++x) {
                const float a = x, b = z;
                const float v[4][3] = {{a, 0, b}, {a, 0, b + 1}, {a + 1, 0, b + 1}, {a + 1, 0, b}};
                t.AddQuad(v, c, uv, false, 0, 15);
            }
        t.End(retain);
        t.ComputeBounds();
    }
}
TEST(RenderMemory, MeshesKnowTheirAtlasTiles) {
    Tessellator t;
    Build(t, 4, true);
    EXPECT_EQ(t.AtlasTiles(), std::vector<uint16_t>{0});

    t.Begin();
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    for (const int tile : {7, 130, 7}) {
        const float u = static_cast<float>(tile % 128) / 128.0f, v = static_cast<float>(tile / 128) / 128.0f;
        const float s = 1.0f / 128.0f;
        const float corners[4][3] = {{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {1, 0, 0}};
        const float uv[4][2] = {{u, v}, {u + s, v}, {u + s, v + s}, {u, v + s}};
        t.AddQuad(corners, c, uv, false, 0, 15);
    }
    t.End();
    const std::vector<uint16_t> expected{7, 130};
    EXPECT_EQ(t.AtlasTiles(), expected);
    t.ComputeBounds();
    EXPECT_EQ(t.AtlasTiles(), expected);
}

TEST(RenderMemory, PoolTest) {
    ReusableObjectPool<Tessellator> pool(4, 16u << 20);
    Tessellator ref;
    const Tessellator* previous = nullptr;
    for (unsigned i = 0; i < 120; ++i) {
        auto m = pool.Acquire();
        if (previous)
            EXPECT_EQ(previous, m.get());
        Build(ref, 16, false);
        Build(*m, 16, true);
        EXPECT_EQ(m->Vertices().size(), ref.Vertices().size());
        EXPECT_EQ(
            std::memcmp(m->Vertices().data(), ref.Vertices().data(), ref.Vertices().size() * sizeof(Vertex)),
            0);
        for (int l = 0; l < kRenderLayerCount; ++l)
            EXPECT_EQ(m->Indices(static_cast<RenderLayer>(l)), ref.Indices(static_cast<RenderLayer>(l)));
        m->packStamp = 123;
        m->packVertices.assign(128, 7);
        previous = m.get();
        auto consumer = m;
        m.reset();
        EXPECT_EQ(pool.RetainedBytes(), 0);
        consumer.reset();
        EXPECT_TRUE(pool.RetainedBytes());
        EXPECT_LE(pool.RetainedBytes(), (16u << 20));
    }
    auto obj = pool.Acquire();
    obj->Begin();
    EXPECT_EQ(obj->packStamp, 0);
    EXPECT_TRUE(obj->packVertices.empty());
    obj.reset();
    struct Dummy {
        std::vector<char> bytes;
        size_t RetainedBytes() const noexcept {
            return bytes.capacity();
        }
    };
    ReusableObjectPool<Dummy> concurrent(8, 1u << 20);
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
            for (int j = 0; j < 10000; ++j) {
                auto p = concurrent.Acquire();
                p->bytes.resize(16384);
                p->bytes[0] = 42;
            }
        });
    for (auto& th : threads)
        th.join();
    EXPECT_TRUE(concurrent.RetainedBytes() <= 1u << 20);
    std::shared_ptr<Dummy> late;
    {
        ReusableObjectPool<Dummy> dying(2, 1024);
        late = dying.Acquire();
        late->bytes.resize(2048);
    }
    late.reset();
}
TEST(RenderMemory, RegionalMeshTest) {
    // Two independent T shapes favor opposite greedy orientations. The
    // exact regional plan needs four quads rather than either plan's five.
    std::array<uint16_t, 16> cells{};
    for (int z = 0; z < 2; ++z)
        cells[z] = 0x000c;
    for (int z = 2; z < 4; ++z)
        cells[z] = 0x003f;
    for (int z = 8; z < 14; ++z)
        cells[z] |= 0x0c00;
    for (int z = 10; z < 12; ++z)
        cells[z] |= 0x0300;
    const auto match = [](int, int, int, int) {
        return true;
    };
    EXPECT_EQ(mesh::GreedyRectangles(cells, match, true, false).count, 5);
    EXPECT_EQ(mesh::GreedyRectangles(cells, match).count, 4);
    Tessellator tess;
    tess.Begin();
    tess.EnterSection(0);
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    constexpr float lo = (1.0f / 32) / 128, hi = (31.0f / 32) / 128;
    const float uv[4][2] = {{lo, lo}, {lo, hi}, {hi, hi}, {hi, lo}};
    for (int z = 0; z < 16; ++z) {
        for (int x = 0; x < 16; ++x) {
            if (!(cells[z] & (1u << x)))
                continue;
            const float a = float(x), b = float(z);
            const float v[4][3] = {{a, 0, b}, {a, 0, b + 1}, {a + 1, 0, b + 1}, {a + 1, 0, b}};
            tess.AddQuad(v, c, uv, false, 0, 15);
        }
    }
    tess.End();
    const auto& vertices = tess.Vertices();
    const auto& indices = tess.Indices(RenderLayer::Solid);
    ASSERT_EQ(vertices.size(), 16);
    EXPECT_EQ(indices.size(), 24);
    EXPECT_EQ(tess.MergedAway(), 28);
    auto pending = cells;
    for (size_t i = 0; i < vertices.size(); i += 4) {
        float x0 = vertices[i].x, x1 = x0, z0 = vertices[i].z, z1 = z0;
        for (size_t j = i; j < i + 4; ++j) {
            x0 = std::min(x0, vertices[j].x);
            x1 = std::max(x1, vertices[j].x);
            z0 = std::min(z0, vertices[j].z);
            z1 = std::max(z1, vertices[j].z);
            EXPECT_EQ(vertices[j].rgba, 0xffffffffu);
            EXPECT_EQ(vertices[j].light, PackLight(0, 15));
        }
        for (int z = int(z0); z < int(z1); ++z)
            for (int x = int(x0); x < int(x1); ++x) {
                const auto bit = uint16_t(1u << x);
                EXPECT_TRUE(pending[z] & bit);
                pending[z] &= uint16_t(~bit);
            }
    }
    for (const auto row : pending)
        EXPECT_EQ(row, 0);
    for (const auto index : indices)
        EXPECT_LT(index, vertices.size());
}
namespace {
    // A lake of 16x16 blocks that is 8/9 of a block deep. `slope` lowers one corner of the last block.
    void AddLake(Tessellator& tess, float y, bool slope = false) {
        const float c[4][3] = {
            {0.2f, 0.4f, 0.8f}, {0.2f, 0.4f, 0.8f}, {0.2f, 0.4f, 0.8f}, {0.2f, 0.4f, 0.8f}};
        constexpr float lo = (1.0f / 32) / 128, hi = (31.0f / 32) / 128;
        const float uv[4][2] = {{lo, lo}, {lo, hi}, {hi, hi}, {hi, lo}};
        const float light[4][2] = {{0, 15}, {0, 15}, {0, 15}, {0, 15}};
        const float top = y + 8.0f / 9.0f;
        for (int z = 0; z < 16; ++z)
            for (int x = 0; x < 16; ++x) {
                const float a = float(x), b = float(z);
                // The average of several equal heights is off by a rounding error.
                const float rough = x % 3 ? top : std::nextafter(top, 0.0f);
                const float last = slope && x == 15 && z == 15 ? top - 0.2f : top;
                const float v[4][3] = {{a, rough, b}, {a + 1, top, b}, {a + 1, last, b + 1}, {a, top, b + 1}};
                tess.AddQuad(v, c, uv, false, light, nullptr, 1.0f, 0.6f);
            }
    }
}

TEST(RenderMemory, FlatWaterBecomesOneFace) {
    Tessellator tess;
    tess.Begin();
    tess.SetLayer(RenderLayer::TranslucentCull);
    tess.EnterSection(3);
    AddLake(tess, 62.0f);
    tess.EnterSection(4);
    AddLake(tess, 70.0f, true);
    tess.End();
    ASSERT_EQ(tess.Sections().size(), 2u);
    const auto layer = static_cast<size_t>(RenderLayer::TranslucentCull);
    EXPECT_EQ(tess.Sections()[0].count[layer], 6u);
    const auto& q = tess.Vertices();
    float west = 16, east = 0, north = 16, south = 0, uHigh = 0, vHigh = 0;
    for (size_t i = 0; i < 4; ++i) {
        west = std::min(west, q[i].x);
        east = std::max(east, q[i].x);
        north = std::min(north, q[i].z);
        south = std::max(south, q[i].z);
        uHigh = std::max(uHigh, q[i].u);
        vHigh = std::max(vHigh, q[i].v);
        EXPECT_NEAR(q[i].y, 62.0f + 8.0f / 9.0f, 1e-3f);
    }
    EXPECT_EQ(west, 0.0f);
    EXPECT_EQ(east, 16.0f);
    EXPECT_EQ(north, 0.0f);
    EXPECT_EQ(south, 16.0f);
    EXPECT_NEAR(uHigh, 16.0f, 1e-2f);
    EXPECT_NEAR(vHigh, 16.0f, 1e-2f);
    // The sloped block stays as it is, and the rest of its lake still merges.
    EXPECT_GE(tess.Sections()[1].count[layer], 12u);
    EXPECT_LE(tess.Sections()[1].count[layer], 24u);
}

TEST(RenderMemory, WaterKeepsItsFacesWhenOrderMatters) {
    const auto layer = static_cast<size_t>(RenderLayer::TranslucentCull);
    Tessellator tess;
    tess.Begin();
    tess.SetLayer(RenderLayer::TranslucentCull);
    tess.EnterSection(3);
    AddLake(tess, 50.0f);
    AddLake(tess, 54.0f);
    tess.End();
    EXPECT_EQ(tess.Sections()[0].count[layer], 2u * 256u * 6u);

    Tessellator::SetMergeWater(false);
    Tessellator packed;
    packed.Begin();
    packed.SetLayer(RenderLayer::TranslucentCull);
    packed.EnterSection(3);
    AddLake(packed, 62.0f);
    packed.End();
    Tessellator::SetMergeWater(true);
    EXPECT_EQ(packed.Sections()[0].count[layer], 256u * 6u);
}

TEST(RenderMemory, HalfLayoutTest) {
    Tessellator tess;
    std::mt19937 rng(48259);
    unsigned comparisons = 0, fullLayouts = 0, uvOnly = 0, fullPrecision = 0;
    for (int i = 0; i < 2000; ++i) {
        tess.Begin();
        EXPECT_FALSE(tess.PreparedHalfLayout().known);
        tess.EnterSection(0);
        const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        for (int j = 0; j < 12; ++j) {
            const float x = j + (i % 3 == 0 && j == 11 ? 0.1234567f : 0.0f);
            // Map exactly to local UVs 0 and 1 in the first 16px atlas tile.
            const float lo = 1.0f / 4096.0f, hi = 31.0f / 4096.0f;
            const float u = i % 5 == 0 && j == 11 ? hi - 0.0000137f : hi;
            const float v[4][3] = {{x, 0, 0}, {x, 0, 1}, {x + 1, 0, 1}, {x + 1, 0, 0}};
            const float uv[4][2] = {{lo, lo}, {u, lo}, {u, hi}, {lo, hi}};
            tess.AddQuad(v, c, uv, rng() % 2, 0, 15);
        }
        tess.ComputeBounds();
        EXPECT_FALSE(tess.PreparedHalfLayout().known);
        tess.End(true);
        tess.ComputeBounds();
        const auto layout = tess.PreparedHalfLayout();
        EXPECT_TRUE(layout.known);
        fullLayouts += layout.position;
        uvOnly += layout.uv && !layout.position;
        fullPrecision += !layout.uv;
        for (bool checkPosition : {false, true}) {
            const auto expected = gpu::CheckHalfTerrainLayout(tess.Vertices(), checkPosition);
            const auto actual = gpu::PreparedHalfTerrainLayout(tess, checkPosition);
            EXPECT_EQ(expected.uv, actual.uv);
            EXPECT_EQ(expected.position, actual.position);
            ++comparisons;
        }
    }
    EXPECT_TRUE(fullLayouts);
    EXPECT_TRUE(uvOnly);
    EXPECT_TRUE(fullPrecision);
}
