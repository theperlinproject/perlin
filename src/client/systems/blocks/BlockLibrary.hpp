#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <initializer_list>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "client/systems/blocks/BlockGeometry.hpp"
#include "client/systems/blocks/RayMaterials.hpp"
#include "client/systems/blocks/BlockTextureReadCache.hpp"
#include "client/systems/blocks/BlockModels.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/TextureAnimation.hpp"

namespace perlin {

    struct BlockAppearance {
        int top = 0;
        int side = 0;
        int bottom = 0;
        std::vector<int> varTop, varSide, varBottom;
        int sideTile[4] = {0, 0, 0, 0};
        float overlayFrac = 0;
        float ambientOcclusionExponent = 1.0f;
        int overlayTile = 0;
        float tintR = 1, tintG = 1, tintB = 1;
        bool tintTop = false;
        bool tintSide = false;
        bool tintBottom = false;
        // Faces that permit quarter turns, in model order (down, up, north, south, west, east).
        uint8_t isotropicFaces = 0;
        std::string carriedTex;
        bool useCarriedColor = false;
        bool hasCarriedRGB = false;
        float carriedR = 1, carriedG = 1, carriedB = 1;
        enum class Shape { Cube, Cross, Flat, Wall };
        Shape shape = Shape::Cube;
        bool cutout = false;
        std::string texTop, texSide, texBottom;
        // The faces of a block shown as a cube in the hand: down, up, north, south, west, east.
        std::array<int, 6> carriedFaces{};
    };

    class AppearanceBuilder;
    class TextureResolver;
    class TexturePack;
    class ServerPacks;

    class BlockLibrary {
        friend struct MesherTestAccess;
        friend class AppearanceBuilder;
        friend class TextureResolver;

    public:
        BlockLibrary();
        BlockLibrary(TexturePack& pack, ServerPacks& serverPacks);
        uint64_t CacheIdentity() const {
            return cacheIdentity.load(std::memory_order_relaxed);
        }
        static int TilePx() {
            return tilePxValue;
        }
        static void SetLiveTilePx(int px) {
            tilePxValue = px;
        }
        int OwnTilePx() const {
            return tilePx;
        }
        static constexpr int kAtlasTiles = 128;
        static int MaxTiles() {
            return maxTilesValue;
        }
        static void SetMaxTiles(int tiles) {
            maxTilesValue = std::clamp(tiles, 256, kAtlasTiles * kAtlasTiles);
        }

        void SetTexturePack(bool active, int vanillaTilePx = 32);
        bool EnsureLoaded(const std::string& perlinPackDir, const std::string& vanillaRpRoot);
        void Reset();
        bool Ready() const {
            return ready;
        }
        void SetFancy(bool value) {
            fancy = value;
        }
        bool Complete() const {
            return complete;
        }

        bool ApplyCustom(const std::string& vanillaRpRoot, double budgetMs = 0);
        // Reads the lists of all server packs on a thread of its own, which takes up to a second on a phone.
        // ApplyCustom does not wait for a disk once this is true.
        bool PrepareCustom(const std::string& vanillaRpRoot);
        static int CustomBuildDone() {
            return customBuildDone.load(std::memory_order_relaxed);
        }
        static int CustomBuildTotal() {
            return customBuildTotal.load(std::memory_order_relaxed);
        }

        enum TechnicalBits { kBarrier = 1, kLightBlock = 2, kStructureVoid = 4 };
        void SetTechnicalVisible(int mask) const;
        int TechnicalVisible() const {
            return technicalMask.load(std::memory_order_relaxed);
        }
        const BlockAppearance& Look(int32_t localId) const;
        const BlockAppearance* LookByName(const std::string& name) const;
        std::string RuntimeBlockName(int32_t runtimeId) const;
        bool TilePixels(int tile, std::vector<uint8_t>& rgba) const;
        const BlockModels& Models() const {
            return models;
        }
        int GlassMode() const {
            return glassMode.load(std::memory_order_relaxed);
        }
        void SetGlassMode(int mode) {
            glassMode.store(mode, std::memory_order_relaxed);
        }
        bool NeedsGlassRebuild(int) const {
            return false;
        }
        int BetterGrass() const {
            return betterGrass.load(std::memory_order_relaxed);
        }
        void SetBetterGrass(int mode) {
            betterGrass.store(mode, std::memory_order_relaxed);
        }
        bool IsGlassBase(int tile) const {
            return glassTiles.find(tile) != glassTiles.end();
        }
        int GlassTile(int baseTile, int mode, int mask) const;
        static float GlassInset() {
            return 1.0f / 16.0f + 0.5f / static_cast<float>(tilePxValue);
        }
        BlockGeometry& Geometry() const {
            return geometry;
        }

