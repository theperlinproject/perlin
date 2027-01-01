#pragma once
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "render/UiPrimitives.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perlin {
    // One texture with the block tiles that a picture shows.
    struct BlockSheet {
        // Opaque ignores the alpha of the tile, cutout keeps it as all or nothing.
        enum class Alpha : uint8_t { Opaque, Cutout, Blended };
        static constexpr int kMaxSide = 2048;

        int cell = 0;    // pixels of a tile, without the border around it
        int columns = 0; // tiles next to each other
        int side = 0;    // pixels of the texture
        std::vector<uint8_t> pixels;

        // Halves large tiles until a block has about as many pixels as it covers on the screen.
        BlockSheet(size_t tiles, int tilePixels, float pixelsPerBlock);
        BlockSheet() = default;

        void Draw(size_t index, std::span<const uint8_t> tile, int tilePixels, Alpha alpha);
        std::array<float, 2> Place(size_t index, float u, float v) const;
    };

    // A few blocks of a level as a mesh for the interface, seen from one direction without perspective.
    struct BlockPicture {
        // The faces of larger pictures are left out, from the last to the first.
        static constexpr size_t kMaxFaces = 60'000;

        struct Tile {
            uint16_t tile = 0;
            BlockSheet::Alpha alpha = BlockSheet::Alpha::Opaque;
            auto operator<=>(const Tile&) const = default;
        };
        struct Corner {
            glm::vec3 at{0.0f}; // from the lower corner of the area
            float u = 0, v = 0; // in the tile
            uint32_t color = 0;
            uint8_t blockLight = 0, skyLight = 0; // sixteenths of a level
            uint16_t tile = 0;                    // index in `tiles`
        };
        struct Range {
            uint32_t first = 0, count = 0;
        };

        std::vector<Corner> corners;
        std::vector<uint32_t> indices;
        // Of the indices, by BlockSheet::Alpha. Blended faces are ordered from the back to the front.
        std::array<Range, 3> ranges{};
        std::vector<Tile> tiles;
        // Blocks with a model of their own, in the coordinates of the level.
        std::vector<SpecialBlock> specials;

        static BlockPicture Arrange(std::span<Tessellator> columns, const glm::ivec3& origin,
                                    const glm::vec3& towardsViewer);
        // Nothing while a chunk of the area is not there.
        static std::optional<BlockPicture> Take(Level& level, const MeshArea& area, BlockLibrary& library,
                                                BiomeTints* tints, TerrainLighting lighting,
                                                const glm::vec3& towardsViewer);

        // Lit with a lightmap of kLightmapBytes.
        std::vector<UiVertex> Vertices(const BlockSheet& sheet, const uint8_t* lightmap) const;
    };
}
