#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/terrain/StaticDepthGrid.hpp"

#include "../support/ShaderPack.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <span>
#include <string>
#include <vector>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string_view>

namespace perlin::gpu {
    struct ChunkMeshStoreTestAccess {
        static uint64_t Selections(const ChunkMeshStore& store) {
            return store.selectionBuilds;
        }
        static uint64_t ColumnBuilds(const ChunkMeshStore& store) {
            return store.columnBuilds;
        }
        static uint64_t Runs(const ChunkMeshStore& store) {
            return store.runBuilds;
        }
        static size_t SectionCapacity(const ChunkMeshStore& store) {
            return store.selections[store.selected].sectionMasks.capacity();
        }
        static void SetDepthBounds(ChunkMeshStore& store, int x, int z) {
            auto& chunk = store.chunks.at(ChunkMeshStore::Key(x, z));
            chunk.sectionDepth.resize(chunk.sections.size());
            for (auto& section : chunk.sectionDepth) {
                section.depthMin = section.depthMax = glm::vec3(0.f);
                section.depthBounds = true;
            }
            ++store.meshEpoch;
        }
        static size_t Capacity(const ChunkMeshStore& store) {
            size_t bytes = 0;
            for (const auto& selection : store.selections) {
                bytes += selection.visible.capacity() * sizeof(ChunkMeshStore::Visible);
                bytes += selection.sectionMasks.capacity() * sizeof(uint64_t);
                for (const auto& run : selection.runs)
                    bytes += run.runs.capacity() * sizeof(ChunkMeshStore::Run);
            }
            return bytes;
        }
        static void Ranges(ChunkMeshStore& store, bool enabled) {
            for (auto& [key, chunk] : store.chunks) {
                if (enabled)
                    chunk.PrepareLayerRanges();
                else
                    chunk.contiguous.fill(false);
            }
            Miss(store);
        }
        static void Close(ChunkMeshStore& store) {
            for (auto& [key, chunk] : store.chunks) {
                chunk.conn = {};
                for (int section = 0; section < 8; ++section)
                    chunk.conn.Append(0);
            }
            store.generation++;
        }
        static void Forget(ChunkMeshStore& store, int x, int z) {
            store.chunks.at(ChunkMeshStore::Key(x, z)).conn = {};
            store.generation++;
            store.caveLastRun = -1;
        }
        static void Miss(ChunkMeshStore& store) {
            store.selections[store.selected].valid = false;
        }
        static void ReplaceSurface(ChunkMeshStore& store, int x, int z) {
            store.chunks.at(ChunkMeshStore::Key(x, z)).surfaceRevision = ++store.meshEpoch;
        }
        static void RelocateSurface(ChunkMeshStore& store, int x, int z) {
            store.chunks.at(ChunkMeshStore::Key(x, z)).vOff += 4;
            ++store.meshEpoch;
        }
        static void Synthetic(ChunkMeshStore& store, int radius) {
            store.Clear();
            for (int z = -radius; z <= radius; z++)
                for (int x = -radius; x <= radius; x++) {
                    ChunkMeshStore::Chunk chunk;
                    chunk.page = ((x + radius) + (z + radius) * (radius * 2 + 1)) % 4;
                    chunk.cx = x;
                    chunk.cz = z;
                    chunk.minY = 0;
                    chunk.maxY = 128;
                    chunk.visMin = 0;
                    for (int layer = 0; layer < 8; ++layer)
                        chunk.conn.Append(0x7FFF);
                    for (int layer = 0; layer < kRenderLayerCount; layer++) {
                        chunk.iOff[layer] = static_cast<uint32_t>(
                            ((z + radius) * (radius * 2 + 1) + x + radius) * 300 + layer * 48);
                        chunk.layerCount[layer] = 48;
                    }
                    for (int sy = 0; sy < 8; sy++) {
                        ChunkMeshStore::Section section;
                        section.sy = sy;
                        section.minY = static_cast<float>(sy * 16);
                        section.maxY = section.minY + 16;
                        section.start.fill(static_cast<uint32_t>(sy * 6));
                        section.count.fill(6);
                        chunk.sections.push_back(section);
                    }
                    chunk.PrepareLayerRanges();
                    auto& stored = store.chunks[ChunkMeshStore::Key(x, z)] = std::move(chunk);
                    store.IndexChunk(stored);
                }
            store.meshEpoch++;
            store.generation++;
        }
    };
}

