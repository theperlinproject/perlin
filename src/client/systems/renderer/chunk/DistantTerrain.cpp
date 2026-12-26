#include "client/systems/renderer/chunk/DistantTerrain.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "util/ThreadPool.hpp"
#include "util/Platform.hpp"
#include "world/level/chunk/ViewDistance.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <future>

namespace perlin {
    struct TerrainShell {
        struct Face {
            std::array<Vertex, 4> corners;
            RenderLayer layer;
            bool flipped;
        };
        std::vector<Face> faces;
        size_t Bytes() const {
            return sizeof(TerrainShell) + faces.capacity() * sizeof(Face);
        }
    };

    namespace {
        // A continuous singleplayer horizon needs more tiles than a sparse
        // travel history. Keep the smaller working set on mobile.
        constexpr int kPreviewBudget = DistantTerrain::kMaxVisible * (platform::kDesktop ? 2 : 1);

        // Vote by material, breaking ties by proximity to the mean surface.
        // A single high leaf or flower must not spread across a whole hillside.
        SurfaceSample Reduce(const SurfaceSample* row) {
            const SurfaceSample* cells[] = {row, row + 1, row + DistantTerrain::kTileSide,
                                            row + DistantTerrain::kTileSide + 1};
            if (*cells[0] == *cells[1] && *cells[0] == *cells[2] && *cells[0] == *cells[3])
                return *cells[0];
            float sum = 0;
            int count = 0;
            for (auto c : cells)
                if (c->color) {
                    sum += c->height;
                    ++count;
                }
            SurfaceSample best{};
            int votes = 0;
            for (auto c : cells) {
                if (!c->color)
                    continue;
                int matches = 0;
                for (auto other : cells)
                    matches += other->color && (other->light >> 16) == (c->light >> 16);
                if (matches > votes || (matches == votes && std::abs(c->height * count - sum) <
                                                                std::abs(best.height * count - sum))) {
                    best = *c;
                    votes = matches;
                }
            }
            return best;
        }

        // Keep a shallow layer below the surface too. Deep water and dense
        // canopies can hide the sky entirely while the floor remains visible.
        std::shared_ptr<const TerrainShell> Exterior(const Tessellator& mesh, const ChunkSurface& surface,
                                                     float ox, float oz) {
            constexpr size_t maxFaces = 2048;
            auto shell = std::make_shared<TerrainShell>();
            const auto& vertices = mesh.Vertices();
            for (int i = 0; i < kRenderLayerCount; ++i) {
                const auto layer = static_cast<RenderLayer>(i);
                const auto& indices = mesh.Indices(layer);
                for (size_t j = 0; j + 5 < indices.size(); j += 6) {
                    const auto base = indices[j] & ~3u;
                    const auto* v = vertices.data() + base;
                    if (!((v[0].light | v[1].light | v[2].light | v[3].light) & 0xff00u)) {
                        const int x = std::clamp(static_cast<int>((v[0].x + v[2].x) * 0.5f - ox), 0, 15);
                        const int z = std::clamp(static_cast<int>((v[0].z + v[2].z) * 0.5f - oz), 0, 15);
                        const auto& top = surface[z * 16 + x];
                        if (!top.color || std::max(v[0].y, v[2].y) < top.height - 24)
                            continue;
                    }
                    if (shell->faces.size() == maxFaces)
                        return {};
                    shell->faces.push_back({{v[0], v[1], v[2], v[3]}, layer, indices[j] != base});
                }
            }
            if (shell->faces.empty())
                return {};
            return shell;
        }

