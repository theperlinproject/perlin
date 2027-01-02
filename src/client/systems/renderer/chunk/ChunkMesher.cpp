#include "client/systems/renderer/chunk/VisibleLayer.hpp"
#include "util/Env.hpp"
#include "client/systems/renderer/chunk/ExposedCells.hpp"
#include <bit>
#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"
#include "client/systems/renderer/chunk/MeshDemandView.hpp"
namespace perlin {
    using namespace mesh_detail;
    static std::mutex gRemapMutex;
    static std::shared_ptr<const BlockRemapTable> gRemap;
    static std::atomic<uint64_t> gRemapEpoch{0};
    thread_local bool mesh_detail::tFullbright = false;
    void MesherSetBlockRemap(std::shared_ptr<const BlockRemapTable> table) {
        {
            std::lock_guard lock(gRemapMutex);
            gRemap = std::move(table);
        }
        gRemapEpoch.fetch_add(1, std::memory_order_acq_rel);
    }

    uint64_t MesherBlockRemapEpoch() {
        return gRemapEpoch.load(std::memory_order_acquire);
    }

    static std::shared_ptr<const BlockRemapTable> CurrentRemap() {
        std::lock_guard lock(gRemapMutex);
        return gRemap;
    }
    static uint16_t SectionConnectivity(const BlockCache& cache, int sy) {
        return sectionvis::ComputePadded(cache.solid, cache.yBase, sy);
    }

    bool BlockHidesView(BlockLibrary& library, uint16_t id) {
        if (const auto remap = CurrentRemap()) {
            if (id < remap->map.size())
                id = remap->map[id];
            if (remap->Material(id).opacity < 1.0f)
                return false;
        }
        if (id == 0)
            return false;
        const physics::BlockShape& shape = LevelCollision::ShapeOf(id);
        constexpr double eps = 1e-6;
        const auto whole = [](const physics::Box& box) {
            return box.x0 <= eps && box.y0 <= eps && box.z0 <= eps && box.x1 >= 1 - eps &&
                   box.y1 >= 1 - eps && box.z1 >= 1 - eps;
        };
        if (std::ranges::none_of(shape.boxes, whole))
            return false;
        ResetBlockMemo(&library);
        return BlockCache::ComputeSolid(&library, id);
    }

    namespace {
        uint64_t SnapshotKey(const BlockCache::Snapshot& snapshot) {
            // Same row order and combined border version as DrainDirty and Recompute.
            MeshRequest request;
            for (size_t i = 0; i < snapshot.size(); ++i) {
                const auto& chunk = snapshot[i];
                if (!chunk)
                    request.Missing(0);
                else if (i == 4)
                    request.Include(chunk->version + 1);
                else
                    request.Neighbor(chunk->borderVersion + chunk->borderLightVersion, false, 0);
            }
            return request.key;
        }

        bool Empty(const uint16_t* row) {
            uint64_t parts[4];
            std::memcpy(parts, row, sizeof(parts));
            return (parts[0] | parts[1] | parts[2] | parts[3]) == 0;
        }