namespace {
    using namespace perlin;
    using Store = gpu::ChunkMeshStore;
    using Access = gpu::ChunkMeshStoreTestAccess;

    Frustum All() {
        Frustum f{};
        for (auto& plane : f.planes)
            plane[3] = 1;
        f.Refresh();
        return f;
    }
    bool Same(std::span<const Store::Run> a, std::span<const Store::Run> b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
            if (a[i].page != b[i].page || a[i].first != b[i].first || a[i].count != b[i].count)
                return false;
        return true;
    }
    struct Query {
        Frustum frustum = All();
        float x = .23f, y = 4.5f, z = .37f;
        int radius = 20;
        bool caves = false, translucent = false;
        double now = 1;
        void Apply(Store& store) const {
            store.Select(frustum, x, y, z, radius, caves, now, translucent);
        }
        void Probe(Store& store) const {
            store.ProbeSceneEpoch(frustum, x, y, z, radius, caves, now);
        }
    };
    using RunSet = std::array<std::vector<Store::Run>, kRenderLayerCount>;
    RunSet Runs(Store& store, bool reverse, const float* faceCamera = nullptr) {
        RunSet result;
        for (int layer = 0; layer < kRenderLayerCount; layer++)
            store.CollectRuns(static_cast<RenderLayer>(layer), reverse, result[layer], faceCamera);
        return result;
    }
    bool Same(const RunSet& a, const RunSet& b) {
        for (int i = 0; i < kRenderLayerCount; i++)
            if (!Same(a[i], b[i]))
                return false;
        return true;
    }
    uint64_t Indices(const RunSet& set) {
        uint64_t sum = 0;
        for (const auto& layer : set)
            for (const auto& run : layer)
                sum += run.count;
        return sum;
    }
    void Differential(Store& store, const Query& query, const char* description) {
        for (bool reverse : {false, true})
            for (bool faces : {false, true}) {
                const float camera[] = {query.x, query.y, query.z};
                query.Apply(store);
                const RunSet first = Runs(store, reverse, faces ? camera : nullptr);
                query.Apply(store);
                const RunSet admitted = Runs(store, reverse, faces ? camera : nullptr);
                const auto selections = Access::Selections(store), runs = Access::Runs(store);
                query.Apply(store);
                const RunSet hit = Runs(store, reverse, faces ? camera : nullptr);
                EXPECT_EQ(Access::Selections(store), selections)
                    << "exact same selection reuses its CPU description";
                EXPECT_EQ(Access::Runs(store), runs) << "exact same per-layer runs are reused";
                Access::Miss(store);
                query.Apply(store);
                const RunSet rebuilt = Runs(store, reverse, faces ? camera : nullptr);
                EXPECT_TRUE(Same(first, admitted)) << description;
                EXPECT_TRUE(Same(first, hit)) << description;
                EXPECT_TRUE(Same(hit, rebuilt)) << description;
            }
    }

    void MakeMesh(Tessellator& tess, int cx, int cz, int quads = 1, uint16_t connectivity = 0x7FFF) {
        tess.Begin();
        for (int sy = 0; sy < 2; sy++) {
            tess.EnterSection(sy);
            tess.AddVisibility(sy, connectivity);
            for (int layer = 0; layer < kRenderLayerCount; layer++) {
                tess.SetLayer(static_cast<RenderLayer>(layer));
                for (int i = 0; i < quads; i++) {
                    const float x = static_cast<float>(cx * 16) + i * 2.f;
                    const float z = static_cast<float>(cz * 16) + layer * 2.f;
                    const float y = static_cast<float>(sy * 16 + 1);
                    const float vertices[4][3] = {{x, y, z}, {x + 1, y, z}, {x + 1, y + 1, z}, {x, y + 1, z}};
                    const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
                    const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
                    tess.AddQuad(vertices, colors, uv, false, 0.f, 15.f);
                }
            }
        }
        tess.End();
    }

