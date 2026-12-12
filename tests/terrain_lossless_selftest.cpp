#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/gfx/FrustumPlanes.hpp"
#include "client/systems/renderer/gpu/CaveTraversal.hpp"
#include "client/systems/renderer/gpu/TerrainGather.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>

using namespace perlin;
using namespace perlin::gpu;
using Clock = std::chrono::steady_clock;

// Original cave traversal: queue every attempted move, reject duplicates
// when dequeued, test connectivity independently for each exit direction.
struct OldCave {
    size_t scratchBytes = 0;
    struct Move {
        int x, z, s;
        uint8_t dir, dirs;
    };
    std::vector<uint8_t> entered;
    std::vector<uint32_t> reached;
    std::vector<Move> moves;
    std::span<const uint32_t> Walk(int w, int d, int h, int sx, int sz, int ss,
                                   const std::vector<uint16_t>& conn) {
        const auto column = [w](int x, int z) {
            return size_t(z) * w + x;
        };
        entered.assign(size_t(w) * d * h, 0);
        reached.assign(size_t(w) * d, 0);
        const auto connected = [&](int x, int z, int s, int a, int b) {
            if (a == b)
                return false;
            if (a > b)
                std::swap(a, b);
            return ((conn[column(x, z) * h + s] >> (a * (11 - a) / 2 + b - a - 1)) & 1) != 0;
        };
        constexpr int dx[6] = {0, 0, 0, 0, -1, 1}, dz[6] = {0, 0, -1, 1, 0, 0}, ds[6] = {-1, 1, 0, 0, 0, 0};
        moves.clear();
        reached[column(sx, sz)] |= 1u << ss;
        for (int i = 0; i < 6; ++i)
            moves.push_back({sx, sz, ss, uint8_t(i), uint8_t(1u << i)});
        size_t head = 0;
        while (head < moves.size()) {
            const Move m = moves[head++];
            const int nx = m.x + dx[m.dir], nz = m.z + dz[m.dir], ns = m.s + ds[m.dir];
            if (nx < 0 || nx >= w || nz < 0 || nz >= d || ns < 0 || ns >= h)
                continue;
            const int entry = m.dir ^ 1;
            uint8_t& done = entered[column(nx, nz) * h + ns];
            if (done & (1u << entry))
                continue;
            done |= uint8_t(1u << entry);
            reached[column(nx, nz)] |= 1u << ns;
            for (int i = 0; i < 6; ++i) {
                if (m.dirs & (1u << (i ^ 1)))
                    continue;
                if (!connected(nx, nz, ns, entry, i))
                    continue;
                moves.push_back({nx, nz, ns, uint8_t(i), uint8_t(m.dirs | (1u << i))});
            }
        }
        for (int z = sz - 1; z <= sz + 1; ++z)
            for (int x = sx - 1; x <= sx + 1; ++x) {
                if (x < 0 || x >= w || z < 0 || z >= d)
                    continue;
                for (int s = ss - 1; s <= ss + 1; ++s)
                    if (s >= 0 && s < h)
                        reached[column(x, z)] |= 1u << s;
            }
        scratchBytes =
            entered.capacity() + reached.capacity() * sizeof(uint32_t) + moves.capacity() * sizeof(Move);
        return reached;
    }
};

static void TestCave() {
    std::mt19937 rng(732192);
    CaveTraversal scratch;
    OldCave old;
    for (int i = 0; i < 1800; ++i) {
        const int w = 1 + rng() % 14, d = 1 + rng() % 14, h = 1 + rng() % 32;
        std::vector<uint16_t> conn(size_t(w) * d * h);
        for (auto& c : conn) {
            const unsigned mode = rng() % 8;
            c = mode < 3 ? 0x7fff : mode < 5 ? 0 : static_cast<uint16_t>(rng());
        }
        const int x = rng() % w, z = rng() % d, s = rng() % h;
        const auto a = old.Walk(w, d, h, x, z, s, conn);
        const auto b = scratch.Walk(w, d, h, x, z, s, [&](size_t col, int section) {
            return conn[col * h + section];
        });
        assert(std::equal(a.begin(), a.end(), b.begin(), b.end()));
    }
    std::cout << "1800 randomized cave grids: identical reached-section masks\n";
    constexpr int w = 65, d = 65, h = 24;
    std::vector<uint16_t> open(size_t(w) * d * h, 0x7fff);
    CaveTraversal large;
    old.Walk(w, d, h, w / 2, d / 2, h / 2, open);
    large.Walk(w, d, h, w / 2, d / 2, h / 2, [&](size_t col, int section) {
        return open[col * h + section];
    });
    size_t sum = 0;
    auto start = Clock::now();
    for (int i = 0; i < 4; ++i) {
        const auto a = old.Walk(w, d, h, w / 2 + i, d / 2, h / 2, open);
        sum += a[0];
    }
    auto mid = Clock::now();
    for (int i = 0; i < 4; ++i) {
        const auto b = large.Walk(w, d, h, w / 2 + i, d / 2, h / 2, [&](size_t col, int section) {
            return open[col * h + section];
        });
        sum -= b[0];
        assert(std::all_of(b.begin(), b.end(), [](auto v) {
            return v == ((1u << h) - 1);
        }));
    }
    auto end = Clock::now();
    assert(sum == 0);
    assert(large.ScratchBytes() < old.scratchBytes);
    std::cout << "65x65x24 open cave grid (4 traversals): original "
              << std::chrono::duration<double, std::milli>(mid - start).count() << " ms, optimized "
              << std::chrono::duration<double, std::milli>(end - mid).count() << " ms; scratch "
              << old.scratchBytes << " -> " << large.ScratchBytes() << " bytes\n";
}

