#pragma once
#include "client/systems/renderer/chunk/mesh/BedrockPlants.hpp"
#include <unordered_set>
#include <mutex>
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/renderer/chunk/SectionConnectivity.hpp"
#include "util/Log.hpp"
#include "world/level/Level.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/blocks/JavaGrass.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/blocks/BlockModels.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/gfx/BedrockLighting.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "world/level/lighting/ChunkLighting.hpp"
#include "world/level/lighting/LightRegistry.hpp"
#include "world/level/lighting/LightStore.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "world/movement/BambooShape.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>

#if defined(_MSC_VER)
#define PERLIN_HOT __forceinline
#else
#define PERLIN_HOT inline __attribute__((always_inline))
#endif

namespace perlin::mesh_detail {
    static constexpr float kShadeTop = 1.0f;
    static constexpr float kShadeBottom = 0.5f;
    static constexpr float kShadeX = 0.6f;
    static constexpr float kShadeZ = 0.8f;

    static constexpr int kBiomeBlendRadius = 2;
    static constexpr int kBiomeWidth = 16 + 2 * kBiomeBlendRadius;
    static constexpr int kGrassBiomeStep = 4;
    static constexpr int kGrassBiomeMin = -8;
    static constexpr int kGrassBiomeMax = 20;
    static constexpr int kGrassBiomeWidth = (kGrassBiomeMax - kGrassBiomeMin) / kGrassBiomeStep + 1;
    static constexpr int kGrassBiomeRow = kGrassBiomeWidth * kGrassBiomeWidth;
    static constexpr int kGrassBiomeSection = kGrassBiomeRow * kGrassBiomeWidth;
    enum class Portal : uint8_t { None, End, Gateway, NetherX, NetherZ, NetherUnknown };
    struct GeomInfo {
        bool slab = false;
        bool slabTop = false;
        bool dblPlant = false;
        bool upper = false;
        int snowH = -1;
        int liquidDepth = -1;
        int growth = -1;
        bool stair = false;
        bool stoneStairs = false;
        int stairDir = 0;
        bool stairTop = false;
        int stairCorner = 0;
        // East, west, south, north, up, down.
        std::optional<std::array<bool, 6>> chorusArms;
        bool fence = false;
        bool fenceArm[4] = {false, false, false, false};
        bool wall = false;
        int wallArm[4] = {0, 0, 0, 0};
        bool wallPost = false;
        int cakeBites = -1;
        int vineBits = -1; // vine_direction_bits: 1 south, 2 west, 4 north, 8 east
        bool fire = false;
        bool dust = false;
        Portal portal = Portal::None;
        bool scaffolding = false;
        bool hangingScaffolding = false;
        bool fireConnKnown = false;
        uint8_t fireConn = 0;
        bool kelp = false;
        bool flammable = false;
        bool grass = false;
        bool grassPlant = false;
        PlantPlacement plant = PlantPlacement::None;
        FoliageTintKind foliage = FoliageTintKind::Other;
    };
    struct CellLight {
        float block = 0;
        float sky = 15;
    };

    struct TintKey {
        const void* app;
        int tile;
        size_t texHash;
        int biome;
        bool operator==(const TintKey& o) const {
            return app == o.app && tile == o.tile && texHash == o.texHash && biome == o.biome;
        }
    };
    struct TintKeyHash {
        size_t operator()(const TintKey& k) const {
            size_t h = std::hash<const void*>()(k.app);
            h = h * 1000003u ^ static_cast<size_t>(k.tile);
            h = h * 1000003u ^ k.texHash;
            h = h * 1000003u ^ static_cast<size_t>(k.biome);
            return h;
        }
    };

    static constexpr uint8_t kFluidKind = 0x30, kPureFluid = 0x80;
    constexpr int FluidKind(uint8_t fluid) {
        return (fluid & kFluidKind) >> 4;
    }

    struct BlockCache {
        std::vector<uint16_t> cells;
        std::vector<uint8_t> solid;
        std::vector<uint8_t> biome;
        std::vector<uint8_t> grassBiomes;
        std::vector<uint16_t> liquid;
        // The kind and the depth of the liquid in a cell, and whether it holds nothing else. Empty without
        // liquids.
        std::vector<uint8_t> fluid;
        bool liquidLayer = false;
        bool bubbleColumns = false;
        bool legacyJava = false;
        bool cullInnerLeaves = false;
        int yBase = 0, yRows = 0;
        int grassBiomeBaseY = 0;

