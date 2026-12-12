#include "client/systems/gfx/GreedyRectangles.hpp"
#include "client/systems/renderer/chunk/DirtyMeshColumns.hpp"
#include "client/systems/renderer/chunk/MeshDemandView.hpp"
#include "client/systems/renderer/gpu/PassFusionSearch.hpp"
#include "client/systems/renderer/gpu/RecentMaterialGroups.hpp"
#include "client/systems/renderer/gpu/RecentSkinJobs.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace {
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (0)
    using Clock = std::chrono::steady_clock;
    using Columns = std::vector<std::pair<int, int>>;

    struct FaceGrid {
        std::array<uint16_t, 16> rows{};
        std::array<int, 256> material{}, shade{};
        int stepX = 0, stepY = 0;
        bool Match(int a, int b, int dx, int dy) const {
            return material[a] == material[b] && shade[b] == shade[a] + dx * stepX + dy * stepY;
        }
    };

    std::vector<FaceGrid> Grids() {
        std::vector<FaceGrid> grids(20000);
        std::mt19937 rng(974931);
        for (size_t n = 0; n < grids.size(); ++n) {
            auto& g = grids[n];
            g.stepX = int(rng() % 5) - 2;
            g.stepY = int(rng() % 5) - 2;
            for (int y = 0; y < 16; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const int cell = y * 16 + x;
                    const unsigned density = 35 + n % 65;
                    const bool filled =
                        n % 5 == 0 ? (x < 4 || y < 4 || (x > 7 && y > 5)) : rng() % 100 < density;
                    if (filled)
                        g.rows[y] |= uint16_t(1u << x);
                    g.material[cell] = n % 4 == 0 ? rng() % 4 : n % 4 == 1 ? x / 4 : 0;
                    g.shade[cell] = x * g.stepX + y * g.stepY + (n % 7 == 0 ? int(rng() % 3) : 0);
                }
            }
        }
        return grids;
    }

    void ValidatePlan(const FaceGrid& g, const perlin::mesh::RectanglePlan& plan) {
        auto pending = g.rows;
        for (unsigned i = 0; i < plan.count; ++i) {
            const auto rect = plan.rectangles[i];
            const int x = rect.cell % 16, y = rect.cell / 16;
            CHECK(rect.width && rect.height && x + rect.width <= 16 && y + rect.height <= 16);
            for (int dy = 0; dy < rect.height; ++dy) {
                for (int dx = 0; dx < rect.width; ++dx) {
                    const auto bit = uint16_t(1u << (x + dx));
                    CHECK(pending[y + dy] & bit);
                    CHECK(g.Match(rect.cell, (y + dy) * 16 + x + dx, dx, dy));
                    pending[y + dy] &= uint16_t(~bit);
                }
            }
        }
        CHECK(std::ranges::all_of(pending, [](uint16_t row) {
            return row == 0;
        }));
    }

    auto Plan(const FaceGrid& g, bool combine) {
        return perlin::mesh::GreedyRectangles(
            g.rows,
            [&](int a, int b, int dx, int dy) {
                return g.Match(a, b, dx, dy);
            },
            true, combine);
    }

    void Terrain() {
        const auto grids = Grids();
        uint64_t before = 0, after = 0;
        size_t improved = 0;
        for (const auto& g : grids) {
            const auto old = Plan(g, false), next = Plan(g, true);
            CHECK(next.count <= old.count);
            ValidatePlan(g, next);
            before += old.count;
            after += next.count;
            improved += next.count < old.count;
        }
        CHECK(improved > 0);
        std::printf("20000 face grids: %llu -> %llu triangles; %zu improved planes\n",
                    static_cast<unsigned long long>(2 * before), static_cast<unsigned long long>(2 * after),
                    improved);
        // Repeat both algorithms over identical inputs. Timings are diagnostic,
        // not a pass/fail condition and not a frame-rate measurement.
        for (bool combine : {false, true}) {
            const auto start = Clock::now();
            uint64_t count = 0;
            for (int repeat = 0; repeat < 3; ++repeat)
                for (const auto& g : grids)
                    count += Plan(g, combine).count;
            std::printf("rectangle planning %s: %.3f ms (%llu quads)\n", combine ? "regional" : "two-axis",
                        std::chrono::duration<double, std::milli>(Clock::now() - start).count(),
                        static_cast<unsigned long long>(count));
        }
    }

    void ReferenceColumns(const perlin::MeshDemandView& view, const Columns& dirty, Columns& out) {
        out.clear();
        for (const auto& [x, z] : dirty) {
            if (!view.NearBoundary(x, z))
                continue;
            perlin::VisitDirtyNeighbors(x, z, [&](int a, int b) {
                out.emplace_back(a, b);
            });
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

    void NewColumns(const perlin::MeshDemandView& view, const Columns& dirty, perlin::DirtyMeshColumns& grid,
                    Columns& out) {
        CHECK(grid.Reset(view.x, view.z, view.radius));
        for (const auto& [x, z] : dirty)
            if (view.NearBoundary(x, z))
                grid.AddNeighborhood(x, z);
        out.clear();
        grid.VisitColumns([&](int a, int b) {
            out.emplace_back(a, b);
        });
    }

    void DirtyColumns() {
        std::mt19937 rng(392741);
        perlin::DirtyMeshColumns grid;
        Columns dirty, expected, actual;
        size_t total = 0;
        for (int n = 0; n < 4000; ++n) {
            const int origin = n % 7 == 0   ? std::numeric_limits<int>::min()
                               : n % 7 == 1 ? std::numeric_limits<int>::max()
                                            : int(rng() % 100000) - 50000;
            const perlin::MeshDemandView view{origin, -300 + n, 1 + int(rng() % 128)};
            dirty.clear();
            const int extent = view.radius + 8;
            const size_t count = rng() % 700;
            for (size_t i = 0; i < count; ++i) {
                const int64_t x = int64_t(view.x) + int(rng() % (2 * extent)) - extent;
                const int z = view.z + int(rng() % (2 * extent)) - extent;
                dirty.emplace_back(static_cast<int>(std::clamp(x, int64_t(std::numeric_limits<int>::min()),
                                                               int64_t(std::numeric_limits<int>::max()))),
                                   z);
            }
            ReferenceColumns(view, dirty, expected);
            NewColumns(view, dirty, grid, actual);
            CHECK(expected == actual);
            total += actual.size();
        }
        CHECK(!grid.Reset(0, 0, 0) && !grid.Reset(0, 0, 129));
        std::printf("4000 dirty batches, %zu ordered column visits identical\n", total);
        const perlin::MeshDemandView view{0, 0, 128};
        dirty.clear();
        for (int i = 0; i < 4096; ++i)
            dirty.emplace_back(int(rng() % 80) - 40, int(rng() % 80) - 40);
        for (bool dense : {false, true}) {
            const auto start = Clock::now();
            size_t count = 0;
            for (int i = 0; i < 300; ++i) {
                if (dense)
                    NewColumns(view, dirty, grid, actual);
                else
                    ReferenceColumns(view, dirty, actual);
                count += actual.size();
            }
            std::printf("dirty columns %s: %.3f ms (%zu visits)\n", dense ? "bit rows" : "sort/unique",
                        std::chrono::duration<double, std::milli>(Clock::now() - start).count(), count);
        }
    }

    void Materials() {
        using Cache = perlin::gpu::RecentMaterialGroups<unsigned, unsigned, 4>;
        Cache cache;
        std::array<unsigned, 4> fifo{};
        size_t cursor = 0, oldHits = 0, hits = 0;
        // Three recurrent materials interleaved with one-off skins/tiles.
        for (unsigned i = 0; i < 10000; ++i) {
            for (unsigned key : {1u, 2u, 3u, 4u + i}) {
                if (std::ranges::find(fifo, key) != fifo.end())
                    ++oldHits;
                else {
                    fifo[cursor] = key;
                    cursor = (cursor + 1) % fifo.size();
                }
                const auto found = cache.Find(key);
                if (found) {
                    CHECK(found == key + 1);
                    ++hits;
                } else
                    cache.Remember(key, key + 1);
            }
        }
        CHECK(hits > oldHits);
        cache.ForgetIf([](unsigned key) {
            return key == 2;
        });
        CHECK(!cache.Find(2) && cache.Find(1) == 2 && cache.Find(3) == 4);
        cache.Remember(2, 19);
        CHECK(cache.Find(2) == 19 && cache.Find(1) == 2);
        cache.Clear();
        CHECK(!cache.Find(1) && !cache.Find(2));
        std::printf("40000 material requests: %zu -> %zu cache hits; invalidation passed\n", oldHits, hits);
    }

    void SkinHistory() {
        using namespace perlin::gpu;
        SkinPoseBytes poses, previous;
        std::array<uint8_t, 256> a{}, b{};
        a.fill(77);
        b.fill(22);
        size_t offset = poses.Append(a.data(), a.size());
        CHECK(offset == 0);
        for (unsigned i = 0; i < 10000; ++i)
            CHECK(poses.Append(a.data(), a.size()) == offset);
        const size_t next = poses.Append(b.data(), b.size());
        CHECK(next == a.size());
        CHECK(poses.Matches(offset, a.data(), a.size()) && poses.Matches(next, b.data(), b.size()));
        poses.Swap(previous);
        CHECK(previous.Append(b.data(), b.size()) == next);
        poses.Reset();
        CHECK(poses.Append(b.data(), b.size()) == 0);
        struct Params {
            uint32_t outBase, tint;
        };
        SkinResultHistory<Params> history;
        poses.Reset();
        history.BeginCommit();
        for (unsigned i = 0; i < 200; ++i)
            history.Remember(1 + i, {i * 256, i}, poses.Append(a.data(), a.size()), a.size());
        history.EndCommit(poses);
        for (unsigned repeat = 0; repeat < 500; ++repeat) {
            for (unsigned i = 0; i < 200; ++i) {
                const unsigned j = repeat & 1 ? 199 - i : i;
                CHECK(history.Matches(1 + j, {j * 256, j}, a.data(), a.size()));
                CHECK(!history.Matches(1 + j, {j * 256 + 1, j}, a.data(), a.size()));
            }
        }
        history.Forget(101);
        CHECK(!history.Matches(101, {100 * 256, 100}, a.data(), a.size()));
        CHECK(history.Matches(102, {101 * 256, 101}, a.data(), a.size()));
        history.Clear();
        CHECK(!history.Matches(102, {101 * 256, 101}, a.data(), a.size()));
        std::puts("10000 repeated pose copies eliminated; 200000 exact history queries passed");
    }

    void Passes() {
        enum Kind { EmptyCompatible, DrawCompatible, Blocked, WrongTarget };
        const auto skip = [](Kind kind) {
            return kind == EmptyCompatible;
        };
        const auto compatible = [](Kind kind) {
            return kind == DrawCompatible;
        };
        using perlin::gpu::FindFusionAfterEmpty;
        std::mt19937 rng(28271);
        for (unsigned n = 0; n < 10000; ++n) {
            std::array<Kind, 12> passes{};
            for (auto& kind : passes)
                kind = static_cast<Kind>(rng() % 4);
            const size_t start = rng() % passes.size();
            size_t expected = start;
            for (size_t i = start; i < passes.size(); ++i) {
                if (passes[i] == EmptyCompatible)
                    continue;
                if (passes[i] == DrawCompatible && i > start)
                    expected = i;
                break;
            }
            CHECK(FindFusionAfterEmpty(std::span<const Kind>(passes), start, skip, compatible) == expected);
        }
        std::puts("10000 pass sequences: incompatible and synchronization boundaries preserved");
    }
}

int main() {
    Terrain();
    DirtyColumns();
    Materials();
    SkinHistory();
    Passes();
}
