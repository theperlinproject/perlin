#pragma once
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
#include "world/level/block/BlockPalette.hpp"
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
        bool fence = false;
        bool fenceArm[4] = {false, false, false, false};
        bool wall = false;
        int wallArm[4] = {0, 0, 0, 0};
        bool wallPost = false;
        int cakeBites = -1;
        int vineBits = -1; // vine_direction_bits: 1 south, 2 west, 4 north, 8 east
        bool fire = false;
        bool endPortal = false;
        bool fireConnKnown = false;
        uint8_t fireConn = 0;
        bool kelp = false;
        bool flammable = false;
        bool grass = false;
        bool grassPlant = false;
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

    struct BlockCache {
        std::vector<uint16_t> cells;
        std::vector<uint8_t> solid;
        std::vector<uint8_t> biome;
        std::vector<uint8_t> grassBiomes;
        std::vector<uint16_t> liquid;
        bool anyLiquid = false;
        bool legacyJava = false;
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
        void FillRaw(Level& level, const ChunkPos& pos, int yLo, int yHi, bool blendGrass);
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
        mutable std::vector<uint8_t> aoCell;
        PERLIN_HOT uint8_t Biome(int x, int y, int z) const {
            return biome[static_cast<size_t>(y - yBase) * kBiomeWidth * kBiomeWidth + BiomeColumn(x, z)];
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
    extern std::atomic<bool> gCullInnerLeaves;
    extern thread_local bool tFullbright;
    extern std::atomic<uint32_t> gMemoGlobal;
    void ResetBlockMemo(BlockLibrary* library);
    float AoShadeUncached(const BlockCache& cache, BlockLibrary* library, int x, int y, int z);
    PERLIN_HOT static float AoShade(const BlockCache& cache, BlockLibrary* library, int x, int y, int z) {
        if (!cache.InRange(x, y, z))
            return 1.0f;
        uint8_t& known = cache.aoCell[cache.Idx(x, y, z)];
        if (known == 0xFF)
            known = AoShadeUncached(cache, library, x, y, z) == 1.0f ? 0 : 1;
        return known ? 0.2f : 1.0f;
    }

    class BlockMesher {
    public:
        BlockMesher(Tessellator& tess, const BlockCache& cache, BlockLibrary* library, BiomeTints* tints,
                    const ChunkLighting::Result& lighting, ChunkPos pos, const LightRegistry& registry,
                    TerrainLighting terrainLighting);

        bool SameGlass(uint16_t id, uint16_t neighbour, int baseTile) const;
        void MeshCell(int x, int y, int z, int pass);

    private:
        struct BlockCtx {
            int x, y, z, pass;
            uint16_t id;
            const BlockAppearance* app;
            const ModelEntry* modelEntry;
            CellLight cellLight;
            float bx, by, bz;
            const std::string* biomeName;
            const GeomInfo* gi;
            uint32_t bhash;
            int blockUniform = -1;
            int blockCentre = 0;
            std::optional<std::array<float, 4>> grassTint{};
        };

        std::array<int, 2> Sample(int lx, int ly, int lz) const;
        PackedLight LightAt(const int p[3]) const;
        CornerShade ShadeCorner(const int center[3], const int normal[3], int axis1, int axis2, int d1,
                                int d2, const int first[3], float shadeCenter, PackedLight lightCenter) const;
        void ShadeFace(const int center[3], const int normal[3], int axis1, int axis2, const int first[3],
                       float shadeCenter, PackedLight lightCenter, CornerShade out[2][2]) const;
        void ShadeFaceInside(const int center[3], const int normal[3], int axis1, int axis2,
                             const int first[3], float shadeCenter, PackedLight lightCenter,
                             CornerShade out[2][2]) const;
        CellLight OwnLight(int lx, int ly, int lz, uint16_t cellId) const;
        std::array<float, 4> BiomeTintForRaw(const BlockCtx& blk, const std::string& biomeName,
                                             const std::string& tex, int tile, bool isTop);
        // What the tint lookup needs to know about a texture name, worked out once per name.
        struct TexFacts {
            bool known = false;
            bool redstone = false, bamboo = false;
            size_t hash = 0;
        };
        static void Learn(const std::string& tex, TexFacts& facts);
        const TexFacts& ModelTextureFacts(const std::vector<std::string>& textures, uint16_t index);
        std::array<float, 4> BiomeTintFor(BlockCtx& blk, const std::string& tex, int tile, bool isTop,
                                          const TexFacts* facts = nullptr);
        std::array<float, 3> GrassAnchorTint(int x, int y, int z);
        std::array<float, 4> BlendGrassTint(int x, int y, int z);
        void EmitStairLike(BlockCtx& blk);
        class ModelEmitter;
        class CubeEmitter;
        void EmitModel(BlockCtx& blk);
        void EmitFlat(BlockCtx& blk);
        void EmitWall(BlockCtx& blk);
        void EmitFire(BlockCtx& blk);
        void EmitCross(BlockCtx& blk);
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
        std::vector<std::string> biomeNames;
        std::array<int8_t, 256> grassVaries{};
        std::array<std::optional<std::array<float, 4>>, kBiomeWidth * kBiomeWidth> swampGrass;
        std::vector<std::optional<std::array<float, 3>>> grassAnchorTints;
        std::unordered_map<TintKey, std::array<float, 4>, TintKeyHash> tintMemo;
        std::unordered_map<TintKey, std::array<float, 4>, TintKeyHash> blendMemo;
        std::unordered_set<uint16_t> askedFor;
        std::vector<TexFacts> modelTexFacts;
    };

#undef PERLIN_HOT

}
