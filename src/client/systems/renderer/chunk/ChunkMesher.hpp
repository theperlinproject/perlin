#pragma once
#include "world/level/Level.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace perlin {
    class Tessellator;
    class BlockLibrary;
    class BiomeTints;

    enum class TerrainLighting {
        Java,
        Bedrock,
        BedrockNether,
        BedrockStyle,
        BedrockStyleNether,
        BedrockStyleJavaLighting,
        Beta173
    };

    constexpr bool UsesBedrockStyle(TerrainLighting lighting) {
        return lighting == TerrainLighting::BedrockStyle || lighting == TerrainLighting::BedrockStyleNether ||
               lighting == TerrainLighting::BedrockStyleJavaLighting;
    }

    constexpr bool UsesJavaLighting(TerrainLighting lighting) {
        return lighting == TerrainLighting::Java || lighting == TerrainLighting::Beta173 ||
               lighting == TerrainLighting::BedrockStyleJavaLighting;
    }

    constexpr bool UsesNetherLighting(TerrainLighting lighting) {
        return lighting == TerrainLighting::BedrockNether || lighting == TerrainLighting::BedrockStyleNether;
    }

    int BlockLightOpacity(BlockLibrary& library, uint16_t id);
    // A whole block that nothing behind it shows through, as the mesher draws it now.
    bool BlockHidesView(BlockLibrary& library, uint16_t id);
    bool BlockFaceOcclusion(uint16_t id, FaceOcclusion& out);

    void MeshProfilePrint();
    void MesherInvalidateCaches();
    struct BlockMaterial {
        float opacity = 1.0f;
        bool fullbright = false;
        std::array<float, 3> tint{1, 1, 1};
    };
    struct BlockRemapTable {
        // In place of the colours of the biome.
        struct Colors {
            std::optional<std::array<float, 3>> grass, foliage, water;
            // How white grass and leaves are, from 0 to 1.
            float snow = 0.0f;
            bool operator==(const Colors&) const = default;
        } colors;
        std::vector<BlockMaterial> materials;
        BlockMaterial Material(uint16_t id) const {
            return id < materials.size() ? materials[id] : BlockMaterial{};
        }
        std::vector<uint16_t> map;
        bool fullbright = false;
    };
    void MesherSetBlockRemap(std::shared_ptr<const BlockRemapTable> table);
    uint64_t MesherBlockRemapEpoch();
    struct MeshReuse {
        std::shared_ptr<const Tessellator> mesh;
        uint64_t generation = 0;
        uint64_t key = 0;
        int cellBase = 0, cellRows = 0, lightBase = 0, lightRows = 0, faceLo = 0;
        std::vector<uint16_t> cells, liquid;
        std::vector<uint8_t> biome, grassBiomes, light;
        int rebuilt = 0, copied = 0;
    };

    // Scheduled builds may keep the resident mesh when all inputs match. A missing
    // key means the column disappeared before the worker acquired its snapshot.
    struct MeshUploadInfo {
        std::optional<uint64_t> snapshotKey;
        bool unchanged = false;
    };

    // Blocks from lo up to the one before hi. Everything around them counts as air.
    struct MeshArea {
        glm::ivec3 lo{0}, hi{0};
    };

    // An area cannot be combined with reuse.
    void BuildChunkMesh(Level& level, const ChunkPos& pos, Tessellator& tess, BlockLibrary* library,
                        BiomeTints* tints, MeshReuse* reuse = nullptr,
                        TerrainLighting terrainLighting = TerrainLighting::Java,
                        MeshUploadInfo* upload = nullptr, bool cullInnerLeaves = false,
                        const MeshArea* area = nullptr);
}
