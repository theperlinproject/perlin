#pragma once
#include "client/systems/blocks/BeaconShape.hpp"
#include "client/systems/entity/PluginCull.hpp"
#include "client/systems/gfx/RenderContext.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin {
    struct Frustum;
    namespace ui {
        class McFont;
    }
}

namespace perlin::entity {
    // The skulls are in the order of the server's skull type, and each copper group by oxidation.
    enum class BlockEntityModel : uint8_t {
        SkeletonSkull,
        WitherSkeletonSkull,
        ZombieHead,
        PlayerHead,
        CreeperHead,
        DragonHead,
        PiglinHead,
        CopperGolem,
        ExposedCopperGolem,
        WeatheredCopperGolem,
        OxidizedCopperGolem,
        Conduit,
        StandingBanner,
        WallBanner,
        Chest,
        TrappedChest,
        EnderChest,
        CopperChest,
        ExposedCopperChest,
        WeatheredCopperChest,
        OxidizedCopperChest,
        DoubleChest,
        DoubleTrappedChest,
        DoubleCopperChest,
        DoubleExposedCopperChest,
        DoubleWeatheredCopperChest,
        DoubleOxidizedCopperChest,
        ShulkerBox,
        PistonArm,
        StickyPistonArm
    };

    // The way a piston points. Its sideways states are numbered the other way round than the usual faces.
    inline glm::ivec3 PistonWay(int facing) {
        static constexpr int kWays[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, 1},
                                            {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}};
        const auto& way = kWays[facing >= 0 && facing < 6 ? facing : 0];
        return {way[0], way[1], way[2]};
    }

    struct BlockEntityDraw {
        enum class Kind { Bed, Sign, Model, DecoratedPot, MovingBlock, EndPortal, Beacon };
        BlockEntityModel model = BlockEntityModel::SkeletonSkull;
        std::vector<std::pair<std::string, int>> patterns;
        bool onWall = false;
        int face = 1;
        float lid = 0.0f; // or how far the arm of a piston is out
        uint16_t block = 0;
        Kind kind = Kind::Bed;
        glm::dvec3 origin{0.0};
        float yaw = 0.0f;
        int color = 14;
        bool hanging = false;
        bool wall = false;
        // A hanging sign with one wide chain instead of two.
        bool chainsMeet = false;
        std::string signTexture;
        std::string front, back;
        uint32_t frontColor = 0xFF000000u, backColor = 0xFF000000u;
        bool frontGlow = false, backGlow = false;
        std::string headTexture;
        std::array<std::string, 4> sherds;
        std::vector<BeamSegment> beam;
        bool operator==(const BlockEntityDraw&) const = default;
    };

    inline bool IsPistonArm(const BlockEntityDraw& d) {
        return d.kind == BlockEntityDraw::Kind::Model &&
               (d.model == BlockEntityModel::PistonArm || d.model == BlockEntityModel::StickyPistonArm);
    }

    // The place whose light a block entity has. The arm of a piston has the light around its plate.
    inline glm::dvec3 BlockEntityCentre(const BlockEntityDraw& d) {
        const glm::dvec3 centre = d.origin + 0.5;
        return IsPistonArm(d) ? centre + glm::dvec3(PistonWay(d.face)) * (d.lid + 0.375) : centre;
    }

    // Sign text is drawn up to 32 blocks away and other block entities up to 64.
    // Sign boards follow the same visibility range as the terrain.
    inline bool BlockEntityInRange(BlockEntityDraw::Kind kind, const glm::dvec3& origin,
                                   const glm::dvec3& camera) {
        const glm::dvec3 delta = origin + glm::dvec3(0.5, 0.5, 0.5) - camera;
        const double range = kind == BlockEntityDraw::Kind::Sign ? 32.0 : 64.0;
        return !(glm::dot(delta, delta) > range * range);
    }

    struct MeshBatch {
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<int8_t> light;
    };

    struct OverlayMeshBatch : MeshBatch {
        bool overlay = false;
        const char* block = "minecraft:player_head";
    };

    struct BlockEntityBatches {
        std::unordered_map<int, MeshBatch> beds;
        std::map<std::string, OverlayMeshBatch> models;
        MeshBatch text;
    };

    struct BlockEntityScene {
        glm::dvec3 camera{0.0};
        const Frustum* frustum = nullptr;
        std::function<bool(int, int, int)> sectionReached;
        std::function<glm::vec3(const glm::dvec3&)> light;
        std::function<glm::ivec2(const glm::dvec3&)> lightLevels;
        double worldTicks = 0;
        bool packLit = false;
        bool bedrockStyle = false;
        ui::McFont* font = nullptr;
        bool signTextAvailable = false;
        PluginCull* pluginCull = nullptr;
    };

    // The quads of one block entity in the world, without the light at its place.
    struct BlockEntityPiece {
        struct Shade {
            glm::vec3 tint{1.0f};
            float face = 1.0f;
            bool lit = true;
            bool operator==(const Shade&) const = default;
        };
        std::vector<UiVertex> vertices;
        std::vector<Shade> shades; // one per quad
        std::string texture;
        const char* block = nullptr;
        bool overlay = false;
    };

    // Keeps the pieces of block entities that look the same as in the frame before.
    class BlockEntityPieces {
    public:
        struct Style {
            bool packLit = false, bedrock = false, javaMetrics = false;
            uint32_t fontVersion = 0, fontRevision = 0;
            bool operator==(const Style&) const = default;
        };
        struct Entry {
            BlockEntityDraw draw;
            Style style;
            bool ready = false;
            uint32_t frame = 0;
            std::vector<BlockEntityPiece> pieces;
        };
        struct PlaceHash {
            size_t operator()(const glm::dvec3& place) const {
                const auto mix = [](double value, uint64_t factor) {
                    return static_cast<uint64_t>(static_cast<int64_t>(value)) * factor;
                };
                return static_cast<size_t>(mix(place.x, 73856093) ^ mix(place.y, 19349663) ^
                                           mix(place.z, 83492791));
            }
        };
        std::unordered_map<glm::dvec3, Entry, PlaceHash> entries;
        BlockEntityBatches batches;
        uint32_t frame = 0;
    };

    bool BuildChestCrackMesh(const std::vector<BlockEntityDraw>& draws, glm::ivec3 target, MeshBatch& mesh);

    // The batches last until the next call with the same pieces.
    const BlockEntityBatches& BuildBlockEntityBatches(const std::vector<BlockEntityDraw>& draws,
                                                      const BlockEntityScene& scene,
                                                      BlockEntityPieces& pieces);

    const char* BedBlockName(int color);
    std::string BedTextureName(int color);
}