    TEST(ChunkVisibility, CaveRefreshInterval) {
        Store store;
        Access::Synthetic(store, 2);
        Query query;
        query.x = 16;
        query.caves = true;
        query.now = 0;
        query.Apply(store);
        const auto initial = store.CaveEpoch();
        store.Remove(false, -2, 0);
        query.now = std::nextafter(0.15, 0.0);
        query.Apply(store);
        EXPECT_EQ(store.CaveEpoch(), initial) << "mesh changes wait for the cave refresh interval";
        query.now = 0.15;
        query.Apply(store);
        EXPECT_EQ(store.CaveEpoch(), initial + 1) << "the exact deadline permits a refresh";
        query.y += 16;
        query.Apply(store);
        EXPECT_EQ(store.CaveEpoch(), initial + 2) << "entering a new section bypasses the interval";
        query.now += 60;
        query.Apply(store);
        EXPECT_EQ(store.CaveEpoch(), initial + 2) << "elapsed time alone does not invalidate cave visibility";
    }

    TEST(ChunkVisibility, CavesHideFromEveryHeightAndNextToUnknownColumns) {
        Store store;
        Access::Synthetic(store, 3);
        Access::Close(store); // rock: no view goes through a section
        Query query;
        query.caves = true;
        for (const float y : {140.0f, 300.0f, 2000.0f, 20000.0f}) {
            query.y = y;
            query.Apply(store);
            EXPECT_TRUE(store.SectionReached(2, 7, 2, true)) << "the surface from " << y;
            EXPECT_FALSE(store.SectionReached(2, 3, 2, true)) << "the rock below it from " << y;
        }
        Access::Forget(store, -3, -3);
        query.Apply(store);
        EXPECT_TRUE(store.SectionReached(-3, 3, -3, true)) << "a column that tells nothing stays visible";
        EXPECT_FALSE(store.SectionReached(2, 3, 2, true)) << "and opens no other one";
        store.Remove(false, 2, 2);
        query.now += 1;
        query.Apply(store);
        EXPECT_TRUE(store.SectionReached(2, 3, 2, true)) << "gone";
        EXPECT_FALSE(store.SectionReached(1, 2, 0, true)) << "not next to the hole";
    }

    TEST(ChunkVisibility, FullyReachedMeshSkipsSectionScratchAndPreservesCaveMask) {
        Store store;
        Access::Synthetic(store, 2);
        Query query;
        query.caves = true;
        query.Apply(store);
        EXPECT_EQ(Access::SectionCapacity(store), 0u);
        EXPECT_EQ(Indices(Runs(store, false)), 25u * 48u * kRenderLayerCount);
        EXPECT_TRUE(store.SectionReached(0, 7, 0, true));
        EXPECT_FALSE(store.SectionReached(0, 8, 0, true));

        Store::Chunk sparse;
        sparse.visMin = -4;
        for (int sy : {-5, -4, 7, 27, 28}) {
            Store::Section section{};
            section.sy = sy;
            sparse.sections.push_back(section);
        }
        sparse.PrepareLayerRanges();
        EXPECT_EQ(sparse.meshSectionBits, 1u | (1u << 11) | (1u << 31));
    }

    TEST(ChunkVisibility, CullRecordFlags) {
        Store store;
        Access::Synthetic(store, 0);
        auto chunk = store.ChunkMap().begin()->second;
        chunk.visMin = 1;
        chunk.secVis = 1;
        std::vector<Store::CullRecord> records;
        std::vector<Store::CullBucket> buckets;
        for (bool lod : {false, true}) {
            const std::array<gpu::CullColumn<Store::Chunk>, 1> columns{{{&chunk, 0, lod}}};
            for (bool caves : {false, true}) {
                store.BuildCullRecords(RenderLayer::Solid, records, buckets, caves, false, columns);
                ASSERT_EQ(records.size(), chunk.sections.size()) << "one cull record per solid section";
                for (size_t section = 0; section < records.size(); ++section) {
                    const bool hidden = caves && section > 1;
                    const uint32_t expected = lod ? 2u : static_cast<uint32_t>(hidden);
                    EXPECT_EQ(records[section].flags, expected)
                        << "chunk shader receives separate cave and LOD bits";
                }
            }
        }
    }

    TEST(ChunkVisibility, ProbeEpochFollowsVisibleTerrainAndItsAllocation) {
        Store store;
        Access::Synthetic(store, 4);
        const auto frustum = All();
        const auto probe = [&] {
            return store.ProbeSceneEpoch(frustum, 0.5f, 20.0f, 0.5f, 1, false, 1.0);
        };
        const auto original = probe();
        EXPECT_EQ(probe(), original);
        Access::ReplaceSurface(store, 4, 4);
        EXPECT_EQ(probe(), original);
        Access::ReplaceSurface(store, 0, 0);
        const auto replacement = probe();
        EXPECT_GT(replacement, original);
        Access::RelocateSurface(store, 0, 0);
        EXPECT_GT(probe(), replacement);
    }

