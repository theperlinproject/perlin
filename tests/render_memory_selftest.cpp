#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/RangeAllocator.hpp"
#include "util/ReusableObjectPool.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/gfx/GreedyRectangles.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include <cassert>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <random>
#include <thread>
#include <unordered_set>
#include <vector>

using namespace perlin;

// Independent bitmap oracle: smallest adequate free run, then lowest address.
static void AllocatorTest() {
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
            assert(ok == (where != cap));
            if (ok) {
                assert(off == where);
                std::fill_n(used.begin() + off, n, 1);
                live.emplace_back(off, n);
            }
        }
        assert(a.FreeTotal() == std::count(used.begin(), used.end(), 0));
    }
    for (auto [off, n] : live)
        a.Free(off, n);
    assert(a.Unused() && a.FreeBlocks() == 1 && a.LargestFree() == cap);
    a.Free(0, 100);
    a.Free(cap - 1, 2);
    assert(a.FreeTotal() == cap && a.FreeBlocks() == 1);
    std::cout << "30,000 randomized allocator operations match bitmap oracle\n";
}

// Fragmented workload: alternating 4/64-element allocations, release every
// small span, then repeatedly allocate a large tail span and free it.
static void AllocatorBench() {
    constexpr uint32_t n = 12000, cap = n * 68 + 8192;
    RangeAllocator a(cap);
    std::vector<uint32_t> smallOffsets;
    std::map<uint32_t, uint32_t> firstFit;
    uint32_t off = 0;
    for (uint32_t i = 0; i < n; ++i) {
        assert(a.Alloc(4, off));
        smallOffsets.push_back(off);
        assert(a.Alloc(64, off));
    }
    for (uint32_t x : smallOffsets) {
        a.Free(x, 4);
        firstFit[x] = 4;
    }
    firstFit[n * 68] = 8192;
    uint64_t probes = 0;
    auto start = std::chrono::steady_clock::now();
    for (unsigned j = 0; j < 5000; ++j) {
        for (auto const& [o, len] : firstFit) {
            ++probes;
            if (len >= 256) {
                assert(o == n * 68);
                break;
            }
        }
    }
    auto mid = std::chrono::steady_clock::now();
    for (unsigned j = 0; j < 5000; ++j) {
        assert(a.Alloc(256, off));
        assert(off == n * 68);
        a.Free(off, 256);
    }
    auto end = std::chrono::steady_clock::now();
    std::cout << "Fragmented arena: " << probes
              << " linear range probes; indexed allocations+frees 5000; baseline search ms "
              << std::chrono::duration<double, std::milli>(mid - start).count()
              << ", indexed allocate/free ms " << std::chrono::duration<double, std::milli>(end - mid).count()
              << "\n";
}

static void IdTest() {
    FrameIdSet ids;
    std::unordered_set<uint32_t> ref;
    std::mt19937 rng(42);
    for (unsigned round = 0; round < 300; ++round) {
        ids.Clear();
        ref.clear();
        for (unsigned i = 0; i < 4000; ++i) {
            const uint32_t x = rng() % 2000;
            assert(ids.Insert(x) == ref.insert(x).second);
        }
        assert(ids.Insert(UINT32_MAX) == ref.insert(UINT32_MAX).second);
    }
    std::cout << "1,200,000 frame ID inserts match unordered_set\n";
}