        PERLIN_HOT size_t Idx(int x, int y, int z) const {
            return (static_cast<size_t>(y - yBase) * 18 + static_cast<size_t>(z + 1)) * 18 +
                   static_cast<size_t>(x + 1);
        }
        static size_t BiomeColumn(int x, int z) {
            return (z + kBiomeBlendRadius) * kBiomeWidth + x + kBiomeBlendRadius;
        }
        size_t GrassBiomeIndex(int x, int y, int z) const {
            const size_t row = static_cast<size_t>((y - grassBiomeBaseY) / kGrassBiomeStep);
            return (row * kGrassBiomeWidth + (z - kGrassBiomeMin) / kGrassBiomeStep) * kGrassBiomeWidth +
                   (x - kGrassBiomeMin) / kGrassBiomeStep;
        }
        PERLIN_HOT bool InRange(int x, int y, int z) const {
            // One unsigned compare per axis: -1..16 across, yBase..yBase+yRows-1 up.
            return static_cast<unsigned>(x + 1) < 18u && static_cast<unsigned>(z + 1) < 18u &&
                   static_cast<unsigned>(y - yBase) < static_cast<unsigned>(yRows);
        }
        // Whether all 16 blocks of a row, and all blocks around them, are full cubes.
        bool Buried(int y, int z) const {
            if (y <= yBase || y >= yBase + yRows - 1)
                return false;
            constexpr uint64_t kSolid = 0x0101010101010101ull;
            const uint8_t* row = &solid[Idx(0, y, z)];
            uint64_t all = kSolid;
            for (const int offset : {0, -1, 1, -18, 18, -18 * 18, 18 * 18}) {
                uint64_t half[2];
                std::memcpy(half, row + offset, sizeof(half));
                all &= half[0] & half[1];
            }
            return all == kSolid;
        }
        // Whether a row holds nothing but liquid that has the same liquid on every side.
        bool Submerged(int y, int z) const {
            if (fluid.empty() || y <= yBase || y >= yBase + yRows - 1)
                return false;
            const uint8_t* row = &fluid[Idx(0, y, z)];
            if (!(row[0] & kPureFluid))
                return false;
            constexpr uint64_t kEvery = 0x0101010101010101ull;
            const auto differs = [&](ptrdiff_t offset, uint8_t mask) {
                uint64_t half[2];
                std::memcpy(half, row + offset, sizeof(half));
                const uint64_t same = kEvery * (row[0] & mask);
                return (((half[0] ^ same) | (half[1] ^ same)) & (kEvery * mask)) != 0;
            };
            if (differs(0, kPureFluid | kFluidKind))
                return false;
            for (const ptrdiff_t offset : {-1, 1, -18, 18, -18 * 18, 18 * 18})
                if (differs(offset, kFluidKind))
                    return false;
            return true;
        }
        using Snapshot = std::array<std::optional<Chunk>, 9>;
        void FillRaw(const Snapshot& snapshot, int yLo, int yHi, bool blendGrass);
        void KeepOnly(const MeshArea& area, ChunkPos pos);
        void Classify(BlockLibrary* library);
        static bool ComputeSolid(BlockLibrary* library, uint16_t id);
        PERLIN_HOT uint16_t Get(int x, int y, int z) const {
            return InRange(x, y, z) ? cells[Idx(x, y, z)] : static_cast<uint16_t>(0);
        }
        PERLIN_HOT uint16_t Liquid(int x, int y, int z) const {
            return InRange(x, y, z) ? liquid[Idx(x, y, z)] : static_cast<uint16_t>(0);
        }
        PERLIN_HOT uint8_t Occ(int x, int y, int z) const {
            return InRange(x, y, z) ? solid[Idx(x, y, z)] : static_cast<uint8_t>(0);
        }
        PERLIN_HOT uint8_t Fluid(int x, int y, int z) const {
            return InRange(x, y, z) ? fluid[Idx(x, y, z)] : static_cast<uint8_t>(0);
        }
        mutable std::vector<uint8_t> aoCell;
        PERLIN_HOT const uint8_t* BiomeCell(int x, int y, int z) const {
            return &biome[static_cast<size_t>(y - yBase) * kBiomeWidth * kBiomeWidth + BiomeColumn(x, z)];
        }
        PERLIN_HOT uint8_t Biome(int x, int y, int z) const {
            return *BiomeCell(x, y, z);
        }
    };

    struct PackedLight {
        int block, sky;
    };

    struct CornerShade {
        float ao, block, sky;
    };