    TEST(ChunkVisibility, ProbeSharesOnlyMatchingColumnsAcrossMotionAndTrim) {
        Store store, reference;
        Access::Synthetic(store, 10);
        Access::Synthetic(reference, 10);
        Query query;
        query.radius = 10;
        query.caves = true;
        for (int frame = 0; frame < 12; ++frame) {
            SCOPED_TRACE(frame);
            query.x = frame * 1.75f;
            query.z = frame * -0.5f;
            query.frustum.planes[0][0] = frame % 2 ? 1.f : -1.f;
            query.frustum.planes[1][1] = 1.f;
            query.frustum.planes[1][3] = -35.f;
            query.frustum.Refresh();
            query.Probe(store);
            const auto builds = Access::ColumnBuilds(store);
            if (frame == 2) {
                store.Remove(false, 0, 0);
                reference.Remove(false, 0, 0);
            } else if (frame == 4) {
                query.frustum.planes[0][0] *= -1.f;
                query.frustum.Refresh();
            } else if (frame == 6) {
                store.RequestTrim();
                reference.RequestTrim();
            } else if (frame == 8) {
                query.translucent = true;
            } else if (frame == 10) {
                query.x += 8.f;
            }
            query.Apply(store);
            query.Apply(reference);
            const bool separate = frame == 2 || frame == 4 || frame == 6 || frame == 8 || frame == 10;
            EXPECT_EQ(Access::ColumnBuilds(store), builds + separate);
            for (bool reverse : {false, true})
                EXPECT_EQ(Runs(store, reverse), Runs(reference, reverse));
            query.translucent = false;
        }
    }

    TEST(ChunkVisibility, HiddenSectionsLeaveEveryListAndReturn) {
        constexpr uint32_t kSectionIndices = 6 * kRenderLayerCount;
        Store store;
        Access::Synthetic(store, 1);
        store.TrackChanges(true);
        Query query;
        query.Apply(store);
        const RunSet whole = Runs(store, false);
        const auto epoch = store.MeshEpoch(), generation = store.Generation();

        // Nothing is meshed there, so nothing is published.
        const std::array<glm::ivec3, 2> absent{{{9, 0, 9}, {0, 40, 0}}};
        store.SetHiddenSections(absent);
        EXPECT_EQ(store.MeshEpoch(), epoch);
        EXPECT_EQ(store.Generation(), generation);

        const std::array<glm::ivec3, 3> cells{{{0, 3, 0}, {0, 3, 0}, {1, 7, -1}}};
        store.SetHiddenSections(cells);
        EXPECT_GT(store.MeshEpoch(), epoch) << "cached lists are keyed on the mesh epoch";
        EXPECT_GT(store.Generation(), generation) << "cached shadows are keyed on the generation";
        query.Apply(store);
        const RunSet some = Runs(store, false);
        EXPECT_EQ(Indices(whole) - Indices(some), 2u * kSectionIndices);
        for (const auto& run : some[0]) {
            const auto& chunk = store.ChunkMap().at(Store::KeyOf(0, 0));
            const uint32_t hidden = chunk.iOff[0] + 3 * 6;
            if (run.page == static_cast<uint32_t>(chunk.page))
                EXPECT_FALSE(run.first <= hidden && hidden < run.first + run.count);
        }
        uint32_t shadow = 0;
        store.ChunkMap().at(Store::KeyOf(0, 0)).EachLayerRange(0, [&](uint32_t, uint32_t count) {
            shadow += count;
        });
        EXPECT_EQ(shadow, 48u - 6u);

        std::vector<Store::Change> changes;
        bool cleared = false;
        store.TakeChanges(changes, cleared);
        EXPECT_EQ(changes.size(), 2u) << "the GPU culling pass gets only the two columns";

        size_t seen = 0, hidden = 0, drawn = 0;
        store.VisitSections({All(), 0.f, 0.f, 20, false}, 0, 0, -1,
                            [&](const glm::ivec3&, bool isDrawn, bool isHidden) {
                                ++seen;
                                hidden += isHidden;
                                drawn += isDrawn;
                            });
        EXPECT_EQ(seen, 9u * 8u);
        EXPECT_EQ(hidden, 2u);
        EXPECT_EQ(drawn, seen - hidden);

        const auto same = store.MeshEpoch();
        store.SetHiddenSections(cells);
        EXPECT_EQ(store.MeshEpoch(), same) << "the same list costs no rebuild";
        store.SetHiddenSections({});
        query.Apply(store);
        EXPECT_TRUE(Same(whole, Runs(store, false))) << "an empty list restores the exact draws";
    }