        enum MeshMetric {
            kTimeFill,
            kTimeConnectivity,
            kTimeLighting,
            kTimeQuads,
            kTimeChunks,
            kTimeMetricCount
        };
        std::atomic<uint64_t> gProf[kTimeMetricCount]{};
        uint64_t NowUs() {
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch());
            return static_cast<uint64_t>(elapsed.count());
        }
    }

    void MeshProfilePrint() {
        const uint64_t n = gProf[kTimeChunks].load(std::memory_order_acquire);
        if (!n)
            return;
        const double divisor = 1000.0 * n;
        const double fill = gProf[kTimeFill].load(std::memory_order_relaxed) / divisor;
        const double connectivity = gProf[kTimeConnectivity].load(std::memory_order_relaxed) / divisor;
        const double lighting = gProf[kTimeLighting].load(std::memory_order_relaxed) / divisor;
        const double quads = gProf[kTimeQuads].load(std::memory_order_relaxed) / divisor;
        std::printf("[meshprof] %llu chunks: fill+classify %.2f ms, connectivity %.2f ms, lighting %.2f ms, "
                    "quads %.2f ms, total %.2f ms (avg)\n",
                    static_cast<unsigned long long>(n), fill, connectivity, lighting, quads,
                    fill + connectivity + lighting + quads);
    }

    void BuildChunkMesh(Level& level, const ChunkPos& pos, Tessellator& tess, BlockLibrary* library,
                        BiomeTints* tints, MeshReuse* reuse, TerrainLighting terrainLighting,
                        MeshUploadInfo* upload, bool cullInnerLeaves, const MeshArea* area) {
        if (upload)
            *upload = {};
        const uint64_t t0 = NowUs();
        const LightRegistry& lights = LightRegistry::Instance();
        bool textured = library && library->Ready();
        bool haveTints = tints && tints->Ready();
        const bool blendGrass =
            textured && haveTints && (UsesBedrockStyle(terrainLighting) || tints->UsesVanillaGrassBlend());

        static thread_local BlockCache cache;
        int yLo = 0, yHi = 0;
        BlockCache::Snapshot snapshot;
        {
            std::shared_lock lk(level.mutex);
            for (int dz = 0; dz < 3; ++dz)
                for (int dx = 0; dx < 3; ++dx) {
                    const auto neighbor = level.chunks.find({pos.x + dx - 1, pos.z + dz - 1});
                    if (neighbor != level.chunks.end())
                        snapshot[dz * 3 + dx].emplace(neighbor->second.Clone());
                }
        }
        if (upload && snapshot[4])
            upload->snapshotKey = SnapshotKey(snapshot);
        if (!snapshot[4] || !snapshot[4]->YRange(yLo, yHi)) {
            // Never associate an empty mesh with the previous non-empty cell snapshot.
            if (reuse) {
                const auto generation = reuse->generation;
                *reuse = {};
                reuse->generation = generation;
            }
            return;
        }
        if (area) {
            yLo = std::max(yLo, area->lo.y);
            yHi = std::min(yHi, area->hi.y - 1);
            if (yLo > yHi)
                return;
        }
        cache.legacyJava = bool(snapshot[4]->javaStates);
        cache.cullInnerLeaves = cullInnerLeaves;
        const int fLo = std::max(yLo - 1, static_cast<int>(Chunk::MIN_Y));
        const int fHi = std::min(yHi + 1, static_cast<int>(Chunk::MIN_Y) + Chunk::HEIGHT - 1);
        cache.FillRaw(snapshot, fLo, fHi, blendGrass);
        if (area)
            cache.KeepOnly(*area, pos);
        // Release snapshots promptly to avoid unnecessary copy-on-write on the network thread.
        for (auto& chunk : snapshot)
            chunk.reset();
        const std::shared_ptr<const BlockRemapTable> remap = CurrentRemap();
        tFullbright = lights.PluginFullbright() || (remap && remap->fullbright);
        if (remap && !remap->map.empty()) {
            const std::vector<uint16_t>& map = remap->map;
            const size_t n = map.size();
            for (uint16_t& c : cache.cells)
                if (c < n)
                    c = map[c];
            for (uint16_t& c : cache.liquid)
                if (c < n)
                    c = map[c];
        }
        ResetBlockMemo(library);
        if (library)
            cache.Classify(library);
        else
            for (size_t i = 0; i < cache.cells.size(); i++)
                cache.solid[i] = cache.cells[i] != 0;
        // The translucent shell culls against the original solids. Opaque blocks
        // inside it need exposed faces and open section visibility.
        const bool materials = remap && !remap->materials.empty();
        static thread_local std::vector<uint8_t> shell;
        if (materials) {
            shell = cache.solid;
            std::ranges::fill(cache.aoCell, uint8_t{0xFF});
            for (size_t i = 0; i < cache.cells.size(); ++i)
                if (remap->Material(cache.cells[i]).opacity < 1.0f)
                    cache.solid[i] = 0;
        }
        int lowAir = cache.yBase + cache.yRows;
        {
            const size_t layer = static_cast<size_t>(18) * 18;
            for (int row = 0; row < cache.yRows; row++) {
                const uint8_t* s = &cache.solid[static_cast<size_t>(row) * layer];
                if (std::memchr(s, 0, layer)) {
                    lowAir = cache.yBase + row;
                    break;
                }
            }
        }
        // Outside the world is air too. Always mesh the exposed floor,
        // even when the entire padded neighbourhood above it is solid.
        const int firstExposed = std::max(yLo, lowAir - 1);
        const int faceLo = yLo == Chunk::MIN_Y ? yLo : firstExposed;
        const uint64_t t1 = NowUs();
        for (int sy = yLo >> 4; sy <= (yHi >> 4); sy++)
            tess.AddVisibility(sy, SectionConnectivity(cache, sy));
        const uint64_t t2 = NowUs();
        static thread_local ChunkLighting::Result lighting;
        LightStore::ExtractMesh(level, lights, pos, std::max(cache.yBase, faceLo - 2),
                                cache.yBase + cache.yRows - 1, lighting);
        const uint64_t t3 = NowUs();
        static thread_local std::vector<uint8_t> keep;
        keep.assign(Chunk::SECTION_COUNT + 2, 0);
        const int sectionBase = Chunk::MIN_Y >> 4;
        uint64_t reuseKey = 0;
        if (reuse) {
            reuseKey = reuse->generation * 0x9E3779B97F4A7C15ull;
            for (const uint64_t v :
                 {library ? library->CacheIdentity() : uint64_t{0},
                  static_cast<uint64_t>(reinterpret_cast<uintptr_t>(tints)),
                  static_cast<uint64_t>(gMemoGlobal.load()), MesherBlockRemapEpoch(),
                  static_cast<uint64_t>(library ? library->BetterGrass() : 0),
                  static_cast<uint64_t>(library ? library->GlassMode() : 0),
                  static_cast<uint64_t>(textured) | (static_cast<uint64_t>(haveTints) << 1) |
                      (static_cast<uint64_t>(blendGrass) << 2) |
                      (static_cast<uint64_t>(terrainLighting) << 3) |
                      (static_cast<uint64_t>(cache.legacyJava) << 8) |
                      (static_cast<uint64_t>(cullInnerLeaves) << 9)})
                reuseKey = (reuseKey ^ v) * 1099511628211ull;
        }
        const bool partial =
            reuse && reuse->mesh && reuse->key == reuseKey && reuse->cellBase == cache.yBase &&
            reuse->cellRows == cache.yRows && reuse->lightBase == lighting.yBase &&
            reuse->lightRows == lighting.rows && reuse->faceLo == faceLo &&
            reuse->cells.size() == cache.cells.size() && reuse->liquid.size() == cache.liquid.size() &&
            reuse->light.size() == lighting.packed.size() && reuse->biome.size() == cache.biome.size() &&
            reuse->grassBiomes.size() == cache.grassBiomes.size();
        if (partial) {
            bool identical = true;
            constexpr size_t kRow = 18 * 18;
            const auto rowDiffers = [](const auto& a, const auto& b, int row, size_t width) {
                return std::memcmp(a.data() + static_cast<size_t>(row) * width,
                                   b.data() + static_cast<size_t>(row) * width, width * sizeof(a[0])) != 0;
            };
            for (int row = 0; row < cache.yRows; row++)
                if (rowDiffers(cache.cells, reuse->cells, row, kRow) ||
                    rowDiffers(cache.liquid, reuse->liquid, row, kRow) ||
                    rowDiffers(cache.biome, reuse->biome, row, kBiomeWidth * kBiomeWidth)) {
                    identical = false;
                    const int y = cache.yBase + row;
                    for (int sy = (y - 3) >> 4; sy <= (y + 3) >> 4; sy++)
                        if (sy - sectionBase >= 0 && sy - sectionBase < static_cast<int>(keep.size()))
                            keep[sy - sectionBase] |= 2;
                }
            for (int row = 0; row < lighting.rows; row++)
                if (rowDiffers(lighting.packed, reuse->light, row, kRow)) {
                    identical = false;
                    const int y = lighting.yBase + row;
                    for (int sy = (y - 2) >> 4; sy <= (y + 2) >> 4; sy++)
                        if (sy - sectionBase >= 0 && sy - sectionBase < static_cast<int>(keep.size()))
                            keep[sy - sectionBase] |= 2;
                }
            // A change on the opposite edge of a neighbour can invalidate the
            // request without changing any input to this column. Keep the whole
            // mesh, including its specials, instead of copying and re-uploading it.
            if (upload && identical && reuse->mesh->packStamp == 0 && reuse->mesh->packVertices.empty() &&
                cache.grassBiomes == reuse->grassBiomes &&
                std::ranges::equal(tess.Visibility(), reuse->mesh->Visibility(),
                                   [](const SectionVis& a, const SectionVis& b) {
                                       return a.sy == b.sy && a.conn == b.conn;
                                   })) {
                upload->unchanged = true;
                reuse->rebuilt = reuse->copied = 0;
                return;
            }
            if (blendGrass)
                for (int sy = yLo >> 4; sy <= yHi >> 4; ++sy) {
                    const size_t start =
                        cache.GrassBiomeIndex(kGrassBiomeMin, sy * 16 + kGrassBiomeMin, kGrassBiomeMin);
                    if (std::memcmp(cache.grassBiomes.data() + start, reuse->grassBiomes.data() + start,
                                    kGrassBiomeSection) != 0)
                        keep[sy - sectionBase] |= 2;
                }
            for (auto& k : keep)
                k = k & 2 ? 0 : 1;
        }
        // Reserve only when emitting geometry. The last mesh of this column is
        // the best estimate, otherwise use recent meshes built on this thread.
        static thread_local size_t typicalQuads = 6144;
        const size_t expectQuads = reuse && reuse->mesh ? reuse->mesh->Vertices().size() / 4 : typicalQuads;
        tess.Reserve(expectQuads + expectQuads / 8 + 64);
        BlockMesher mesher(tess, cache, library, tints, lighting, pos, lights, terrainLighting);
        if (remap && !(remap->colors == BlockRemapTable::Colors{}))
            mesher.SetColors(remap->colors);

        bool renderingShell = false;
        auto selectMaterial = [&](uint16_t id) {
            const auto material = remap->Material(id);
            const bool translucent = material.opacity < 1.0f;
            if (renderingShell != translucent) {
                shell.swap(cache.solid);
                renderingShell = translucent;
            }
            tess.SetMaterial(material.opacity, material.fullbright, material.tint);
        };
        static const LayerKernel layerKernel = []() -> LayerKernel {
            if (PERLIN_ENV("PERLIN_NO_LAYER_SIMD"))
                return nullptr;
            const auto kernel = PickLayerKernel(!PERLIN_ENV("PERLIN_NO_AVX512"));
            // The row path won on some AVX2 hosts. Leave the wider AVX2
            // batch opt-in until a local measurement establishes a benefit.
            return kernel != PickLayerKernel(false) || PERLIN_ENV("PERLIN_LAYER_AVX2") ? kernel : nullptr;
        }();
        int rebuiltSections = 0, copiedSections = 0;
        for (int y = faceLo; y <= yHi; y++) {
            if (y > faceLo && y < firstExposed && (y | 15) < firstExposed) {
                y |= 15;
                continue;
            }
            if (y == faceLo || (y & 15) == 0) {
                const int sy = y >> 4;
                if (partial && keep[sy - sectionBase]) {
                    tess.AppendSection(*reuse->mesh, sy);
                    copiedSections++;
                    y = std::min(yHi, y | 15);
                    continue;
                }
                rebuiltSections++;
            }
            if (y != faceLo && y < firstExposed)
                continue;
            tess.EnterSection(y >> 4);
            const bool interior = y > cache.yBase && y < cache.yBase + cache.yRows - 1;
            VisibleLayer visible;
            const bool useLayer = layerKernel && interior && !materials && !cache.bubbleColumns;
            if (useLayer) {
                const size_t start = static_cast<size_t>(y - cache.yBase) * 324;
                layerKernel(cache.cells.data() + start, cache.solid.data() + start, visible);
            }
            uint16_t lastId = 0;
            int lastKind = 0;
            for (int z = 0; z < 16; z++) {
                const size_t rowIndex = cache.Idx(0, y, z);
                const bool dry = Empty(&cache.liquid[rowIndex]);
                if (textured && !materials && cache.Submerged(y, z))
                    continue;
                if (dry && !materials && !cache.bubbleColumns) {
                    unsigned mask = useLayer ? visible.Row(z) :
                        ExposedCells(&cache.cells[rowIndex], interior ? &cache.solid[rowIndex] : nullptr);
                    while (mask) {
                        const int x = std::countr_zero(mask);
                        mask &= mask - 1;
                        mesher.MeshCell(x, y, z, 1);
                    }
                    continue;
                }
                if (dry && Empty(&cache.cells[rowIndex]))
                    continue;
                for (int x = 0; x < 16; x++) {
                    const uint16_t here = cache.cells[rowIndex + static_cast<size_t>(x)];
                    bool liquidPass = true;
                    if (cache.liquid[rowIndex + static_cast<size_t>(x)] == 0) {
                        if (here == 0) {
                            liquidPass = false;
                        } else {
                            if (here != lastId) {
                                lastId = here;
                                lastKind = SpecialKind(here);
                            }
                            liquidPass = lastKind == 4;
                        }
                    }
                    if (liquidPass) {
                        if (materials)
                            selectMaterial(cache.liquid[rowIndex + static_cast<size_t>(x)]);
                        mesher.MeshCell(x, y, z, 0);
                    }
                    if (here != 0) {
                        if (materials)
                            selectMaterial(here);
                        mesher.MeshCell(x, y, z, 1);
                    }
                }
            }
        }
        if (materials)
            tess.SetMaterial(1.0f, false);
        if (reuse) {
            reuse->mesh.reset();
            reuse->key = reuseKey;
            reuse->cellBase = cache.yBase;
            reuse->cellRows = cache.yRows;
            reuse->lightBase = lighting.yBase;
            reuse->lightRows = lighting.rows;
            reuse->faceLo = faceLo;
            reuse->cells = cache.cells;
            reuse->liquid = cache.liquid;
            reuse->biome = cache.biome;
            reuse->grassBiomes = cache.grassBiomes;
            reuse->light = lighting.packed;
            reuse->rebuilt = rebuiltSections;
            reuse->copied = copiedSections;
        }
        typicalQuads = (typicalQuads * 3 + tess.Vertices().size() / 4) / 4;
        const uint64_t t4 = NowUs();
        // The four intervals partition the total. Count it once at report time.
        gProf[kTimeFill].fetch_add(t1 - t0, std::memory_order_relaxed);
        gProf[kTimeConnectivity].fetch_add(t2 - t1, std::memory_order_relaxed);
        gProf[kTimeLighting].fetch_add(t3 - t2, std::memory_order_relaxed);
        gProf[kTimeQuads].fetch_add(t4 - t3, std::memory_order_relaxed);
        gProf[kTimeChunks].fetch_add(1, std::memory_order_release);
    }
}