    float VerticalFaceShade(TerrainLighting lighting, bool up);
    bool TexHas(const std::string& tex, const char* sub);
    bool IsWaterTex(const std::string& t);
    const GeomInfo& GeomFor(uint16_t id);
    int PickTile(const std::vector<int>& variants, int fallback, uint32_t h);
    const BlockAppearance* LookupApp(BlockLibrary* library, uint16_t id);
    int BambooKind(uint16_t id);
    uint16_t ResolveDoor(uint16_t self, uint16_t other, bool selfUpper);
    uint16_t ResolveWall(uint16_t id, BlockRegistry& palette);
    // The mesh has a part of these blocks, and the block entities draw the rest: the arm of a piston and
    // the stars of an End portal.
    inline constexpr int kMeshedSpecial = 6;
    int SpecialKind(uint16_t id);
    bool IsDoorId(uint16_t id);
    const ModelEntry* ModelFor(BlockLibrary* library, uint16_t id);
    int LiquidKind(BlockLibrary* library, uint16_t id);
    bool IsLiquidId(BlockLibrary* library, uint16_t id);
    bool IsTranslucentId(BlockLibrary* library, uint16_t id);
    uint16_t ColumnWater(const BlockCache& cache, BlockLibrary* library, int x, int y, int z);
    bool IsLeafBlock(uint16_t id);
    void FaceAxes(const int* normal, int& axis1, int& axis2);
    void FirstCornerOffset(const int* normal, int (&first)[3]);
    extern thread_local bool tFullbright;
    extern std::atomic<uint32_t> gMemoGlobal;
    void ResetBlockMemo(BlockLibrary* library);
    float AoShadeUncached(const BlockCache& cache, BlockLibrary* library, size_t cell);
    PERLIN_HOT static float AoShade(const BlockCache& cache, BlockLibrary* library, int x, int y, int z) {
        if (!cache.InRange(x, y, z))
            return 1.0f;
        const size_t cell = cache.Idx(x, y, z);
        uint8_t& known = cache.aoCell[cell];
        if (known == 0xFF)
            known = AoShadeUncached(cache, library, cell) == 1.0f ? 0 : 1;
        return known ? 0.2f : 1.0f;
    }

    inline float MaterialOcclusion(float ao, const BlockAppearance* app, TerrainLighting lighting,
                                   float materialExponent = -1.0f) {
        if (!UsesBedrockStyle(lighting) || UsesJavaLighting(lighting))
            return ao;
        const float exponent = materialExponent >= 0.0f ? materialExponent
                               : app                    ? app->ambientOcclusionExponent
                                                        : 1.0f;
        if (exponent == 0.0f)
            return 1.0f;
        return exponent == 1.0f || ao == 1.0f ? ao : std::pow(ao, exponent);
    }

    class BlockMesher {
    public:
        BlockMesher(Tessellator& tess, const BlockCache& cache, BlockLibrary* library, BiomeTints* tints,
                    const ChunkLighting::Result& lighting, ChunkPos pos, const LightRegistry& registry,
                    TerrainLighting terrainLighting);

        bool SameGlass(uint16_t id, uint16_t neighbour, int baseTile) const;
        void MeshCell(int x, int y, int z, int pass);

        void SetColors(const BlockRemapTable::Colors& chosen) {
            colors = &chosen;
        }

    private:
        // What the tint lookup needs to know about a texture name, worked out once per name.
        struct TexFacts {
            bool known = false;
            bool redstone = false, bamboo = false, grass = false;
            size_t hash = 0;
        };
        struct TileFacts : TexFacts {
            std::string path;
        };
        struct TileTint {
            int tile = 0, biome = -1;
            size_t texHash = 0;
            std::array<float, 4> tint{};
        };
        // What this mesh needs to know about a block, looked up once.
        struct KnownBlock {
            uint16_t id = 0;
            bool ready = false;
            bool door = false;
            bool cullLeaves = false;
            bool HidesLeafFace(uint16_t neighbour) const {
                return cullLeaves && (neighbour == id || IsLeafBlock(neighbour));
            }
            const GeomInfo* geometry = nullptr;
            const BlockAppearance* app = nullptr;
            const ModelEntry* model = nullptr;
            int8_t liquid = -1;
            int8_t translucent = -1;
            std::array<const TexFacts*, 3> facts{}; // top, side, bottom
            std::array<TileTint, 4> tints{};        // by tile
        };
        KnownBlock& Known(uint16_t id);
        struct BlockCtx {
            int x, y, z, pass;
            uint16_t id;
            KnownBlock* block;
            const BlockAppearance* app;
            const ModelEntry* modelEntry;
            float bx, by, bz;
            const std::string* biomeName;
            const GeomInfo* gi;
            uint32_t bhash;
            int blockUniform = -1;
            int blockCentre = 0;
            std::optional<std::array<float, 4>> grassTint{};
            std::array<TileTint, 2> blends{};

            std::optional<int> TextureTurns(int face) const {
                if (!app || !(app->isotropicFaces & (1u << face)))
                    return std::nullopt;
                // Reserve the low bits for tile variants and use a separate pair for each face.
                return static_cast<int>((bhash >> (12 + 2 * face)) & 3u);
            }
        };