    TEST(ChunkVisibility, DepthRejectionDoesNotModifyProbeColumns) {
        Store store;
        Access::Synthetic(store, 0);
        Access::SetDepthBounds(store, 0, 0);
        Query query;
        query.Probe(store);
        const auto builds = Access::ColumnBuilds(store);
        gpu::StaticDepthGrid grid;
        grid.width = grid.height = 8;
        grid.depths = {1.f};
        store.Select(query.frustum, query.x, query.y, query.z, query.radius, query.caves, query.now, false,
                     &grid);
        EXPECT_EQ(Indices(Runs(store, false)), 0u);
        query.Apply(store);
        EXPECT_EQ(Indices(Runs(store, false)), 48u * kRenderLayerCount);
        EXPECT_EQ(Access::ColumnBuilds(store), builds);
    }

    TEST(ChunkVisibility, CachedRunsMatchForcedOnes) {
        Store store;
        Access::Synthetic(store, 4);
        Query q;
        for (bool reverse : {false, true}) {
            for (float bottom : {-1.f, 35.f, 127.f, 129.f}) {
                Query cut;
                cut.frustum.planes[0][1] = 1;
                cut.frustum.planes[0][3] = -bottom;
                cut.frustum.Refresh();
                Access::Ranges(store, false);
                cut.Apply(store);
                const auto split = Runs(store, reverse);
                Access::Ranges(store, true);
                cut.Apply(store);
                EXPECT_TRUE(Same(split, Runs(store, reverse)))
                    << "whole layers match individual section runs";
            }
        }
        Store::Chunk sparse;
        sparse.sections.resize(2);
        sparse.sections[0].count.fill(6);
        sparse.sections[1].start.fill(6);
        sparse.sections[1].count.fill(6);
        sparse.layerCount.fill(12);
        sparse.sections[1].start[0] = 12;
        sparse.PrepareLayerRanges();
        EXPECT_FALSE(sparse.contiguous[0]) << "noncontiguous ranges bypass fast path";
        EXPECT_TRUE(sparse.contiguous[1]);
        Differential(store, q, "cached all-terrain ordering matches forced rebuild");
        // A fresh selection writes only scratch; an unchanged selection borrows its run cache.
        Access::Miss(store);
        q.Apply(store);
        std::vector<Store::Run> scratch;
        const auto fresh = store.CollectRunsView(RenderLayer::Solid, false, scratch);
        const auto expected = scratch;
        EXPECT_FALSE(fresh.empty()) << "uncached runs are built directly in caller scratch";
        EXPECT_EQ(fresh.data(), scratch.data());
        q.Apply(store);
        const auto cached = store.CollectRunsView(RenderLayer::Solid, false, scratch);
        EXPECT_FALSE(cached.empty()) << "cached runs are borrowed without a copy";
        EXPECT_NE(cached.data(), scratch.data());
        EXPECT_TRUE(Same(cached, expected));
        const auto same = store.CollectRunsView(RenderLayer::Solid, false, scratch);
        EXPECT_EQ(same.data(), cached.data()) << "cache hit retains exact range and order";
        EXPECT_TRUE(Same(same, expected));
        Access::Miss(store);
        EXPECT_TRUE(store.CollectRunsView(RenderLayer::Solid, false, scratch).empty())
            << "stale run view returns empty";
        q.translucent = true;
        Differential(store, q, "cached translucent ordering matches forced rebuild");
        // The forced miss invalidated the all-terrain entry. Populate both before checking reuse.
        q.translucent = false;
        q.Apply(store);
        const auto before = Access::Selections(store);
        q.translucent = true;
        q.Apply(store);
        q.translucent = false;
        q.Apply(store);
        EXPECT_EQ(Access::Selections(store), before)
            << "all/translucent queries retain independent bounded entries";

        for (int changed = 0; changed < 7; changed++) {
            Query next = q;
            if (changed == 0)
                next.x += .1f;
            if (changed == 1)
                next.y += 17;
            if (changed == 2)
                next.z += .1f;
            if (changed == 3)
                next.radius = 1;
            if (changed == 4)
                next.frustum.planes[0][0] = 1;
            if (changed == 5)
                next.frustum.planes[0][3] = -1;
            if (changed <= 5)
                next.frustum.Refresh();
            if (changed == 6)
                next.caves = true;
            const auto old = Access::Selections(store);
            next.Apply(store);
            EXPECT_EQ(Access::Selections(store), old + 1) << "changing one query input invalidates selection";
            Differential(store, next, "single input change agrees with forced ordered rebuild");
            q.Apply(store);
        }

        q.Apply(store);
        const float firstCamera[] = {0, 0, 0}, otherCamera[] = {128, 128, -128};
        Runs(store, false, firstCamera);
        const auto oldRuns = Access::Runs(store);
        const auto first = Runs(store, false, otherCamera);
        EXPECT_EQ(Access::Runs(store), oldRuns + kRenderLayerCount)
            << "face-camera change invalidates every requested run layer";
        Access::Miss(store);
        q.Apply(store);
        EXPECT_TRUE(Same(first, Runs(store, false, otherCamera)))
            << "face-camera change preserves exact recomputed order";

        store.Remove(false, 0, 0);
        EXPECT_EQ(Indices(Runs(store, false)), 0)
            << "unload before Select never dereferences cached section pointers";
        Differential(store, q, "chunk unload refreshes selection and run ordering");
        store.Clear();
        EXPECT_EQ(Access::Capacity(store), 0)
            << "world reset releases retained visibility and run capacities";
        Differential(store, q, "empty selection is cached safely after Clear");
        EXPECT_EQ(Indices(Runs(store, false)), 0) << "Clear leaves no cached geometry";
    }