static void OldGather(uint8_t* dst, const std::vector<Vertex>& v, const std::vector<uint32_t>& indices,
                      unsigned stride, bool half, std::vector<uint32_t>& order) {
    order.clear();
    order.reserve(indices.size() / 6 * 4);
    for (size_t i = 0; i + 5 < indices.size(); i += 6)
        for (unsigned k : {0u, 1u, 2u, 5u})
            order.push_back(std::min(indices[i + k], uint32_t(v.size() - 1)));
    for (uint32_t n : order) {
        if (half)
            PackHalfUv(v[n], dst);
        else
            std::memcpy(dst, &v[n], stride);
        dst += stride;
    }
}
static void TestHalf() {
    for (unsigned h = 0; h < 65536; ++h) {
        const int e = (h >> 10) & 31, frac = h & 1023;
        if (e == 31)
            continue;
        float f = e == 0 ? std::ldexp(float(frac), -24) : std::ldexp(float(1024 + frac), e - 25);
        if (h & 0x8000)
            f = -f;
        const bool valid = e != 0 || frac == 0;
        assert(ExactNormalHalf(f) == valid);
        if (valid)
            assert(ValidatedNormalHalf(f) == h);
    }
    std::mt19937 rng(54321);
    for (unsigned i = 0; i < 1000000; ++i) {
        const float f = std::bit_cast<float>(static_cast<uint32_t>(rng()));
        uint16_t h = 0;
        const bool valid = ExactHalf(f, h) && (!(h & 0x7fffu) || (h & 0x7c00u));
        assert(ExactNormalHalf(f) == valid);
        if (valid)
            assert(ValidatedNormalHalf(f) == h);
    }
    std::cout
        << "All finite half encodings and 1 million float patterns: identical UV eligibility and encoding\n";
}