        std::array<int, 2> Sample(int lx, int ly, int lz) const;
        PackedLight LightAt(const int p[3]) const;
        void ShadeFace(const int center[3], const int normal[3], int axis1, int axis2, const int first[3],
                       float shadeCenter, PackedLight lightCenter, CornerShade out[2][2]) const;
        void ShadeFaceInside(const int center[3], const int normal[3], int axis1, int axis2,
                             const int first[3], float shadeCenter, CornerShade out[2][2]) const;
        CellLight OwnLight(int lx, int ly, int lz, uint16_t cellId) const;
        std::array<float, 4> BiomeTintForRaw(const BlockCtx& blk, const std::string& biomeName,
                                             const std::string& tex, int tile, bool isTop);
        const std::array<float, 4>& TintIn(int biome, const BlockCtx& blk, const std::string& tex, int tile,
                                           bool isTop, size_t texHash);
        static void Learn(const std::string& tex, TexFacts& facts);
        const TexFacts& ModelTextureFacts(const std::vector<std::string>& textures, uint16_t index);
        const TexFacts& NameFacts(const std::string& tex);
        const TileFacts& FactsOfTile(int tile);
        bool GrassTinted(const BlockCtx& blk, const TexFacts& facts, int tile);
        bool OneBiomeInRow(int y);
        // tex belongs to the block's appearance.
        std::array<float, 4> BiomeTintFor(BlockCtx& blk, const std::string& tex, int tile, bool isTop);
        std::array<float, 4> BiomeTintFor(BlockCtx& blk, const std::string& tex, int tile, bool isTop,
                                          const TexFacts& facts);
        // Without the colours of plugins.
        std::array<float, 4> NaturalTintFor(BlockCtx& blk, const std::string& tex, int tile, bool isTop,
                                            const TexFacts& facts);
        const BlockRemapTable::Colors* colors = nullptr;
        std::array<float, 3> GrassAnchorTint(int x, int y, int z);
        std::array<float, 4> BlendGrassTint(int x, int y, int z);
        std::array<float, 4> SumGrassTint(int gx, int gy, int gz, int dx, int dy, int dz);
        // Whether the grass around this height depends on nothing but the height.
        bool LevelGrass(int gy);
        void EmitStairLike(BlockCtx& blk);
        class ModelEmitter;
        class CubeEmitter;
        void EmitModel(BlockCtx& blk);
        void EmitChorusPlant(BlockCtx& blk);
        void EmitFlat(BlockCtx& blk);
        void EmitDust(BlockCtx& blk);
        void EmitWall(BlockCtx& blk);
        void EmitFire(BlockCtx& blk);
        void EmitCross(BlockCtx& blk);
        void EmitScaffolding(BlockCtx& blk);
        void EmitPortal(BlockCtx& blk);
        void EmitCubeOrLiquid(BlockCtx& blk);

        Tessellator& tess;
        const BlockCache& cache;
        BlockLibrary* library;
        BiomeTints* tints;
        const ChunkLighting::Result& lighting;
        ChunkPos pos;
        const LightRegistry& registry;
        const TerrainLighting terrainLighting;
        const bool textured;
        const bool haveTints;
        const int baseX;
        const int baseZ;
        using BetaColors = std::array<std::optional<std::array<float, 4>>, 512>;
        std::unique_ptr<BetaColors> betaColors;
        std::vector<std::string> biomeNames;
        std::array<int8_t, 256> grassVaries{};
        std::array<std::optional<std::array<float, 4>>, kBiomeWidth * kBiomeWidth> swampGrass;
        std::vector<std::optional<std::array<float, 3>>> grassAnchorTints;
        std::unordered_map<TintKey, std::array<float, 4>, TintKeyHash> tintMemo;
        std::unordered_set<uint16_t> askedFor;
        std::vector<TexFacts> modelTexFacts;
        // By the address of the name in the block's appearance.
        std::unordered_map<const std::string*, TexFacts> nameFacts;
        std::unordered_map<int, TileFacts> tileFacts;
        std::vector<int8_t> oneBiomeRows;
        std::array<KnownBlock, 64> knownBlocks;
        // By height: every offset of a block from its snapped point, see GrassBlendSamples.
        static constexpr int kGrassReach = kGrassBiomeStep - 1;
        static constexpr int kGrassOffsets = 2 * kGrassReach + 1;
        using GrassOffsets =
            std::array<std::optional<std::array<float, 4>>, kGrassOffsets * kGrassOffsets * kGrassOffsets>;
        struct GrassLevel {
            int8_t even = -1;
            std::unique_ptr<GrassOffsets> tints;
        };
        std::vector<GrassLevel> grassLevels;
    };

#undef PERLIN_HOT

}