        constexpr std::array<ChunkPos, 4> directions = {{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
        ChunkPos Neighbor(ChunkPos origin, int width, int side) {
            return {origin.x + width * directions[side].x, origin.z + width * directions[side].z};
        }

        constexpr int kSamplesPerChunk = 16;
        constexpr int kSampleWidth = 16 / kSamplesPerChunk;

        // Floor, including west and north of the origin.
        ChunkPos Origin(ChunkPos p, int width) {
            return {p.x & -width, p.z & -width};
        }

        void Include(SurfaceSample& sample, const SurfaceSample& candidate) {
            if (candidate.color && (!sample.color || candidate.height > sample.height))
                sample = candidate;
        }
    }

    ChunkSurface SampleTerrainGrid(ChunkPos pos, const Tessellator& mesh) {
        ChunkSurface samples{};
        const float ox = pos.x * 16.0f, oz = pos.z * 16.0f;
        const auto& vertices = mesh.Vertices();
        for (size_t i = 0; i + 3 < vertices.size(); i += 4) {
            const Vertex* quad = vertices.data() + i;
            // Keep upward-facing terrain and water, excluding walls and crossed plants.
            if (((quad->normal >> 8) & 255) < 218 || !(quad->rgba >> 24))
                continue;
            float x0 = quad->x, z0 = quad->z, x1 = x0, z1 = z0, y = quad->y;
            for (int j = 1; j < 4; ++j) {
                x0 = std::min(x0, quad[j].x);
                x1 = std::max(x1, quad[j].x);
                z0 = std::min(z0, quad[j].z);
                z1 = std::max(z1, quad[j].z);
                y = std::max(y, quad[j].y);
            }
            if (!(x1 > x0 && z1 > z0 && x1 > ox && z1 > oz && x0 < ox + 16 && z0 < oz + 16) ||
                !std::isfinite(y))
                continue;
            // Greedy meshing can leave a single quad covering the entire column.
            const auto first = [](float offset) {
                return static_cast<int>(std::clamp(offset, 0.0f, 15.0f)) / kSampleWidth;
            };
            const auto end = [](float offset) {
                return static_cast<int>(std::ceil(std::clamp(offset, 0.0f, 16.0f) / kSampleWidth));
            };
            const SurfaceSample face{y, quad->rgba, quad->light};
            for (int z = first(z0 - oz); z < end(z1 - oz); ++z)
                for (int x = first(x0 - ox); x < end(x1 - ox); ++x)
                    Include(samples[z * kSamplesPerChunk + x], face);
        }
        // A cliff can expose a different tile from its top (grass, logs,
        // pillars). Match only the uppermost wall against its owning column.
        for (size_t i = 0; i + 3 < vertices.size(); i += 4) {
            const Vertex* v = vertices.data() + i;
            const int nx = v->normal & 255, nz = (v->normal >> 16) & 255;
            const bool alongZ = nx == 0 || nx == 255;
            if ((!alongZ && nz != 0 && nz != 255) || !(v->rgba >> 24))
                continue;
            const float high = std::max(v[0].y, v[2].y);
            const float plane = alongZ ? v->x - ox : v->z - oz;
            const float a = alongZ ? v->z - oz : v->x - ox;
            const float b = alongZ ? v[2].z - oz : v[2].x - ox;
            if (!(plane >= 0 && plane <= 16 && a >= 0 && a <= 16 && b >= 0 && b <= 16))
                continue;
            const int fixed = static_cast<int>(plane) - ((alongZ ? nx : nz) == 255);
            if (fixed < 0 || fixed >= 16)
                continue;
            for (int j = static_cast<int>(std::min(a, b)); j < std::max(a, b); ++j) {
                auto& cell = samples[alongZ ? j * 16 + fixed : fixed * 16 + j];
                const auto tile = static_cast<uint16_t>(v->light >> 16);
                if (cell.color && high == cell.height && tile && tile != cell.light >> 16 && !cell.sideTile) {
                    cell.sideTile = tile;
                    const uint32_t rgb = v->rgba;
                    cell.untintedSide =
                        (rgb & 255) == ((rgb >> 8) & 255) && (rgb & 255) == ((rgb >> 16) & 255);
                }
            }
        }
        return samples;
    }

    ChunkSurface SampleTerrain(ChunkPos pos, const Tessellator& mesh) {
        auto samples = SampleTerrainGrid(pos, mesh);
        const float ox = pos.x * 16.0f, oz = pos.z * 16.0f;
        if (std::ranges::any_of(samples, [](auto c) {
                return c.color != 0;
            }))
            samples.shell = Exterior(mesh, samples, ox, oz);
        return samples;
    }

    DistantTerrain::Tile& DistantTerrain::Layer::Touch(ChunkPos origin) {
        auto [it, inserted] = tiles.try_emplace(origin);
        if (!inserted) {
            recent.splice(recent.begin(), recent, it->second.recent);
            return it->second;
        }
        if (tiles.size() > kMaxCachedPerLevel) {
            tiles.erase(recent.back());
            recent.pop_back();
        }
        recent.push_front(origin);
        it->second.recent = recent.begin();
        return it->second;
    }

    size_t DistantTerrain::CachedTiles() const {
        size_t count = 0;
        for (const auto& layer : layers)
            count += layer.tiles.size();
        return count;
    }

    void DistantTerrain::RecordDetail(ChunkPos pos, const ChunkSurface& surface) {
        constexpr size_t budget = 96 * 1024 * 1024;
        const auto old = details.find(pos);
        if (old == details.end() && !surface.shell)
            return;
        if (old != details.end()) {
            detailBytes -= old->second.shell->Bytes();
            recentDetails.erase(old->second.recent);
            details.erase(old);
        }
        // Sides and per-corner lighting may change without altering a top.
        layers[0].Touch(Origin(pos, 2)).revision = ++revision;
        dirty = true;
        if (!surface.shell)
            return;
        recentDetails.push_front(pos);
        details.emplace(pos, Detail{surface.shell, recentDetails.begin()});
        detailBytes += surface.shell->Bytes();
        while (detailBytes > budget || details.size() > 2048) {
            const auto it = details.find(recentDetails.back());
            detailBytes -= it->second.shell->Bytes();
            details.erase(it);
            recentDetails.pop_back();
        }
    }

    void DistantTerrain::Record(ChunkPos pos, const ChunkSurface& surface) {
        ChunkPos origin = Origin(pos, 2);
        std::array<SurfaceSample, 256> block = surface;
        int offsetX = (pos.x - origin.x) * kSamplesPerChunk;
        int offsetZ = (pos.z - origin.z) * kSamplesPerChunk;
        const auto restoreColumns = [&](Tile& tile, int level) {
            // Recover the other columns of an evicted child from the nearest parent
            // before replacing a quadrant. Stop at one chunk per sample so
            // a single explored chunk never fills unvisited neighbors.
            for (int ancestor = level + 1; (2 << ancestor) <= kTileSide; ++ancestor) {
                const int width = 2 << ancestor;
                const auto base = Origin(pos, width);
                const auto& parents = layers[ancestor].tiles;
                const auto parent = parents.find(base);
                if (parent == parents.end())
                    continue;
                const int scale = 1 << (ancestor - level);
                const int x0 = (origin.x - base.x) * kTileSide / width;
                const int z0 = (origin.z - base.z) * kTileSide / width;
                for (int i = 0; i < kTileSide * kTileSide; ++i) {
                    const int x = x0 + (i % kTileSide) / scale;
                    const int z = z0 + (i / kTileSide) / scale;
                    tile.cells[i] = parent->second.cells[z * kTileSide + x];
                    if (tile.cells[i].color)
                        tile.occupancy.set(i);
                }
                break;
            }
        };
        for (int level = 0; level < kLevels; ++level) {
            Tile& tile = layers[level].Touch(origin);
            if (!tile.revision)
                restoreColumns(tile, level);
            bool changed = false;
            for (int z = 0; z < kSamplesPerChunk; ++z) {
                for (int x = 0; x < kSamplesPerChunk; ++x) {
                    const int index = (offsetZ + z) * kTileSide + offsetX + x;
                    const auto& sample = block[z * kSamplesPerChunk + x];
                    if (tile.cells[index] == sample)
                        continue;
                    tile.cells[index] = sample;
                    tile.occupancy.set(index, sample.color != 0);
                    changed = true;
                }
            }
            if (!changed && tile.revision) {
                // Selection starts at the root. Keep the whole path as recent as
                // the leaf even when its height and appearance have not changed.
                for (int ancestor = level + 1; ancestor < kLevels; ++ancestor)
                    layers[ancestor].Touch(Origin(pos, 2 << ancestor));
                break;
            }
            tile.revision = ++revision;
            dirty = true;
            if (level + 1 == kLevels)
                break;
            // Replace one quadrant in the parent, including air after block removal.
            for (int z = 0; z < kTileSide; z += 2)
                for (int x = 0; x < kTileSide; x += 2)
                    block[(z / 2) * kSamplesPerChunk + x / 2] = Reduce(&tile.cells[z * kTileSide + x]);
            const auto parent = Origin(pos, 4 << level);
            offsetX = origin.x == parent.x ? 0 : kSamplesPerChunk;
            offsetZ = origin.z == parent.z ? 0 : kSamplesPerChunk;
            origin = parent;
        }
        if (!previews)
            RecordDetail(pos, surface);
    }

    // Worker jobs own only a sampler and their result. Closing or switching
    // worlds drops the futures without waiting on generation or retaining the renderer.
    struct DistantTerrain::Previews {
        using Cells = std::array<SurfaceSample, kTileSide * kTileSide>;
        struct Entry {
            std::future<Cells> result;
            std::unique_ptr<Cells> ready;
            uint64_t visit = 0;
        };
        std::array<std::unordered_map<ChunkPos, Entry, ChunkPosHash>, kLevels> layers;
        Sampler sample;
        uint64_t visit = 0;
    };

    void DistantTerrain::SetSampler(Sampler sampler) {
        previews = std::make_shared<Previews>();
        previews->sample = std::move(sampler);
        dirty = true;
    }

    void DistantTerrain::SchedulePreviews(ThreadPool& workers) {
        if (!previews || pending.empty() || !workers.Size())
            return;
        auto& cache = *previews;
        size_t active = 0;
        for (auto& level : cache.layers) {
            for (auto& [pos, entry] : level) {
                if (!entry.result.valid())
                    continue;
                if (entry.result.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    entry.ready = std::make_unique<Previews::Cells>(entry.result.get());
                else
                    ++active;
            }
        }
        // Keep room for real terrain and meshes in the shared pool.
        const auto limit = std::clamp<size_t>(workers.Size() / 2, 1, 4);
        for (auto it = pending.rbegin(); it != pending.rend() && active < limit; ++it) {
            auto& entry = cache.layers[it->level][it->origin];
            entry.visit = cache.visit;
            if (entry.ready || entry.result.valid())
                continue;
            const int stride = 1 << it->level;
            const auto origin = it->origin;
            auto task = std::make_shared<std::packaged_task<Previews::Cells()>>(
                [sample = cache.sample, origin, stride] {
                    Previews::Cells cells;
                    // The distant spline can jump from sea level to a mountain in
                    // one sample. Limit the rise over a neighborhood, with a halo
                    // so that a coastline crossing a tile edge has the same profile.
                    // Keep actual density samples and recorded chunks untouched.
                    constexpr int radius = 8;
                    constexpr int pitch = kTileSide + 2 * radius;
                    std::array<float, pitch * pitch> heights, next;
                    const int halo = stride >= 8 ? radius : 0;
                    for (int z = -halo; z < kTileSide + halo; ++z) {
                        for (int x = -halo; x < kTileSide + halo; ++x) {
                            const auto point = sample(origin.x * 16 + x * stride + stride / 2,
                                                      origin.z * 16 + z * stride + stride / 2, stride);
                            if (halo)
                                heights[(z + radius) * pitch + x + radius] = point.height;
                            if (x >= 0 && z >= 0 && x < kTileSide && z < kTileSide)
                                cells[z * kTileSide + x] = point;
                        }
                    }
                    if (halo) {
                        const float rise = std::clamp(stride * 0.55f, 6.0f, 24.0f);
                        auto* source = heights.data();
                        auto* target = next.data();
                        for (int pass = 1; pass <= radius; ++pass) {
                            for (int z = pass; z < pitch - pass; ++z)
                                for (int x = pass; x < pitch - pass; ++x) {
                                    const int i = z * pitch + x;
                                    const float low = std::min(
                                        {source[i - 1], source[i + 1], source[i - pitch], source[i + pitch]});
                                    const float diagonal =
                                        std::min({source[i - pitch - 1], source[i - pitch + 1],
                                                  source[i + pitch - 1], source[i + pitch + 1]});
                                    target[i] = std::min({source[i], low + rise, diagonal + 1.4142f * rise});
                                }
                            std::swap(source, target);
                        }
                        for (int z = 0; z < kTileSide; ++z)
                            for (int x = 0; x < kTileSide; ++x)
                                cells[z * kTileSide + x].height =
                                    std::round(source[(z + radius) * pitch + x + radius]);
                    }
                    return cells;
                });
            if (!workers.TrySubmitImmediate([task] {
                    (*task)();
                }))
                break;
            entry.result = task->get_future();
            ++active;
        }
    }

    void DistantTerrain::Visit(ChunkPos origin, int level, const Columns* shown) {
        const int width = 2 << level;
        const auto gap = [width](int at, int start) {
            return std::max({start - at, at - (start + width - 1), 0});
        };
        const int dx = gap(camera.x, origin.x), dz = gap(camera.z, origin.z);
        const int d2 = dx * dx + dz * dz;
        if (d2 > horizonRadius * horizonRadius)
            return;
        const auto& tiles = layers[level].tiles;
        const auto it = tiles.find(origin);
        if (!previews && (it == tiles.end() || it->second.occupancy.none()))
            return;
        // Don't walk subtrees entirely under the full-detail disc.
        const int outerX = std::max(std::abs(origin.x - camera.x), std::abs(origin.x + width - 1 - camera.x));
        const int outerZ = std::max(std::abs(origin.z - camera.z), std::abs(origin.z + width - 1 - camera.z));
        const bool interior = InJavaViewDistance(0, 0, outerX, outerZ, fullRadius);
        if ((!previews || !shown) && interior)
            return;
        // A wide full-detail disc has a long perimeter. At 32/64 chunks use
        // two/four-block cells at its edge so the ring fits the tile budget.
        // Never coarsen beyond one chunk here: the depth boundary must be exact.
        const int finest = previews ? (fullRadius >= 96                 ? 3
                                       : (interior || fullRadius >= 52) ? 2
                                                                        : 1)
                                    : (fullRadius >= 64   ? 2
                                       : fullRadius >= 32 ? 1
                                                          : 0);
        // Give the first two rings more detail without exhausting the visible
        // tile budget before the farthest levels can be selected.
        // A procedural world fills every direction. Reserve draws for the
        // outer rings rather than dropping the horizon behind the camera.
        constexpr int previewSplit[kLevels] = {0, 0, 18, 46, 68, 88, 160, 320, 640};
        constexpr int desktopSplit[kLevels] = {0, 0, 18, 50, 124, 216, 352, 528, 800};
        const int previewDistance = platform::kDesktop ? desktopSplit[level] : previewSplit[level];
        const int split = std::max(previews ? previewDistance : (level <= 2 ? 3 : 2) * width,
                                   fullRadius + (previews ? 2 : 5));
        const bool touchesDetail = InJavaViewDistance(0, 0, dx, dz, fullRadius);
        Mask mask;
        if (previews)
            mask.set();
        else
            mask = it->second.occupancy;
        if (level > finest && d2 < split * split) {
            // Fine layers cover less ground and can age out first. Keep the parent
            // if splitting would lose explored terrain. Only sub-chunk or chunk
            // cells can be clipped exactly against the full-detail boundary.
            const auto childrenAvailable = [&] {
                static const Mask quadrant = [] {
                    Mask bits;
                    for (int z = 0; z < kSamplesPerChunk; ++z)
                        for (int x = 0; x < kSamplesPerChunk; ++x)
                            bits.set(z * kTileSide + x);
                    return bits;
                }();
                const auto& children = layers[level - 1].tiles;
                for (int z = 0; z < 2; ++z)
                    for (int x = 0; x < 2; ++x)
                        if ((mask & (quadrant << ((z * kTileSide + x) * kSamplesPerChunk))).any() &&
                            !children.contains({origin.x + x * (width / 2), origin.z + z * (width / 2)}))
                            return false;
                return true;
            };
            if (previews || (touchesDetail && width > kTileSide) || childrenAvailable()) {
                for (int z : {0, width / 2})
                    for (int x : {0, width / 2})
                        Visit({origin.x + x, origin.z + z}, level - 1, shown);
                return;
            }
        }
        if (touchesDetail) {
            const int side = kSamplesPerChunk >> level;
            Mask chunkMask;
            for (int row = 0; row < side; ++row)
                chunkMask |= Mask((1u << side) - 1) << (row * kTileSide);
            for (int z = 0; z < width; ++z)
                for (int x = 0; x < width; ++x)
                    if (InJavaViewDistance(camera.x, camera.z, origin.x + x, origin.z + z, fullRadius) &&
                        (!previews || !shown || shown->contains({origin.x + x, origin.z + z})))
                        mask &= ~(chunkMask << ((z * kTileSide + x) * side));
        }
        if (outerX * outerX + outerZ * outerZ > horizonRadius * horizonRadius) {
            for (int index = 0; index < kTileSide * kTileSide; ++index) {
                if (!mask[index])
                    continue;
                const int x = origin.x + width * (index % kTileSide) / kTileSide;
                const int z = origin.z + width * (index / kTileSide) / kTileSide;
                const int extent = std::max(width / kTileSide, 1) - 1;
                const int cellX = std::clamp(camera.x, x, x + extent) - camera.x;
                const int cellZ = std::clamp(camera.z, z, z + extent) - camera.z;
                if (cellX * cellX + cellZ * cellZ > horizonRadius * horizonRadius)
                    mask.reset(index);
            }
        }
        if (mask.any())
            pending.push_back({origin, level, it == tiles.end() ? 0 : it->second.revision, mask, d2});
    }

    void DistantTerrain::Select(ChunkPos nextCamera, int nextFull, int nextHorizon, const Columns* shown) {
        removed.clear();
        if (!dirty && camera == nextCamera && fullRadius == nextFull && horizonRadius == nextHorizon)
            return;
        dirty = false;
        camera = nextCamera;
        fullRadius = nextFull;
        horizonRadius = nextHorizon;
        pending.clear();
        constexpr int rootWidth = 1 << kLevels;
        const ChunkPos start = Origin({camera.x - horizonRadius, camera.z - horizonRadius}, rootWidth);
        if (horizonRadius > fullRadius)
            for (int z = start.z; z <= camera.z + horizonRadius; z += rootWidth)
                for (int x = start.x; x <= camera.x + horizonRadius; x += rootWidth)
                    Visit({x, z}, kLevels - 1, shown);
        // Pop nearest requests first, dropping the most distant before exceeding the GPU budget.
        const size_t budget = previews ? kPreviewBudget : kMaxVisible;
        if (pending.size() > budget) {
            std::ranges::nth_element(pending, pending.begin() + budget, std::less{}, &Draw::distanceSquared);
            pending.resize(budget);
        }
        std::ranges::sort(pending, std::greater{}, &Draw::distanceSquared);
        // The entire tile stays on the same side of each camera plane until
        // the camera crosses its bounds. No view direction or per-frame rebuild.
        std::unordered_map<ChunkPos, size_t, ChunkPosHash> selected;
        selected.reserve(pending.size());
        for (size_t i = 0; i < pending.size(); ++i)
            selected.emplace(pending[i].origin, i);
        for (Draw& draw : pending) {
            const int w = draw.WidthChunks();
            const auto o = draw.origin;
            draw.visibleSides = (camera.z < o.z + w ? 1 : 0) | (camera.x >= o.x ? 2 : 0) |
                                (camera.z >= o.z ? 4 : 0) | (camera.x < o.x + w ? 8 : 0);
            for (int side = 0; side < 4; ++side) {
                if (!(draw.visibleSides & (1 << side)))
                    continue;
                const auto pos = Neighbor(o, w, side);
                const auto it = selected.find(pos);
                if (it == selected.end())
                    continue;
                const auto& neighbor = pending[it->second];
                if (neighbor.level != draw.level || !neighbor.mask.all())
                    continue;
                draw.adjacent |= 1 << side;
                const auto& layer = layers[draw.level].tiles;
                if (auto t = layer.find(pos); t != layer.end())
                    draw.revision = std::max(draw.revision, t->second.revision);
            }
        }
        if (previews) {
            ++previews->visit;
            for (const Draw& draw : pending) {
                auto& level = previews->layers[draw.level];
                if (auto found = level.find(draw.origin); found != level.end())
                    found->second.visit = previews->visit;
            }
            for (auto& level : previews->layers)
                std::erase_if(level, [&](const auto& pair) {
                    return pair.second.visit != previews->visit;
                });
        }
        for (auto& [pos, draw] : resident)
            draw.distanceSquared = -1;
        std::erase_if(pending, [&](const Draw& draw) {
            const auto found = resident.find(draw.origin);
            if (found == resident.end() || found->second.level != draw.level)
                return false;
            auto& current = found->second;
            // A replacement may miss this frame's upload budget. Retire a tile
            // immediately if any old cells would intrude into the new view.
            if ((current.mask & ~draw.mask).any())
                return false;
            current.distanceSquared = draw.distanceSquared;
            return current.revision == draw.revision && current.mask == draw.mask &&
                   current.visibleSides == draw.visibleSides && current.adjacent == draw.adjacent;
        });
        std::erase_if(resident, [&](const auto& entry) {
            if (entry.second.distanceSquared >= 0)
                return false;
            removed.push_back(entry.first);
            return true;
        });
    }

    bool DistantTerrain::Next(Draw& draw, Tessellator& mesh) {
        if (dirty || pending.empty())
            return false;
        draw = pending.back();
        const auto& tiles = layers[draw.level].tiles;
        if (previews) {
            const auto& level = previews->layers[draw.level];
            const auto found = level.find(draw.origin);
            if (found == level.end() || !found->second.ready)
                return false;
            Tile combined;
            combined.cells = *found->second.ready;
            // Received geometry is authoritative, including edits and buildings.
            if (const auto actual = tiles.find(draw.origin); actual != tiles.end())
                for (size_t i = 0; i < combined.cells.size(); ++i)
                    if (actual->second.occupancy[i])
                        combined.cells[i] = actual->second.cells[i];
            Build(draw, combined, mesh);
        } else {
            Build(draw, tiles.at(draw.origin), mesh);
        }
        pending.pop_back();
        resident.insert_or_assign(draw.origin, draw);
        return true;
    }

    void DistantTerrain::Build(const Draw& draw, const Tile& tile, Tessellator& mesh) const {
        mesh.Begin();
        Mask remaining = draw.mask;
        // The near ring can reuse the original exterior, including non-cubes,
        // transparency and individual sides. Never copy a horizon-clipped chunk.
        if (draw.level == 0 && !previews) {
            for (int z = 0; z < 2; ++z) {
                for (int x = 0; x < 2; ++x) {
                    const auto it = details.find({draw.origin.x + x, draw.origin.z + z});
                    if (it == details.end())
                        continue;
                    const int first = (z * kTileSide + x) * kSamplesPerChunk;
                    Mask chunk;
                    for (int row = 0; row < kSamplesPerChunk; ++row)
                        chunk |= Mask(0xffffu) << (first + row * kTileSide);
                    if ((remaining & chunk).none())
                        continue;
                    for (const auto& face : it->second.shell->faces) {
                        if (SplitSlot(face.layer) >= 0) {
                            const auto normal = face.corners.front().normal;
                            const int nx = normal & 255, nz = (normal >> 16) & 255;
                            if (((normal >> 8) & 255) == 128 &&
                                ((nx == 128 && ((nz == 0 && !(draw.visibleSides & 1)) ||
                                                (nz == 255 && !(draw.visibleSides & 4)))) ||
                                 (nz == 128 && ((nx == 0 && !(draw.visibleSides & 8)) ||
                                                (nx == 255 && !(draw.visibleSides & 2))))))
                                continue;
                        }
                        mesh.AppendFace(face.corners.data(), face.layer, face.flipped);
                    }
                    remaining &= ~chunk;
                }
            }
        }
        // Match the exact neighboring column across tile boundaries. The
        // full skirt remains only where the other surface is unknown.
        std::array<const Tile*, 4> adjacent{};
        std::array<const Previews::Cells*, 4> generated{};
        for (int side = 0; side < 4; ++side) {
            if (!(draw.adjacent & (1 << side)))
                continue;
            const auto pos = Neighbor(draw.origin, draw.WidthChunks(), side);
            const auto& tiles = layers[draw.level].tiles;
            if (const auto it = tiles.find(pos); it != tiles.end())
                adjacent[side] = &it->second;
            if (previews) {
                const auto& entries = previews->layers[draw.level];
                if (auto it = entries.find(pos); it != entries.end())
                    generated[side] = it->second.ready.get();
            }
        }
        const auto across = [&](int edge, int nx, int nz, float fallback) {
            const int indexAcross = (nz & (kTileSide - 1)) * kTileSide + (nx & (kTileSide - 1));
            if (adjacent[edge] && adjacent[edge]->occupancy[indexAcross])
                return adjacent[edge]->cells[indexAcross].height;
            if (generated[edge])
                return (*generated[edge])[indexAcross].height;
            return fallback;
        };
        // A whole flat tile can still use one quad per edge if that edge's
        // neighbor height is constant, including a completely buried edge.
        const auto flatEdges = [&] {
            for (int edge = 0; edge < 4; ++edge) {
                if (!(draw.adjacent & (1 << edge)))
                    continue;
                const int dx = directions[edge].x;
                const int dz = directions[edge].z;
                const int nx = dx > 0 ? kTileSide : dx;
                const int nz = dz > 0 ? kTileSide : dz;
                const float start = across(edge, nx, nz, -64);
                for (int i = 1; i < kTileSide; ++i)
                    if (across(edge, dx ? nx : i, dz ? nz : i, -64) != start)
                        return false;
            }
            return true;
        };
        // Keep texture density independent of the sampling interval. A flat
        // plateau needs one tiled quad even when it spans several chunks.
        const bool uniform = draw.WidthChunks() <= 16 && remaining.all() &&
                             std::ranges::all_of(tile.cells,
                                                 [&](const SurfaceSample& sample) {
                                                     return sample == tile.cells.front();
                                                 }) &&
                             flatEdges();
        const float width = static_cast<float>(kSampleWidth << draw.level) * (uniform ? kTileSide : 1);
        Mask tops = remaining;
        for (int index = 0; index < (uniform ? 1 : kTileSide * kTileSide); ++index) {
            if (!remaining[index])
                continue;
            const int x = index % kTileSide, z = index / kTileSide;
            const float x0 = draw.origin.x * 16.0f + x * width, z0 = draw.origin.z * 16.0f + z * width;
            const float x1 = x0 + width, z1 = z0 + width;
            const auto& sample = tile.cells[index];
            const float y = sample.height;
            const int atlas = static_cast<int>(sample.light >> 16);
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(atlas, u0, v0, u1, v1);
            const float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
            float color[4][3];
            for (auto& rgb : color)
                for (int i = 0; i < 3; ++i)
                    rgb[i] = static_cast<float>((sample.color >> (8 * i)) & 255) / 255.0f;
            const float light = (sample.light & 255) / 16.0f;
            const float sky = ((sample.light >> 8) & 255) / 16.0f;
            const float top[4][3] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
            // Merge identical neighboring tops, leaving the edge profile intact.
            if (tops[index]) {
                int run = 1;
                while (!uniform && x + run < kTileSide && run * width < 256 && tops[index + run] &&
                       tile.cells[index + run] == sample)
                    ++run;
                int rows = 1;
                while (!uniform && z + rows < kTileSide && rows * width < 256) {
                    const int start = index + rows * kTileSide;
                    int col = 0;
                    while (col < run && tops[start + col] && tile.cells[start + col] == sample)
                        ++col;
                    if (col != run)
                        break;
                    ++rows;
                }
                for (int row = 0; row < rows; ++row)
                    for (int col = 0; col < run; ++col)
                        tops.reset(index + row * kTileSide + col);
                const float endX = x0 + run * width, endZ = z0 + rows * width;
                const float plateau[4][3] = {{x0, y, z0}, {endX, y, z0}, {endX, y, endZ}, {x0, y, endZ}};
                mesh.AddQuad(plateau, color, uv, false, light, sky);
                mesh.RepeatLastFace(run * width, rows * width);
            }
            const auto wall = [&](int nx, int nz, int edge) {
                if (!(draw.visibleSides & (1 << edge)))
                    return;
                // Preview elevations can differ substantially from a loaded cliff.
                // Seal open edges down to the world floor without changing shared faces.
                float bottom = previews ? -64.0f : y - std::clamp(width * 2, 8.0f, 64.0f);
                if (!uniform && nx >= 0 && nz >= 0 && nx < kTileSide && nz < kTileSide) {
                    const int neighbor = nz * kTileSide + nx;
                    if (draw.mask[neighbor])
                        bottom = tile.cells[neighbor].height;
                } else if (draw.adjacent & (1 << edge)) {
                    bottom = across(edge, uniform && nx > 0 ? kTileSide : nx,
                                    uniform && nz > 0 ? kTileSide : nz, bottom);
                }
                if (bottom >= y)
                    return;
                const auto& a = top[edge];
                const auto& b = top[(edge + 1) % 4];
                const float side[4][3] = {
                    {a[0], y, a[2]}, {a[0], bottom, a[2]}, {b[0], bottom, b[2]}, {b[0], y, b[2]}};
                float shade[4][3];
                for (auto& rgb : shade)
                    for (int i = 0; i < 3; ++i)
                        rgb[i] = (sample.untintedSide ? 1.0f : color[0][i]) * (edge % 2 ? 0.6f : 0.8f);
                if (sample.sideTile && sample.sideTile != atlas)
                    BlockLibrary::TileUV(sample.sideTile, u0, v0, u1, v1);
                const float sideUv[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
                mesh.AddQuad(side, shade, sideUv, false, light, sky);
                mesh.RepeatLastFace(width, y - bottom);
            };
            wall(x, z - 1, 0);
            wall(x + 1, z, 1);
            wall(x, z + 1, 2);
            wall(x - 1, z, 3);
        }
        mesh.End(true);
        mesh.ComputeBounds();
    }
}