static void TestPositionPacking() {
    std::mt19937 rng(89173);
    std::vector<Vertex> vertices(4096);
    std::vector<uint32_t> indices;
    for (auto& v : vertices) {
        v = {};
        v.x = float(int(rng() % 1024) - 512) / 8;
        v.y = float(int(rng() % 1024) - 512) / 8;
        v.z = float(int(rng() % 1024) - 512) / 8;
        v.u = float(rng() % 1024) / 1024;
        v.v = float(rng() % 1024) / 1024;
        v.rgba = rng();
        v.light = rng();
        assert(HalfPosition(v) && HalfUv(v));
    }
    for (uint32_t q = 0; q < 100000; ++q) {
        const uint32_t base = (rng() % (vertices.size() / 4)) * 4;
        if (q % 3 == 0)
            indices.insert(indices.end(), {base + 1, base + 2, base + 3, base + 1, base + 3, base});
        else
            indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    std::vector<uint8_t> data(indices.size() / 6 * 4 * 20);
    GatherTerrainVertices(data.data(), vertices, indices, 20, true, true);
    size_t off = 0;
    for (size_t q = 0; q < indices.size(); q += 6) {
        for (uint32_t v : {indices[q], indices[q + 1], indices[q + 2], indices[q + 5]}) {
            const auto& x = vertices[v];
            uint16_t expected[4]{}, uv[2]{};
            assert(ExactHalf(x.x, expected[0]) && ExactHalf(x.y, expected[1]) && ExactHalf(x.z, expected[2]));
            expected[3] = 0x3c00;
            assert(ExactHalf(x.u, uv[0]) && ExactHalf(x.v, uv[1]));
            assert(std::memcmp(data.data() + off, expected, 8) == 0);
            assert(std::memcmp(data.data() + off + 8, &x.rgba, 4) == 0);
            assert(std::memcmp(data.data() + off + 12, uv, 4) == 0);
            assert(std::memcmp(data.data() + off + 16, &x.light, 4) == 0);
            off += 20;
        }
    }
    auto invalid = vertices[0];
    invalid.x = 4097.0f;
    assert(!HalfPosition(invalid));
    invalid.x = 0.000000059604644775390625f;
    assert(!HalfPosition(invalid));
    invalid.x = std::numeric_limits<float>::infinity();
    assert(!HalfPosition(invalid));
    invalid.x = std::numeric_limits<float>::quiet_NaN();
    assert(!HalfPosition(invalid));
    std::cout << "100000 exact position-packed quads, 20 bytes/vertex vs 24 (16.7% fewer)\n";
}

static void TestGather() {
    std::mt19937 rng(6832);
    std::vector<Vertex> v(65536);
    for (auto& vert : v) {
        vert = {float(int(rng() % 8192) - 4096),
                float(rng() % 512),
                float(int(rng() % 8192) - 4096),
                uint32_t(rng()),
                float(int(rng() % 65) - 32) * 0.25f,
                float(int(rng() % 65) - 32) * 0.25f,
                uint32_t(rng()),
                uint32_t(rng()),
                float(rng() % 4096),
                .25f,
                .75f,
                float(rng() % 100) * .125f};
    }
    std::vector<uint32_t> ix;
    for (uint32_t j = 0; j < 65536; j += 4) {
        const uint32_t base = (rng() % (v.size() / 4)) * 4;
        if (rng() % 5 == 0)
            ix.insert(ix.end(), {base + 1, base + 2, base + 3, base + 1, base + 3, base});
        else
            ix.insert(ix.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    // Exercise original clipping semantics as well as flipped and ordinary quads.
    ix.insert(ix.end(), {0, UINT32_MAX, 2, 0, 2, 3});
    std::vector<uint32_t> order;
    for (unsigned stride : {48u, 28u, 24u}) {
        std::vector<uint8_t> a(ix.size() / 6 * 4 * stride), b(a.size());
        OldGather(a.data(), v, ix, stride, stride == 24, order);
        GatherTerrainVertices(b.data(), v, ix, stride, stride == 24);
        assert(a == b);
        auto start = Clock::now();
        for (int r = 0; r < 50; ++r)
            OldGather(a.data(), v, ix, stride, stride == 24, order);
        auto mid = Clock::now();
        for (int r = 0; r < 50; ++r)
            GatherTerrainVertices(b.data(), v, ix, stride, stride == 24);
        auto end = Clock::now();
        assert(a == b);
        std::cout << "Terrain gather stride " << stride << ": identical bytes, original "
                  << std::chrono::duration<double, std::milli>(mid - start).count() << " ms, optimized "
                  << std::chrono::duration<double, std::milli>(end - mid).count() << " ms\n";
    }
    // Shader extension payloads have arbitrary strides, independent of terrain layout.
    for (size_t stride : {1u, 12u, 44u, 64u}) {
        std::vector<uint8_t> extra(v.size() * stride), a(order.size() * stride), b(a.size());
        for (auto& c : extra)
            c = uint8_t(rng());
        for (size_t i = 0; i < order.size(); ++i)
            std::memcpy(a.data() + i * stride, extra.data() + size_t(order[i]) * stride, stride);
        GatherTerrainBytes(b.data(), extra.data(), uint32_t(v.size()), ix, stride, stride);
        assert(a == b);
    }
    std::cout << "Removed vertex-order scratch: " << order.capacity() * sizeof(uint32_t)
              << " bytes in this workload\n";
}

static void TestFrustum() {
    std::mt19937 rng(72);
    for (unsigned i = 0; i < 100000; ++i) {
        float p[6][4];
        for (auto& plane : p)
            for (float& x : plane)
                x = float(int(rng() % 129) - 64) / 16;
        float x0 = float(int(rng() % 2000) - 1000), y0 = float(int(rng() % 2000) - 1000),
              z0 = float(int(rng() % 2000) - 1000);
        float x1 = x0 + rng() % 32, y1 = y0 + rng() % 32, z1 = z0 + rng() % 32;
        if (i % 7 == 0)
            p[0][0] = 0;
        if (i % 17 == 0)
            p[1][1] = std::numeric_limits<float>::quiet_NaN();
        bool outside = false;
        for (const auto& plane : p) {
            const float maxDistance = plane[0] * (plane[0] >= 0 ? x1 : x0) +
                                      plane[1] * (plane[1] >= 0 ? y1 : y0) +
                                      plane[2] * (plane[2] >= 0 ? z1 : z0) + plane[3];
            if (maxDistance < 0) {
                outside = true;
                break;
            }
        }
        assert(FrustumVisible(p, x0, y0, z0, x1, y1, z1) == !outside);
    }
    std::cout << "100000 frustum comparisons: identical outside tests\n";
}
int main() {
    TestFrustum();
    TestHalf();
    TestGather();
    TestPositionPacking();
    TestCave();
}