    void CheckMeshChanges(gpu::Gpu& gpu) {
        Store store;
        store.Init(gpu);
        store.TrackChanges(true);
        Tessellator mesh, empty;
        MakeMesh(mesh, -1, 2);
        std::vector<Store::Change> changes;
        bool cleared = false;
        const auto checkChange = [&](bool lod) {
            store.TakeChanges(changes, cleared);
            EXPECT_FALSE(cleared) << "one change per insertion, replacement or removal";
            ASSERT_EQ(changes.size(), 1);
            EXPECT_EQ(changes.front().lod, lod);
            EXPECT_EQ(changes.front().key, Store::KeyOf(-1, 2));
        };
        for (bool lod : {false, true}) {
            const int size = lod ? 32 : 16;
            const auto generation = store.Generation();
            store.Update(lod, -1, 2, size, mesh, 1);
            checkChange(lod);
            const auto epoch = store.MeshEpoch();
            store.Update(lod, -1, 2, size, mesh, 1);
            store.TakeChanges(changes, cleared);
            EXPECT_FALSE(cleared) << "same version is a no-op";
            EXPECT_TRUE(changes.empty());
            EXPECT_EQ(store.MeshEpoch(), epoch);
            store.Update(lod, -1, 2, size, mesh, 2);
            checkChange(lod);
            store.Update(lod, -1, 2, size, empty, 2);
            checkChange(lod);
            EXPECT_TRUE(store.Empty()) << "empty upload removes even the same version";
            EXPECT_EQ(store.MeshEpoch(), epoch + 2);
            store.Remove(lod, -1, 2);
            store.TakeChanges(changes, cleared);
            EXPECT_FALSE(cleared) << "missing removal is a no-op";
            EXPECT_TRUE(changes.empty());
            EXPECT_EQ(store.MeshEpoch(), epoch + 2);
            EXPECT_EQ(store.Generation(), generation + (lod ? 0 : 3))
                << "only full meshes advance cave generation";
        }
        EXPECT_FALSE(store.DrawsAtlasTile(mesh.AtlasTiles().front()));
        store.Update(false, -1, 2, 16, mesh, 3);
        for (uint16_t tile : mesh.AtlasTiles())
            EXPECT_TRUE(store.DrawsAtlasTile(tile));
        EXPECT_FALSE(store.DrawsAtlasTile(9));
        store.Clear();
        EXPECT_FALSE(store.DrawsAtlasTile(mesh.AtlasTiles().front()));
        store.TakeChanges(changes, cleared);
        EXPECT_TRUE(cleared) << "clear supersedes pending mesh changes";
        EXPECT_TRUE(changes.empty());
        store.TakeChanges(changes, cleared);
        EXPECT_FALSE(cleared) << "clear notification is consumed once";
        EXPECT_TRUE(changes.empty());
        store.Shutdown();
    }

