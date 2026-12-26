#include "client/systems/renderer/chunk/DistantTerrain.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "world/level/chunk/ViewDistance.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>

namespace perlin {
    namespace {
        constexpr int kSamplesPerChunk = 4;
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

    ChunkSurface SampleTerrain(ChunkPos pos, const Tessellator& mesh) {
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

    void DistantTerrain::Record(ChunkPos pos, const ChunkSurface& surface) {
        ChunkPos origin = Origin(pos, 2);
        ChunkSurface block = surface;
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
                        tile.occupancy |= uint64_t{1} << i;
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
                    const auto bit = uint64_t{1} << index;
                    tile.occupancy = sample.color ? tile.occupancy | bit : tile.occupancy & ~bit;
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
            block = {};
            for (int z = 0; z < kTileSide; ++z)
                for (int x = 0; x < kTileSide; ++x)
                    Include(block[(z / 2) * kSamplesPerChunk + x / 2], tile.cells[z * kTileSide + x]);
            const auto parent = Origin(pos, 4 << level);
            offsetX = origin.x == parent.x ? 0 : kSamplesPerChunk;
            offsetZ = origin.z == parent.z ? 0 : kSamplesPerChunk;
            origin = parent;
        }
    }

    void DistantTerrain::Visit(ChunkPos origin, int level) {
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
        if (it == tiles.end() || !it->second.occupancy)
            return;
        // Don't walk subtrees entirely under the full-detail disc.
        const int outerX = std::max(std::abs(origin.x - camera.x), std::abs(origin.x + width - 1 - camera.x));
        const int outerZ = std::max(std::abs(origin.z - camera.z), std::abs(origin.z + width - 1 - camera.z));
        if (InJavaViewDistance(0, 0, outerX, outerZ, fullRadius))
            return;
        // A wide full-detail disc has a long perimeter. At 32/64 chunks use
        // eight/sixteen-block cells at its edge so the ring fits the tile budget.
        // Never coarsen beyond one chunk here: the depth boundary must be exact.
        const int finest = fullRadius >= 64 ? 2 : fullRadius >= 32 ? 1 : 0;
        const int split = std::max(2 * width, fullRadius + 2);
        const bool touchesDetail = InJavaViewDistance(0, 0, dx, dz, fullRadius);
        uint64_t mask = it->second.occupancy;
        if (level > finest && d2 < split * split) {
            // Fine layers cover less ground and can age out first. Keep the parent
            // if splitting would lose explored terrain. Only sub-chunk or chunk
            // cells can be clipped exactly against the full-detail boundary.
            const auto childrenAvailable = [&] {
                constexpr uint64_t quadrant = 0x0f0f0f0f;
                const auto& children = layers[level - 1].tiles;
                for (int z = 0; z < 2; ++z)
                    for (int x = 0; x < 2; ++x)
                        if ((mask & (quadrant << (z * 32 + x * 4))) &&
                            !children.contains({origin.x + x * (width / 2), origin.z + z * (width / 2)}))
                            return false;
                return true;
            };
            if ((touchesDetail && width > kTileSide) || childrenAvailable()) {
                for (int z : {0, width / 2})
                    for (int x : {0, width / 2})
                        Visit({origin.x + x, origin.z + z}, level - 1);
                return;
            }
        }
        if (touchesDetail) {
            const int side = kSamplesPerChunk >> level;
            uint64_t chunkMask = 0;
            for (int row = 0; row < side; ++row)
                chunkMask |= ((uint64_t{1} << side) - 1) << (row * kTileSide);
            for (int z = 0; z < width; ++z)
                for (int x = 0; x < width; ++x)
                    if (InJavaViewDistance(camera.x, camera.z, origin.x + x, origin.z + z, fullRadius))
                        mask &= ~(chunkMask << ((z * kTileSide + x) * side));
        }
        if (outerX * outerX + outerZ * outerZ > horizonRadius * horizonRadius) {
            for (uint64_t bits = mask; bits; bits &= bits - 1) {
                const int index = std::countr_zero(bits);
                const int x = origin.x + width * (index % kTileSide) / kTileSide;
                const int z = origin.z + width * (index / kTileSide) / kTileSide;
                const int extent = std::max(width / kTileSide, 1) - 1;
                const int cellX = std::clamp(camera.x, x, x + extent) - camera.x;
                const int cellZ = std::clamp(camera.z, z, z + extent) - camera.z;
                if (cellX * cellX + cellZ * cellZ > horizonRadius * horizonRadius)
                    mask &= ~(uint64_t{1} << index);
            }
        }
        if (mask)
            pending.push_back({origin, level, it->second.revision, mask, d2});
    }

    void DistantTerrain::Select(ChunkPos nextCamera, int nextFull, int nextHorizon) {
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
                    Visit({x, z}, kLevels - 1);
        // Pop nearest requests first, dropping the most distant before exceeding the GPU budget.
        if (pending.size() > kMaxVisible) {
            std::ranges::nth_element(pending, pending.begin() + kMaxVisible, std::less{},
                                     &Draw::distanceSquared);
            pending.resize(kMaxVisible);
        }
        std::ranges::sort(pending, std::greater{}, &Draw::distanceSquared);
        for (auto& [pos, draw] : resident)
            draw.distanceSquared = -1;
        std::erase_if(pending, [&](const Draw& draw) {
            const auto found = resident.find(draw.origin);
            if (found == resident.end() || found->second.level != draw.level)
                return false;
            auto& current = found->second;
            // A replacement may miss this frame's upload budget. Retire a tile
            // immediately if any old cells would intrude into the new view.
            if (current.mask & ~draw.mask)
                return false;
            current.distanceSquared = draw.distanceSquared;
            return current.revision == draw.revision && current.mask == draw.mask;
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
        pending.pop_back();
        Build(draw, layers[draw.level].tiles.at(draw.origin), mesh);
        resident.insert_or_assign(draw.origin, draw);
        return true;
    }

    void DistantTerrain::Build(const Draw& draw, const Tile& tile, Tessellator& mesh) {
        mesh.Begin();
        // Fog is evaluated per vertex on some backends. Merging across the
        // entire fog ramp would tint thousands of blocks before its start.
        constexpr int maxMergedWidthChunks = 16;
        const bool uniform = draw.WidthChunks() <= maxMergedWidthChunks && draw.mask == ~uint64_t{} &&
                             std::ranges::all_of(tile.cells, [&](const SurfaceSample& sample) {
                                 return sample == tile.cells.front();
                             });
        const float width = static_cast<float>(kSampleWidth << draw.level) * (uniform ? kTileSide : 1);
        for (uint64_t bits = uniform ? 1 : draw.mask; bits; bits &= bits - 1) {
            const int index = std::countr_zero(bits);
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
            mesh.AddQuad(top, color, uv, false, light, sky);
            // Adjacent cells share a wall. Short skirts seal the seams across tile resolutions.
            const auto wall = [&](int nx, int nz, int edge) {
                float bottom = y - 64.0f;
                if (!uniform && nx >= 0 && nz >= 0 && nx < kTileSide && nz < kTileSide) {
                    const int neighbor = nz * kTileSide + nx;
                    if ((draw.mask >> neighbor) & 1)
                        bottom = tile.cells[neighbor].height;
                }
                if (bottom >= y)
                    return;
                const auto& a = top[edge];
                const auto& b = top[(edge + 1) % 4];
                const float side[4][3] = {
                    {a[0], y, a[2]}, {a[0], bottom, a[2]}, {b[0], bottom, b[2]}, {b[0], y, b[2]}};
                mesh.AddQuad(side, color, uv, false, light, sky);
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