        const std::vector<uint8_t>& AtlasPixels() const {
            return atlas;
        }
        const raymaterials::Atlas& RayMaterials() const {
            return rayMaterials;
        }
        int TilesLoaded() const {
            return nextTile;
        }
        static void TileUV(int tile, float& u0, float& v0, float& u1, float& v1);

        struct TileAlpha {
            bool holes = false;
            bool translucent = false;
            bool centerHollow = false;
            float saturation = 0;
            float frame = 0;
            float holeFrac = 0;
        };
        TileAlpha AlphaOf(int tile) const;
        float SaturationOf(int tile) const;
        std::string TilePathOf(int tile) const;
        // Both maps grow until Reset, which also changes CacheIdentity.
        size_t TileFlagSources() const {
            return tileByPng.size() + tileByFlipbook.size();
        }
        std::vector<uint8_t> FoliageFlags() const;
        static constexpr auto kAnimationTick = std::chrono::milliseconds(50);
        // Tiles that are not shown keep their frame, and catch up when they are.
        void PollAnimation(uint64_t tick, const std::function<void(int tile, const uint8_t* rgba)>& emit,
                           const std::function<bool(int tile)>& shown = {});
        // The pixels at the last polled tick, also of a tile that is not shown.
        bool CurrentPixels(int tile, std::vector<uint8_t>& rgba) const;

    private:
        TexturePack& texturePack;
        ServerPacks& serverPacks;
        inline static std::atomic<uint64_t> nextCacheIdentity{1};
        mutable std::atomic<uint64_t> cacheIdentity{
            nextCacheIdentity.fetch_add(1, std::memory_order_relaxed)};
        void InvalidateCacheIdentity() const {
            cacheIdentity.store(nextCacheIdentity.fetch_add(1, std::memory_order_relaxed),
                                std::memory_order_relaxed);
        }
        static inline std::atomic<int> customBuildDone{0};
        static inline std::atomic<int> customBuildTotal{0};

    public:
        int FetchTile(const std::string& pngRelPath, const std::string& vanillaRpRoot);
        int FetchOrSynth(const std::string& pngRelPath, const std::string& vanillaRpRoot,
                         const std::string& label, const std::unordered_map<std::string, std::string>& stems);
        int SynthTile(const std::string& label);
        bool fetchingGeometry = false;

