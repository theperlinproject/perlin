#include "client/systems/renderer/chunk/BlockPicture.hpp"

#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/gfx/QuadIndices.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <map>

namespace perlin {
    namespace {
        constexpr int kSmallestCell = 4;
        // Keeps the neighbours of a tile out of its edges.
        constexpr int kBorder = 1;

        int ColumnsFor(size_t tiles) {
            int columns = 1;
            while (static_cast<size_t>(columns) * static_cast<size_t>(columns) < tiles)
                ++columns;
            return columns;
        }

        struct Face {
            uint32_t base = 0;
            std::array<uint8_t, kIndicesPerQuad> order{};
            const Vertex* vertices = nullptr;
            BlockSheet::Alpha alpha = BlockSheet::Alpha::Opaque;
            float depth = 0; // larger is closer to the viewer
        };

        BlockSheet::Alpha AlphaOf(RenderLayer layer) {
            switch (layer) {
            case RenderLayer::Solid:
                return BlockSheet::Alpha::Opaque;
            case RenderLayer::Cutout:
            case RenderLayer::CutoutCull:
                return BlockSheet::Alpha::Cutout;
            case RenderLayer::Translucent:
            case RenderLayer::TranslucentCull:
                return BlockSheet::Alpha::Blended;
            }
            return BlockSheet::Alpha::Opaque;
        }

        bool BothSides(RenderLayer layer) {
            return layer == RenderLayer::Cutout || layer == RenderLayer::Translucent;
        }

        glm::vec3 NormalOf(const Vertex& vertex) {
            const auto axis = [&](int shift) {
                return static_cast<float>((vertex.normal >> shift) & 255u) / 255.0f * 2.0f - 1.0f;
            };
            return {axis(0), axis(8), axis(16)};
        }

        // The colour of the lightmap between its texels. `block` and `sky` are sixteenths of a level.
        glm::vec3 LightAt(const uint8_t* lightmap, int block, int sky) {
            const auto texel = [&](int x, int y) {
                const uint8_t* p = lightmap + (y * kLightmapSize + x) * 4;
                return glm::vec3(p[0], p[1], p[2]) / 255.0f;
            };
            constexpr int last = kLightmapSize - 1;
            const int x = std::min(block >> 4, last), y = std::min(sky >> 4, last);
            const int right = std::min(x + 1, last), below = std::min(y + 1, last);
            const float fx = static_cast<float>(block & 15) / 16.0f,
                        fy = static_cast<float>(sky & 15) / 16.0f;
            const glm::vec3 upper = texel(x, y) * (1.0f - fx) + texel(right, y) * fx;
            const glm::vec3 lower = texel(x, below) * (1.0f - fx) + texel(right, below) * fx;
            return upper * (1.0f - fy) + lower * fy;
        }
    }

    BlockSheet::BlockSheet(size_t tiles, int tilePixels, float pixelsPerBlock) {
        cell = std::max(1, tilePixels);
        columns = ColumnsFor(tiles);
        const auto halves = [&] {
            return cell % 2 == 0 && cell / 2 >= kSmallestCell;
        };
        while (halves() && static_cast<float>(cell / 2) >= pixelsPerBlock)
            cell /= 2;
        while (halves() && columns * (cell + 2 * kBorder) > kMaxSide)
            cell /= 2;
        side = columns * (cell + 2 * kBorder);
        pixels.assign(static_cast<size_t>(side) * static_cast<size_t>(side) * 4, 0);
    }

    void BlockSheet::Draw(size_t index, std::span<const uint8_t> tile, int tilePixels, Alpha alpha) {
        if (cell <= 0 || tilePixels < cell || tilePixels % cell ||
            index >= static_cast<size_t>(columns) * static_cast<size_t>(columns) ||
            tile.size() < static_cast<size_t>(tilePixels) * static_cast<size_t>(tilePixels) * 4)
            return;
        const int step = tilePixels / cell, stride = cell + 2 * kBorder;
        const int left = static_cast<int>(index % static_cast<size_t>(columns)) * stride;
        const int top = static_cast<int>(index / static_cast<size_t>(columns)) * stride;
        for (int y = 0; y < stride; ++y)
            for (int x = 0; x < stride; ++x) {
                const int fromX = std::clamp(x - kBorder, 0, cell - 1) * step;
                const int fromY = std::clamp(y - kBorder, 0, cell - 1) * step;
                // Transparent texels have colours that nobody is meant to see.
                uint32_t sum[3] = {0, 0, 0}, covered = 0, weight = 0;
                for (int dy = 0; dy < step; ++dy)
                    for (int dx = 0; dx < step; ++dx) {
                        const uint8_t* p =
                            &tile[static_cast<size_t>((fromY + dy) * tilePixels + fromX + dx) * 4];
                        const uint32_t w = alpha == Alpha::Opaque ? 255u : p[3];
                        for (int i = 0; i < 3; ++i)
                            sum[i] += p[i] * w;
                        weight += w;
                        covered += p[3];
                    }
                uint8_t* out = &pixels[static_cast<size_t>((top + y) * side + left + x) * 4];
                for (int i = 0; i < 3; ++i)
                    out[i] = static_cast<uint8_t>(weight ? sum[i] / weight : 0);
                const auto mean = static_cast<uint8_t>(covered / static_cast<uint32_t>(step * step));
                out[3] = alpha == Alpha::Opaque    ? 255
                         : alpha == Alpha::Blended ? mean
                         : mean >= 128             ? 255
                                                   : 0;
            }
    }