    void GpuTests(gpu::Gpu& gpu) {
        Store store;
        store.Init(gpu);
        uint64_t version = 1;
        for (int z = -2; z <= 2; z++)
            for (int x = -3; x <= 3; x++) {
                Tessellator tess;
                MakeMesh(tess, x, z);
                store.Update(false, x, z, 16, tess, version++);
            }
        Query q;
        Differential(store, q, "real uploaded terrain matches cached ordered runs");
        Tessellator replacement;
        MakeMesh(replacement, 0, 0, 3);
        store.Update(false, 0, 0, 16, replacement, version++);
        EXPECT_EQ(Indices(Runs(store, false)), 0)
            << "replacement invalidates stale selected pointers before use";
        Differential(store, q, "real mesh replacement rebuilds all affected runs");
        const auto generation = store.Generation();
        store.Update(true, 1, 2, 32, replacement, version++);
        EXPECT_EQ(store.Generation(), generation)
            << "fixture covers LOD-only MeshEpoch change without Generation change";
        Differential(store, q, "LOD-only addition invalidates selection");
        store.Remove(true, 1, 2);
        Differential(store, q, "LOD-only removal invalidates selection");
        store.ReleaseGpu();
        Differential(store, q, "GPU resource release invalidates descriptions without retaining GPU handles");
        EXPECT_TRUE(store.Load({})) << "GPU resource recreation succeeds on test backend";
        Differential(store, q, "GPU resource recreation refreshes cache epochs");

        store.Clear();
        for (int x = 0; x < 5; x++) {
            Tessellator tess;
            MakeMesh(tess, x, 0, 1, 0);
            store.Update(false, x, 0, 16, tess, version++);
        }
        q.caves = true;
        q.now = 10;
        q.Apply(store);
        const auto clipped = Indices(Runs(store, false));
        EXPECT_FALSE(store.SectionReached(4, 0, 0, true)) << "cave fixture hides a disconnected far section";
        q.caves = false;
        q.Apply(store);
        const auto unclipped = Indices(Runs(store, false));
        EXPECT_EQ(unclipped, 5u * 2u * kRenderLayerCount * 6u)
            << "disabling cave culling stops applying stale section visibility masks";
        EXPECT_GT(unclipped, clipped);
        Differential(store, q, "cave-disabled output retains every visible section");
        q.caves = true;
        q.Apply(store);
        Tessellator open;
        MakeMesh(open, 2, 0);
        store.Update(false, 2, 0, 16, open, version++);
        q.now += .01;
        q.Apply(store);
        const auto epoch = store.CaveEpoch(), builds = Access::Selections(store);
        q.now += .2;
        q.Apply(store);
        EXPECT_GT(store.CaveEpoch(), epoch)
            << "deferred cave refresh invalidates an otherwise unchanged query";
        EXPECT_GT(Access::Selections(store), builds);
        Differential(store, q, "deferred cave update matches forced recomputation");
        store.SetVertexStride(gpu::kCompactVertexBytes);
        Differential(store, q, "vertex format reset removes old cached pointers");
        EXPECT_EQ(Indices(Runs(store, false)), 0) << "vertex format reset leaves no old runs";
        store.Shutdown();
    }

}

class ChunkMeshStoreGpu : public testing::Test {
protected:
    void SetUp() override {
        perlin::gpu::GpuSettings settings;
        settings.api = conduit::api_from_id("null");
        settings.width = settings.height = 64;
        settings.offscreen = true;
        settings.validation = true;
        std::string error;
        ASSERT_TRUE(gpu.Init(settings, perlin::test::shaderPack(), &error)) << error;
    }
    void TearDown() override {
        gpu.Shutdown();
    }

    perlin::gpu::Gpu gpu;
};

TEST_F(ChunkMeshStoreGpu, ReportsMeshChanges) {
    CheckMeshChanges(gpu);
}

TEST_F(ChunkMeshStoreGpu, CachedRunsMatchForcedOnes) {
    GpuTests(gpu);
}