        BlockModels models;
        mutable BlockGeometry geometry;
        bool modelsTried = false;
        bool geometryTried = false;
        bool ready = false;
        bool fancy = true;
        bool complete = false;
        int fetchFails = 0;
        int lastFileMisses = -1;
        int stallStreak = 0;
        int nextTile = 1;
        std::vector<int> synthTiles;
        std::unordered_map<std::string, BlockAppearance> appearances;
        std::vector<uint8_t> atlas;
        std::unordered_map<std::string, int> tileByPng;
        std::unordered_map<std::string, int> tileByFlipbook;
        std::vector<TileAlpha> alphaByTile;
        std::atomic<uint64_t> alphaVersion{1};
        void SetAlpha(int tile, const TileAlpha& alpha);
        void ClearAlpha();
        void EraseAlpha(int tile);
        std::vector<uint8_t> alphaPresent;
        std::unordered_set<int> overlayMaskTiles;
        std::unordered_map<int, std::string> pathByTile;
        struct Flipbook {
            std::string atlasTile, path;
            std::vector<int> order;
            int ticksPerFrame = 1;
            bool blendFrames = true;
        };
        static Flipbook ParseFlipbook(const json::View& definition);
        int FetchCustomAnimation(const std::string& atlasTile, const std::string& path,
                                 const std::string& root);
        int FetchTile(const std::string& pngRelPath, const std::string& vanillaRpRoot,
                      const Flipbook* flipbook);
        raymaterials::Atlas rayMaterials;
        int StoreTile(const std::string& path, const Texture& source, const Flipbook* flipbook,
                      const raymaterials::Maps* maps = nullptr, bool opaque = false);
        bool VanillaIsOpaque(const std::vector<std::string>& candidates, const std::string& vanillaRpRoot);
        struct AnimSrc {
            std::vector<uint8_t> pixels;
            int framePx = 0;
            std::vector<uint8_t> unscaledFrame;
            std::vector<int> order;
            int ticksPerFrame = 4;
            bool blendFrames = false;
            uint64_t lastSample = 0;
            // Set for a Java pack's own timing, which replaces the three fields above it.
            std::shared_ptr<const TextureAnimation> java;
            TextureAnimation::Sample At(uint64_t tick) const;
            bool Draw(const TextureAnimation::Sample& sample, uint8_t* frame) const;
        };
        uint64_t animationTick = 0;
        std::unordered_map<int, AnimSrc> animByTile;
        int NewTile();
        bool EnsureNameTables(const std::string& vanillaRpRoot);
        void LoadBlockModels(const std::string& perlinPackDir, TextureResolver& textures);
        void ScanBlockGeometry(const std::string& perlinPackDir, const std::string& vanillaRpRoot);
        bool SplitOverlayTile(BlockAppearance& app);
        bool ApplyJavaGrassSide(BlockAppearance& app, const std::string& root, const std::string& path);
        void AverageCarriedColours(TextureResolver& textures);
        void TintWaterAppearances(const std::string& vanillaRpRoot);
        void BuildGlassVariants();
        bool glassBuilt = false;
        bool glassLean = false;
        int glassBuiltMode = 0;
        std::atomic<int> glassMode{0};
        mutable std::atomic<int> technicalMask{0};
        std::atomic<int> betterGrass{0};
        std::unordered_map<int, std::vector<int>> glassTiles;
        inline static int tilePxValue = 16;
        int tilePx = 16;
        inline static int maxTilesValue = 2048;
        std::atomic<bool> atlasFullLogged{false};
        std::unordered_map<uint64_t, int> tileByHash;
        std::unordered_map<std::string, std::array<float, 3>> baseTints;
        mutable std::unordered_map<int32_t, bool> unknownLogged;
        mutable std::vector<const BlockAppearance*> localLook;
        mutable std::mutex lookMutex;
        int ResolveCustomFace(const CustomBlockDef& def, const std::map<std::string, std::string>& faceTex,
                              std::initializer_list<const char*> faces, std::string& pathOut,
                              const std::string& vanillaRpRoot);
        const BlockAppearance* FindVanillaBaseFor(const std::string& blockName) const;
        void StoreAppearance(const std::string& blockName, BlockAppearance appearance);
        void StoreCustomAppearance(const std::string& blockName, BlockAppearance appearance);
        void AddCustomAppearance(const CustomBlockDef& def, const std::string& vanillaRpRoot);
        BlockTextureReadCache serverTextureReads;
        BlockTextureDirectoryIndex serverTextureIndex;
        std::vector<std::string> texturePackDirs;
        uint32_t texturePackGeneration = 0;
        bool texturePackDirsValid = false;
        BlockTextureReadCache localTextureReads;
        struct CustomContext {
            std::string key;
            std::unordered_map<std::string, std::string> pathByKey, vanillaPathByKey, stems;
            std::unordered_map<std::string, std::map<std::string, std::string>> legacyFaces;
            std::unordered_map<std::string, Flipbook> flipbooks;
        } customCtx;
        // Everything the blocks of a server need from its packs.
        struct CustomSources {
            CustomContext context;
            std::vector<std::string> dirs;
            uint32_t generation = 0;
            std::vector<std::pair<std::string, BlockGeometry::Models>> models;
            BlockTextureDirectoryIndex index;
            BlockTextureReadCache textures;
        };
        struct CustomRequest {
            std::string vanillaRpRoot, key;
            std::vector<std::string> dirs, textures;
            uint32_t generation = 0;
            bool fancy = false;
        };
        static CustomSources ReadCustomSources(const CustomRequest& request);
        CustomRequest RequestCustom(const std::string& vanillaRpRoot) const;
        void UseCustomSources(CustomSources sources);
        std::future<CustomSources> customSourcesJob;
        mutable std::shared_mutex alphaMutex;
    };

}
