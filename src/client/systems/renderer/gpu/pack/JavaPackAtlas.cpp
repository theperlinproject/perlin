#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/renderer/gpu/PackConvert.hpp"
#include "client/systems/javashaders/BlockStates.hpp"
#include "client/systems/javashaders/Biomes.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace perlin::gpu {
    namespace {
        const char* Alias(const std::string& n) {
            static const std::pair<const char*, const char*> table[] = {
                {"flowing_water", "water"},
                {"flowing_lava", "lava"},
                {"tallgrass", "short_grass"},
                {"grass", "grass_block"},
                {"web", "cobweb"},
                {"yellow_flower", "dandelion"},
                {"red_flower", "poppy"},
                {"reeds", "sugar_cane"},
                {"deadbush", "dead_bush"},
                {"waterlily", "lily_pad"},
                {"snow_layer", "snow"},
                {"lit_furnace", "furnace"},
                {"lit_redstone_lamp", "redstone_lamp"},
                {"lit_redstone_ore", "redstone_ore"},
                {"portal", "nether_portal"},
                {"sea_lantern", "sea_lantern"},
                {"mob_spawner", "spawner"},
                {"stonebrick", "stone_bricks"},
                {"wooden_slab", "oak_slab"},
                {"double_plant", "tall_grass"},
                {"concretePowder", "white_concrete_powder"},
                {"leaves", "oak_leaves"},
                {"leaves2", "acacia_leaves"},
                {"log", "oak_log"},
                {"log2", "acacia_log"}};
            for (const auto& e : table)
                if (n == e.first)
                    return e.second;
            return nullptr;
        }

        void BoxDown(const uint8_t* src, int sw, int sh, int sstride, uint8_t* dst, int dstride) {
            const int dw = std::max(1, sw / 2), dh = std::max(1, sh / 2);
            for (int y = 0; y < dh; y++)
                for (int x = 0; x < dw; x++) {
                    int sum[4] = {0, 0, 0, 0}, alphaSum = 0;
                    for (int j = 0; j < 2; j++)
                        for (int i = 0; i < 2; i++) {
                            const int sx = std::min(sw - 1, x * 2 + i), sy = std::min(sh - 1, y * 2 + j);
                            const uint8_t* p =
                                src + static_cast<size_t>(sy) * sstride + static_cast<size_t>(sx) * 4;
                            sum[0] += p[0] * p[3];
                            sum[1] += p[1] * p[3];
                            sum[2] += p[2] * p[3];
                            sum[3] += p[3];
                            alphaSum += p[3];
                        }
                    uint8_t* d = dst + static_cast<size_t>(y) * dstride + static_cast<size_t>(x) * 4;
                    if (alphaSum > 0) {
                        d[0] = static_cast<uint8_t>(sum[0] / alphaSum);
                        d[1] = static_cast<uint8_t>(sum[1] / alphaSum);
                        d[2] = static_cast<uint8_t>(sum[2] / alphaSum);
                    } else {
                        d[0] = d[1] = d[2] = 0;
                    }
                    d[3] = static_cast<uint8_t>(sum[3] / 4);
                }
        }
    }

    void JavaPack::SetDimension(const std::string& folder) {
        if (instance && instance->DimensionToken() != folder)
            instance->SetDimension(folder);
        noSkyLight = folder != "world0";
    }

    void JavaPack::BuildBlockMap() {
        blockMatcher = {};
        entityIdMap.clear();
        itemIdMap.clear();
        paletteMap.assign(65536, -2);
        fluidMap.assign(65536, 0);
        fluidIds[0] = fluidIds[1] = -1;
        if (!instance)
            return;
        blockMatcher.Build(instance->BlockIdLines());
        entityIdMap = jshader::FlatIdMap(instance->EntityIdLines());
        itemIdMap = jshader::FlatIdMap(instance->ItemIdLines());
        jshader::JavaBlock water, lava;
        water.name = "water";
        water.props = {{"level", "0"}};
        lava.name = "lava";
        lava.props = {{"level", "0"}};
        fluidIds[0] = blockMatcher.Match(water);
        fluidIds[1] = blockMatcher.Match(lava);
    }

    int JavaPack::PackBlockId(uint16_t palette) {
        if (paletteMap.empty())
            return -1;
        int16_t& slot = paletteMap[palette];
        if (slot != -2)
            return slot;
        int result = -1;
        if (blockName) {
            const jshader::JavaBlock jb = jshader::ToJavaBlock(blockName(palette));
            result = blockMatcher.Match(jb);
            if (result < 0) {

                if (const char* alias = Alias(jb.name)) {
                    jshader::JavaBlock old = jb;
                    old.name = alias;
                    result = blockMatcher.Match(old);
                }
            }
        }
        slot = static_cast<int16_t>(std::clamp(result, -1, 32000));
        return slot;
    }

    bool JavaPack::IsFluidBlock(uint16_t palette) {

        if (fluidMap.size() < 65536)
            return false;
        uint8_t& slot = fluidMap[palette];
        if (slot == 0) {
            bool fluid = false;
            if (blockName) {
                const std::string n = jshader::ToJavaBlock(blockName(palette)).name;
                fluid = n == "water" || n == "lava";
            }
            slot = fluid ? 2 : 1;
        }
        return slot == 2;
    }

    int JavaPack::PackEntityId(const std::string& bedrockType) {
        if (bedrockType.empty() || entityIdMap.empty())
            return 0;
        auto cached = entityIdCache.find(bedrockType);
        if (cached != entityIdCache.end())
            return cached->second;
        const std::string java = jshader::JavaEntityName(bedrockType);
        auto it = entityIdMap.find(java);

        const int id = it != entityIdMap.end() ? it->second : 0;
        entityIdCache.emplace(bedrockType, id);
        return id;
    }

    int JavaPack::PackItemId(const std::string& bedrockItem) {
        if (bedrockItem.empty() || itemIdMap.empty())
            return 0;
        auto cached = itemIdCache.find(bedrockItem);
        if (cached != itemIdCache.end())
            return cached->second;
        const std::string java = jshader::JavaItemName(bedrockItem);
        auto it = itemIdMap.find(java);
        const int id = it != itemIdMap.end() ? it->second : 0;
        itemIdCache.emplace(bedrockItem, id);
        return id;
    }

    int JavaPack::PackBlockIdByName(const std::string& bedrockName) {
        if (blockMatcher.Empty() || bedrockName.empty())
            return 0;
        const int id = blockMatcher.Match(jshader::ToJavaBlock(bedrockName));
        return id < 0 ? 0 : id;
    }

    void JavaPack::SetAtlas(const uint8_t* rgba, int tilePx, int tiles) {
        if (!rgba || tilePx <= 0 || tiles <= 0)
            return;
        if (atlas) {
            if (gpu.Api() != conduit::api::webgpu)
                gpu.Dev().wait_idle();
            owned.erase(std::remove(owned.begin(), owned.end(), atlas), owned.end());
            gpu.DestroyTexture(atlas);
            atlas = {};
        }
        atlasTilePx = tilePx;
        atlasTiles = tiles;
        const int maxTex = static_cast<int>(gpu.Caps().limits.max_texture2d);
        const int capacity = tiles + std::max(256, tiles / 4);
        gridCols = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(capacity)))));
        gridCols = std::min(gridCols, std::max(1, maxTex / tilePx));
        gridRows = (capacity + gridCols - 1) / gridCols;
        if (gridRows * tilePx > maxTex) {
            gridRows = std::max(1, maxTex / tilePx);
            if (gridRows * gridCols < tiles) {
                std::fprintf(stderr, "[javapack] atlas of %d tiles (%dpx) does not fit a %d texture\n", tiles,
                             tilePx, maxTex);
                atlasTiles = gridRows * gridCols;
            }
        }
        atlasCapacity = gridRows * gridCols;
        const int W = gridCols * tilePx, H = gridRows * tilePx;
        atlasWidth = W;

        int tileLevels = 0;
        while ((tilePx >> (tileLevels + 1)) >= 2 && tileLevels < 4)
            tileLevels++;
        atlasLevels = tileLevels + 1;
        std::vector<std::vector<uint8_t>> levels;
        std::vector<std::pair<int, int>> sizes;
        levels.emplace_back(static_cast<size_t>(W) * H * 4, 0);
        sizes.emplace_back(W, H);
        {
            std::vector<uint8_t>& base = levels[0];
            const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
            for (int t = 0; t < atlasTiles; t++) {
                const int gx = t % gridCols, gy = t / gridCols;
                for (int y = 0; y < tilePx; y++)
                    std::memcpy(
                        &base[(static_cast<size_t>(gy * tilePx + y) * W + static_cast<size_t>(gx) * tilePx) *
                              4],
                        rgba + tileBytes * static_cast<size_t>(t) + static_cast<size_t>(y) * tilePx * 4,
                        static_cast<size_t>(tilePx) * 4);
            }
        }
        for (int l = 1; l <= tileLevels; l++) {
            const int s = tilePx >> l, ps = tilePx >> (l - 1);
            const int lw = gridCols * s, lh = gridRows * s;
            levels.emplace_back(static_cast<size_t>(lw) * lh * 4, 0);
            sizes.emplace_back(lw, lh);
            const std::vector<uint8_t>& prev = levels[static_cast<size_t>(l) - 1];
            const int pw = sizes[static_cast<size_t>(l) - 1].first;
            for (int t = 0; t < atlasTiles; t++) {
                const int gx = t % gridCols, gy = t / gridCols;
                BoxDown(&prev[(static_cast<size_t>(gy * ps) * pw + static_cast<size_t>(gx) * ps) * 4], ps, ps,
                        pw * 4,
                        &levels[static_cast<size_t>(l)]
                               [(static_cast<size_t>(gy * s) * lw + static_cast<size_t>(gx) * s) * 4],
                        lw * 4);
            }
        }
        conduit::texture_desc td;
        td.format = conduit::format::rgba8_unorm;
        td.width = static_cast<uint32_t>(W);
        td.height = static_cast<uint32_t>(H);
        td.mips = static_cast<uint32_t>(levels.size());
        td.name = "pack atlas";
        td.usage = gpu.ScatterUsage();
        atlas = gpu.CreateSampled(td);
        if (!atlas) {
            std::fprintf(stderr, "[javapack] atlas texture creation failed (%dx%d)\n", W, H);
            return;
        }
        for (size_t l = 0; l < levels.size(); l++)
            gpu.WriteTexture(atlas, 0, 0, 0, static_cast<uint32_t>(sizes[l].first),
                             static_cast<uint32_t>(sizes[l].second), levels[l].data(), 0,
                             static_cast<uint32_t>(l));
    }

    bool JavaPack::AppendTiles(const uint8_t* rgba, int tilePx, int first, int tiles) {
        if (!atlas || !rgba || tilePx != atlasTilePx || first != atlasTiles || tiles > atlasCapacity ||
            tiles <= first)
            return false;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        atlasTiles = tiles;
        for (int t = first; t < tiles; t++)
            UpdateTile(t, rgba + tileBytes * static_cast<size_t>(t));
        return true;
    }

    void JavaPack::UpdateTile(int tile, const uint8_t* rgba) {
        if (!atlas || !rgba || tile < 0 || tile >= atlasTiles)
            return;
        const int gx = tile % gridCols, gy = tile / gridCols;
        std::vector<uint8_t> cur(rgba, rgba + static_cast<size_t>(atlasTilePx) * atlasTilePx * 4), next;
        int s = atlasTilePx;
        for (int l = 0; l < atlasLevels; l++) {
            // Animated tiles of one tick share a compute dispatch per mip (copies when unsupported).
            gpu.ScatterTexture(atlas, 0, static_cast<uint32_t>(gx * s), static_cast<uint32_t>(gy * s),
                               static_cast<uint32_t>(s), static_cast<uint32_t>(s), cur.data(), 0,
                               static_cast<uint32_t>(l));
            if (l + 1 >= atlasLevels)
                break;
            next.assign(static_cast<size_t>(s / 2) * (s / 2) * 4, 0);
            BoxDown(cur.data(), s, s, s * 4, next.data(), (s / 2) * 4);
            cur.swap(next);
            s /= 2;
        }
    }

    void JavaPack::Convert(const Tessellator& tess, std::vector<uint8_t>& out) {
        PackConvertContext context;
        context.atlasTilePx = atlasTilePx;
        context.gridCols = gridCols;
        context.gridRows = gridRows;
        context.separateAo = config.separateAo;
        context.noSkyLight = noSkyLight;
        static const bool dropIds = std::getenv("JSHADER_NOIDS") != nullptr;
        context.dropBlockIds = dropIds;
        for (size_t i = 0; i < fluidTiles.size(); i++)
            context.fluidTiles[i] = fluidTiles[i].load();
        context.fluidIds = {fluidIds[0], fluidIds[1]};
        context.packBlockId = [this](uint16_t block) {
            return PackBlockId(block);
        };
        context.isFluid = [this](uint16_t block) {
            return IsFluidBlock(block);
        };
        context.blockEmission = blockEmission;
        static const bool waterDebug = std::getenv("JSHADER_WATERDBG") != nullptr;
        if (waterDebug)
            context.traceTranslucent = [this](uint16_t block, int packId, uint32_t rgba) {
                static int shown = 0;
                if (shown++ < 6)
                    std::fprintf(stderr,
                                 "[jshader] translucent quad block=%u name='%s' packId=%d rgba=%08x\n", block,
                                 blockName ? blockName(block).c_str() : "?", packId, rgba);
            };
        ConvertQuads(tess.Vertices(), tess.Quads(), context, out);
    }

}