    std::array<float, 2> BlockSheet::Place(size_t index, float u, float v) const {
        if (side <= 0)
            return {0.0f, 0.0f};
        const int stride = cell + 2 * kBorder;
        const auto at = [&](size_t tile, float inside) {
            return (static_cast<float>(static_cast<int>(tile) * stride + kBorder) +
                    std::clamp(inside, 0.0f, 1.0f) * static_cast<float>(cell)) /
                   static_cast<float>(side);
        };
        return {at(index % static_cast<size_t>(columns), u), at(index / static_cast<size_t>(columns), v)};
    }

    BlockPicture BlockPicture::Arrange(std::span<Tessellator> columns, const glm::ivec3& origin,
                                       const glm::vec3& towardsViewer) {
        BlockPicture out;
        std::vector<Face> faces;
        for (Tessellator& mesh : columns) {
            out.specials.insert(out.specials.end(), mesh.Specials().begin(), mesh.Specials().end());
            const std::vector<Vertex>& vertices = mesh.Vertices();
            for (const RenderLayer layer : {RenderLayer::Solid, RenderLayer::Cutout, RenderLayer::CutoutCull,
                                            RenderLayer::Translucent, RenderLayer::TranslucentCull}) {
                const std::vector<uint32_t>& list = mesh.Indices(layer);
                for (size_t i = 0; i + kIndicesPerQuad <= list.size() && faces.size() < kMaxFaces;
                     i += kIndicesPerQuad) {
                    Face face;
                    face.base = list[i] & ~3u;
                    if (face.base + kVerticesPerQuad > vertices.size())
                        continue;
                    face.vertices = &vertices[face.base];
                    if (!BothSides(layer) && glm::dot(NormalOf(*face.vertices), towardsViewer) <= 0.0f)
                        continue;
                    for (size_t k = 0; k < kIndicesPerQuad; ++k)
                        face.order[k] = static_cast<uint8_t>((list[i + k] - face.base) & 3u);
                    for (size_t k = 0; k < kVerticesPerQuad; ++k) {
                        const Vertex& v = face.vertices[k];
                        face.depth += glm::dot(glm::vec3(v.x, v.y, v.z) - glm::vec3(origin), towardsViewer);
                    }
                    face.alpha = AlphaOf(layer);
                    faces.push_back(face);
                }
            }
        }
        std::ranges::stable_sort(faces, [](const Face& a, const Face& b) {
            if (a.alpha != b.alpha)
                return a.alpha < b.alpha;
            return a.alpha == BlockSheet::Alpha::Blended && a.depth < b.depth;
        });

        std::map<Tile, uint16_t> known;
        out.corners.reserve(faces.size() * kVerticesPerQuad);
        out.indices.reserve(faces.size() * kIndicesPerQuad);
        for (const Face& face : faces) {
            const Tile tile{static_cast<uint16_t>(face.vertices->light >> 16), face.alpha};
            const auto [entry, added] = known.try_emplace(tile, static_cast<uint16_t>(out.tiles.size()));
            if (added)
                out.tiles.push_back(tile);
            Range& range = out.ranges[static_cast<size_t>(face.alpha)];
            if (!range.count)
                range.first = static_cast<uint32_t>(out.indices.size());
            range.count += kIndicesPerQuad;
            const auto base = static_cast<uint32_t>(out.corners.size());
            for (const uint8_t corner : face.order)
                out.indices.push_back(base + corner);
            for (size_t k = 0; k < kVerticesPerQuad; ++k) {
                const Vertex& v = face.vertices[k];
                Corner corner;
                corner.at = glm::vec3(v.x, v.y, v.z) - glm::vec3(origin);
                corner.u = v.u;
                corner.v = v.v;
                corner.color = v.rgba;
                corner.blockLight = static_cast<uint8_t>(v.light & 255u);
                corner.skyLight = static_cast<uint8_t>((v.light >> 8) & 255u);
                corner.tile = entry->second;
                out.corners.push_back(corner);
            }
        }
        return out;
    }

    std::optional<BlockPicture> BlockPicture::Take(Level& level, const MeshArea& area, BlockLibrary& library,
                                                   BiomeTints* tints, TerrainLighting lighting,
                                                   const glm::vec3& towardsViewer) {
        std::vector<ChunkPos> places;
        for (int z = area.lo.z >> 4; z <= (area.hi.z - 1) >> 4; ++z)
            for (int x = area.lo.x >> 4; x <= (area.hi.x - 1) >> 4; ++x) {
                if (!level.ColumnReady(x, z))
                    return std::nullopt;
                places.push_back({x, z});
            }
        std::vector<Tessellator> columns(places.size());
        for (size_t i = 0; i < places.size(); ++i) {
            columns[i].Begin();
            // Every block needs its own part of the sheet.
            columns[i].KeepFacesApart();
            BuildChunkMesh(level, places[i], columns[i], &library, tints, nullptr, lighting, nullptr, false,
                           &area);
            columns[i].End();
        }
        return Arrange(columns, area.lo, towardsViewer);
    }

    std::vector<UiVertex> BlockPicture::Vertices(const BlockSheet& sheet, const uint8_t* lightmap) const {
        std::vector<UiVertex> out;
        out.reserve(corners.size());
        for (const Corner& corner : corners) {
            const glm::vec3 light = LightAt(lightmap, corner.blockLight, corner.skyLight);
            uint32_t color = corner.color & 0xFF000000u;
            for (int i = 0; i < 3; ++i) {
                const float lit = static_cast<float>((corner.color >> (8 * i)) & 255u) * light[i];
                color |= static_cast<uint32_t>(std::lround(std::clamp(lit, 0.0f, 255.0f))) << (8 * i);
            }
            const auto [u, v] = sheet.Place(corner.tile, corner.u, corner.v);
            out.push_back({corner.at.x, corner.at.y, corner.at.z, color, u, v});
        }
        return out;
    }
}