static void Build(Tessellator& t, unsigned side, bool retain) {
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
static void PoolTest() {
    ReusableObjectPool<Tessellator> pool(4, 16u << 20);
    Tessellator ref;
    const Tessellator* previous = nullptr;
    for (unsigned i = 0; i < 120; ++i) {
        auto m = pool.Acquire();
        if (previous)
            assert(previous == m.get());
        Build(ref, 16, false);
        Build(*m, 16, true);
        assert(m->Vertices().size() == ref.Vertices().size());
        assert(std::memcmp(m->Vertices().data(), ref.Vertices().data(),
                           ref.Vertices().size() * sizeof(Vertex)) == 0);
        for (int l = 0; l < kRenderLayerCount; ++l)
            assert(m->Indices(static_cast<RenderLayer>(l)) == ref.Indices(static_cast<RenderLayer>(l)));
        m->packStamp = 123;
        m->packVertices.assign(128, 7);
        previous = m.get();
        auto consumer = m;
        m.reset();
        assert(pool.RetainedBytes() == 0);
        consumer.reset();
        assert(pool.RetainedBytes() && pool.RetainedBytes() <= (16u << 20));
    }
    auto obj = pool.Acquire();
    obj->Begin();
    assert(obj->packStamp == 0 && obj->packVertices.empty());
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
    assert(concurrent.RetainedBytes() <= 1u << 20);
    std::shared_ptr<Dummy> late;
    {
        ReusableObjectPool<Dummy> dying(2, 1024);
        late = dying.Acquire();
        late->bytes.resize(2048);
    }
    late.reset();
    std::cout
        << "120 identical pooled/unpooled tessellations, 80,000 cross-thread leases, and late-release test passed\n";
}
static void RegionalMeshTest() {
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
    assert(mesh::GreedyRectangles(cells, match, true, false).count == 5);
    assert(mesh::GreedyRectangles(cells, match).count == 4);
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
    assert(vertices.size() == 16 && indices.size() == 24 && tess.MergedAway() == 28);
    auto pending = cells;
    for (size_t i = 0; i < vertices.size(); i += 4) {
        float x0 = vertices[i].x, x1 = x0, z0 = vertices[i].z, z1 = z0;
        for (size_t j = i; j < i + 4; ++j) {
            x0 = std::min(x0, vertices[j].x);
            x1 = std::max(x1, vertices[j].x);
            z0 = std::min(z0, vertices[j].z);
            z1 = std::max(z1, vertices[j].z);
            assert(vertices[j].rgba == 0xffffffffu && vertices[j].light == PackLight(0, 15));
        }
        for (int z = int(z0); z < int(z1); ++z)
            for (int x = int(x0); x < int(x1); ++x) {
                const auto bit = uint16_t(1u << x);
                assert(pending[z] & bit);
                pending[z] &= uint16_t(~bit);
            }
    }
    for (const auto row : pending)
        assert(row == 0);
    for (const auto index : indices)
        assert(index < vertices.size());
    std::cout << "Regional tessellation: 32 unit faces -> 4 exact quads (8 triangles)\n";
}
static void HalfLayoutTest() {
    Tessellator tess;
    std::mt19937 rng(48259);
    unsigned comparisons = 0, fullLayouts = 0, uvOnly = 0, fullPrecision = 0;
    for (int i = 0; i < 2000; ++i) {
        tess.Begin();
        assert(!tess.PreparedHalfLayout().known);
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
        assert(!tess.PreparedHalfLayout().known);
        tess.End(true);
        tess.ComputeBounds();
        const auto layout = tess.PreparedHalfLayout();
        assert(layout.known);
        fullLayouts += layout.position;
        uvOnly += layout.uv && !layout.position;
        fullPrecision += !layout.uv;
        for (bool checkPosition : {false, true}) {
            const auto expected = gpu::CheckHalfTerrainLayout(tess.Vertices(), checkPosition);
            const auto actual = gpu::PreparedHalfTerrainLayout(tess, checkPosition);
            assert(expected.uv == actual.uv && expected.position == actual.position);
            ++comparisons;
        }
    }
    assert(fullLayouts && uvOnly && fullPrecision);
    std::cout << comparisons << " worker-prepared compact layout comparisons passed (" << fullLayouts
              << " half position, " << uvOnly << " half UV, " << fullPrecision << " full precision meshes)\n";
}

int main() {
    HalfLayoutTest();
    RegionalMeshTest();
    AllocatorTest();
    AllocatorBench();
    IdTest();
    PoolTest();
}
