#include "client/systems/blocks/BlockTextureResample.hpp"
#include "client/systems/blocks/TextureSources.hpp"
#include "client/systems/blocks/RayTextureSet.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/resources/AnimationFrame.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include <cstring>
#include <map>
#include <unordered_set>
#include <algorithm>
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TexturePack.hpp"

#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <string_view>
#include "util/Json.hpp"
#include "util/Paths.hpp"
#include "util/ThreadPool.hpp"
#include <unordered_map>
#include "util/FileIo.hpp"
#include "util/Log.hpp"

namespace perlin {
    using namespace block_textures;
    BlockLibrary::BlockLibrary() : BlockLibrary(TexturePack::Instance(), ServerPacks::Instance()) {}

    BlockLibrary::BlockLibrary(TexturePack& pack, ServerPacks& serverResources)
        : texturePack(pack), serverPacks(serverResources) {}

    int BlockLibrary::NewTile() {
        const int t = nextTile++;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        const size_t bytes = static_cast<size_t>(nextTile) * tileBytes;
        // More than the vanilla blocks need. What is not used yet is never written.
        constexpr int kRoom = 2048;
        if (bytes > atlas.capacity())
            atlas.reserve(static_cast<size_t>(nextTile + kRoom - 1) / kRoom * kRoom * tileBytes);
        atlas.resize(bytes, 0);
        return t;
    }

    void BlockLibrary::SetTexturePack(bool active, int vanillaTilePx) {
        int widest = active ? 16 : vanillaTilePx;
        if (active) {
            static const char* const kProbe[] = {
                "stone",   "dirt",   "cobblestone", "planks_oak",         "sand",     "grass_side", "log_oak",
                "bedrock", "gravel", "iron_block",  "grass_side_overlay", "grass_top"};
            TexturePack& pack = texturePack;
            for (const char* name : kProbe) {
                Texture t;
                for (const char* ext : {".png", ".tga"})
                    if (pack.Load(std::string("textures/blocks/") + name + ext, t)) {
                        widest = std::max(widest, t.width);
                        break;
                    }
            }
        }
        int size = 16;
        while (size < widest && size < 256)
            size <<= 1;
        tilePx = size;
        Log("textures", "pack={} tile={}px", (active ? texturePack.Description() : "<vanilla>"), size);
    }

    int BlockLibrary::GlassTile(int baseTile, int mode, int) const {
        if (mode != 2 && mode != 3)
            return baseTile;
        const auto it = glassTiles.find(baseTile);
        if (it == glassTiles.end() || it->second.size() < 2)
            return baseTile;
        const int t = it->second[mode == 2 ? 0 : 1];
        return t > 0 ? t : baseTile;
    }

    void BlockLibrary::BuildGlassVariants() {
        if (glassBuilt)
            return;
        glassBuilt = true;
        glassTiles.clear();
        const int T = tilePx;
        const int fw = std::max(1, T / 16);
        std::vector<int> bases;
        std::unordered_set<int> tinted;
        for (const auto& [path, tile] : tileByPng) {
            const bool tintedGlass = path.contains("textures/blocks/tinted_glass") && !path.contains("pane");
            const bool plain = path.contains("textures/blocks/glass.") || path == "textures/blocks/glass";
            if (plain || tintedGlass || (path.contains("textures/blocks/glass_") && !path.contains("pane"))) {
                bases.push_back(tile);
                if (!plain)
                    tinted.insert(tile);
            }
        }
        std::ranges::sort(bases);
        bases.erase(std::unique(bases.begin(), bases.end()), bases.end());
        constexpr int kPerBase = 2;
        for (int base : bases) {
            if (nextTile + kPerBase + 32 > MaxTiles()) {
                Log("blocks", "atlas full: glass connection disabled for remaining glass tiles");
                break;
            }
            const std::vector<uint8_t> src(atlas.begin() + static_cast<size_t>(base) * T * T * 4,
                                           atlas.begin() + (static_cast<size_t>(base) + 1) * T * T * 4);
            const TileAlpha baseAlpha = AlphaOf(base);
            const bool keepInterior = tinted.contains(base);
            std::vector<int> list(2, 0);
            uint8_t wash[4] = {0, 0, 0, 0};
            if (keepInterior) {
                double r = 0, g = 0, b = 0, a = 0;
                int count = 0;
                for (int y = fw; y < T - fw; y++)
                    for (int x = fw; x < T - fw; x++) {
                        const uint8_t* in = src.data() + (static_cast<size_t>(y) * T + x) * 4;
                        r += in[0] * static_cast<double>(in[3]);
                        g += in[1] * static_cast<double>(in[3]);
                        b += in[2] * static_cast<double>(in[3]);
                        a += in[3];
                        count++;
                    }
                if (a > 0 && count > 0) {
                    wash[0] = static_cast<uint8_t>(r / a);
                    wash[1] = static_cast<uint8_t>(g / a);
                    wash[2] = static_cast<uint8_t>(b / a);
                    wash[3] = static_cast<uint8_t>(std::clamp(a / count, 70.0, 210.0));
                }
            }
            const auto make = [&](int mode, int mask) {
                const int t = NewTile();
                uint8_t* out = atlas.data() + static_cast<size_t>(t) * T * T * 4;
                std::copy(src.begin(), src.end(), out);
                for (int y = 0; y < T; y++)
                    for (int x = 0; x < T; x++) {
                        const bool l = x < fw, r = x >= T - fw, tp = y < fw, bt = y >= T - fw;
                        const bool frame = l || r || tp || bt;
                        uint8_t* px = out + (static_cast<size_t>(y) * T + x) * 4;
                        if (!frame) {
                            if (mode >= 2) {
                                if (keepInterior && wash[3]) {
                                    px[0] = wash[0], px[1] = wash[1], px[2] = wash[2], px[3] = wash[3];
                                } else {
                                    px[3] = 0;
                                }
                            }
                            continue;
                        }
                        if (mode == 3)
                            continue;
                        const bool exposed = (l && (mask & 1)) || (r && (mask & 2)) || (tp && (mask & 4)) ||
                                             (bt && (mask & 8));
                        if (exposed)
                            continue;
                        if (keepInterior && mode < 2) {
                            const int ix = std::clamp(x, fw, T - fw - 1), iy = std::clamp(y, fw, T - fw - 1);
                            const uint8_t* in = src.data() + (static_cast<size_t>(iy) * T + ix) * 4;
                            std::copy(in, in + 4, px);
                        } else {
                            px[3] = 0;
                        }
                    }
                SetAlpha(t, baseAlpha);
                pathByTile[t] = "__glass_variant";
                return t;
            };
            list[0] = make(2, 15);
            list[1] = make(3, 0);
            glassTiles[base] = std::move(list);
        }
    }

    std::vector<uint8_t> BlockLibrary::FoliageFlags() const {
        std::vector<uint8_t> flags;
        const auto has = [](std::string_view s, const char* part) {
            return s.contains(part);
        };
        const auto mark = [&](const std::string& path, int tile) {
            if (tile < 0)
                return;
            const size_t slash = path.rfind('/');
            const std::string_view name =
                std::string_view(path).substr(slash == std::string::npos ? 0 : slash + 1);
            uint8_t kind = 0;
            if (has(name, "leaves") || name.starts_with("vine") || has(name, "cave_vines") ||
                has(name, "weeping_vines") || has(name, "twisting_vines"))
                kind = 1;
            else if (has(name, "double_plant") || has(name, "doubletall") || has(name, "pitcher_plant"))
                kind = has(name, "bottom") ? 3 : 4;
            else if (has(name, "tallgrass") || has(name, "short_grass") || has(name, "fern") ||
                     name.starts_with("flower_") || has(name, "sapling") || has(name, "deadbush") ||
                     has(name, "_stage") || has(name, "sweet_berry_bush") || has(name, "seagrass") ||
                     has(name, "torchflower") || has(name, "wither_rose") || has(name, "nether_sprouts") ||
                     has(name, "crimson_roots") || has(name, "warped_roots") || has(name, "azalea_plant") ||
                     has(name, "pink_petals") || has(name, "wildflowers") || has(name, "bush") ||
                     has(name, "firefly_bush") || has(name, "cactus_flower"))
                kind = 2;
            if (has(name, "melon_stem") || has(name, "pumpkin_stem") || has(name, "cocoa") ||
                has(name, "nether_wart") || has(name, "_cake"))
                kind = 0;
            // Low nibble: foliage. High nibble: conservative material hint for
            // built-in lighting. Avoid reflective ores, foliage and arbitrary
            // custom names. This is not a texture-set MER/PBR decoder.
            uint8_t material = 0;
            if (!kind && (name == "iron_block" || name == "gold_block" || name == "copper_block" ||
                          name == "netherite_block"))
                material = 1;
            else if (!kind && (name == "diamond_block" || name == "emerald_block" ||
                               name == "amethyst_block" || name == "packed_ice" || name == "blue_ice" ||
                               name == "obsidian" || name == "crying_obsidian"))
                material = 2;
            if (!kind && !material)
                return;
            kind |= static_cast<uint8_t>(material << 4);
            if (flags.size() <= static_cast<size_t>(tile))
                flags.resize(static_cast<size_t>(tile) + 1, 0);
            flags[static_cast<size_t>(tile)] = kind;
        };
        for (const auto& [path, tile] : tileByPng)
            mark(path, tile);
        for (const auto& [name, tile] : tileByFlipbook)
            if (const auto it = pathByTile.find(tile); it != pathByTile.end())
                mark(it->second, tile);
        return flags;
    }

    namespace {
        bool SeeThrough(const Texture& texture) {
            for (size_t i = 3; i < texture.pixels.size(); i += 4)
                if (texture.pixels[i] < 235)
                    return true;
            return false;
        }

        // Holes are drawn as holes. Only a mostly half transparent picture would be blended.
        bool PartlyClear(const Texture& texture) {
            size_t partly = 0;
            for (size_t i = 3; i < texture.pixels.size(); i += 4)
                partly += texture.pixels[i] > 20 && texture.pixels[i] < 235;
            return partly * 8 >= texture.pixels.size();
        }

        void MakeOpaque(uint8_t* rgba, size_t pixels) {
            for (size_t i = 0; i < pixels; ++i)
                rgba[i * 4 + 3] = 255;
        }
    }

    int BlockLibrary::FetchTile(const std::string& pngRelPath, const std::string& vanillaRpRoot) {
        return FetchTile(pngRelPath, vanillaRpRoot, nullptr);
    }

    int BlockLibrary::FetchTile(const std::string& pngRelPath, const std::string& vanillaRpRoot,
                                const Flipbook* flipbook) {
        auto& tiles = flipbook ? tileByFlipbook : tileByPng;
        const auto& key = flipbook ? flipbook->atlasTile : pngRelPath;
        if (const auto it = tiles.find(key); it != tiles.end())
            return it->second;
        if (nextTile >= MaxTiles()) {

            if (!atlasFullLogged.exchange(true))
                Log("blocks", "atlas full at {} tiles: further textures fall back to tile 0", MaxTiles());
            return 0;
        }
        Texture scratch, tex;
        const Texture* source = nullptr;
        std::string stem = pngRelPath;
        float crop[4] = {0, 0, 1, 1};
        bool cropped = false;
        if (const size_t hash = stem.find('#'); hash != std::string::npos) {
            cropped = std::sscanf(stem.c_str() + hash + 1, "%f,%f,%f,%f", &crop[0], &crop[1], &crop[2],
                                  &crop[3]) == 4;
            stem.resize(hash);
        }
        const auto tries = BlockTextureCandidates(stem, fancy);
        TexturePack& pack = texturePack;
        const auto generation = serverPacks.Generation();
        if (!texturePackDirsValid || texturePackGeneration != generation) {
            serverTextureReads.Clear();
            serverTextureIndex.Clear();
            texturePackDirs = serverPacks.Directories();
            texturePackGeneration = generation;
            texturePackDirsValid = true;
        }
        raymaterials::Maps maps;
        const auto readSet = [&](const std::string& path, auto&& read, auto&& load) {
            if (cropped || path.empty())
                return;
            std::string jsonText;
            if (read(path.substr(0, path.rfind('.')) + ".texture_set.json", jsonText)) {
                const auto dir = path.substr(0, path.find_last_of("/\\") + 1);
                maps = raymaterials::Decode(jsonText, [&](const std::string& file, Texture& image) {
                    return load(dir + file, image);
                });
            }
        };
        source = serverTextureIndex.Resolve(
            std::string(fancy ? "f:" : "o:") + stem, texturePackDirs, tries, [&](const std::string& path) {
                const auto* img = serverTextureReads.Read(path, scratch, LoadTexture);
                if (img &&
                    serverTextureIndex.MaybeContains(path.substr(0, path.rfind('.')) + ".texture_set.json"))
                    readSet(
                        path,
                        [](const auto& fileName, auto& text) {
                            return file::Read(fileName, text);
                        },
                        LoadTexture);
                return img;
            });
        if (!source && pack.Active()) {
            // Cropped assets share a source image. Each whole tile also needs
            // its matching layer and path to resolve material maps.
            std::string cacheKey = cropped ? "pack-candidates/crops/" : "pack-candidates/tiles/" + key + "|";
            for (const auto& t : tries)
                cacheKey += t + "|";
            source = localTextureReads.Read(cacheKey, scratch, [&](const std::string&, Texture& dst) {
                TexturePack::Match match{};
                if (!pack.LoadCandidates(tries, dst, &match))
                    return false;
                readSet(
                    match.path,
                    [&](const auto& path, auto& text) {
                        return pack.LayerReadText(match.layer, path, text);
                    },
                    [&](const auto& path, Texture& image) {
                        return pack.LayerLoad(match.layer, path, image);
                    });
                return true;
            });
        }
        const bool fromPack = source != nullptr;
        if (!source)
            for (auto& t : tries) {
                const std::string full = vanillaRpRoot + "/" + t;
                const auto cached = PrefetchCache().find(BlockTextureReadCache::Key(full));
                source = cached != PrefetchCache().end() ? &cached->second
                                                         : localTextureReads.Read(full, scratch, LoadTexture);
                if (source)
                    break;
            }
        if (!source) {
            fetchFails++;
            return 0;
        }
        if (cropped) {
            const bool squareSheet =
                fetchingGeometry && std::fabs((crop[2] - crop[0]) - (crop[3] - crop[1])) < 1e-6f;
            tex = CropBlockTexture(*source, crop, flipbook != nullptr, squareSheet);
            source = &tex;
        }
        const bool opaque = !cropped && SeeThrough(*source) &&
                            (stem.contains("/respawn_anchor_top") ||
                             (fromPack && PartlyClear(*source) && VanillaIsOpaque(tries, vanillaRpRoot)));
        return StoreTile(pngRelPath, *source, flipbook, maps.Empty() ? nullptr : &maps, opaque);
    }

    // Both editions draw most blocks without looking at alpha, so a texture can have any value in it.
    // A block whose vanilla texture has no transparent pixel is one of those. So is the respawn anchor,
    // although its vanilla top is half transparent.
    bool BlockLibrary::VanillaIsOpaque(const std::vector<std::string>& candidates,
                                       const std::string& vanillaRpRoot) {
        for (const auto& candidate : candidates) {
            Texture scratch;
            const std::string full = vanillaRpRoot + "/" + candidate;
            const auto cached = PrefetchCache().find(BlockTextureReadCache::Key(full));
            const Texture* vanilla = cached != PrefetchCache().end()
                                         ? &cached->second
                                         : localTextureReads.Read(full, scratch, LoadTexture);
            if (vanilla)
                return !SeeThrough(*vanilla);
        }
        return false;
    }

    int BlockLibrary::StoreTile(const std::string& pngRelPath, const Texture& source,
                                const Flipbook* flipbook, const raymaterials::Maps* maps, bool opaque) {
        auto& tiles = flipbook ? tileByFlipbook : tileByPng;
        const auto& key = flipbook ? flipbook->atlasTile : pngRelPath;
        if (const auto it = tiles.find(key); it != tiles.end())
            return it->second;
        if (nextTile >= MaxTiles())
            return 0;
        const int kTilePx = tilePx;
        const int w = source.width, h = source.height;
        if (w <= 0 || h <= 0 || source.pixels.size() < static_cast<size_t>(w) * h * 4) {
            ++fetchFails;
            return 0;
        }
        const auto* data = source.pixels.data();
        const TextureAnimation* java = source.animation.get();
        const bool strip = !java && (flipbook || !fetchingGeometry) && h > w && h % w == 0;
        const int fw = java ? java->width : w, fh = java ? java->height : strip ? w : h;
        const int frames = java ? java->columns * (h / fh) : strip ? h / w : 1;
        const auto frameData = [&](int frame) {
            return data + (java ? java->Offset(frame, w) : static_cast<size_t>(frame) * fh * w * 4);
        };
        AnimSrc anim;
        if (java) {
            anim.java = source.animation;
            for (const auto& step : java->steps)
                anim.order.push_back(step.frame);
        } else if (flipbook) {
            anim.ticksPerFrame = flipbook->ticksPerFrame;
            anim.blendFrames = flipbook->blendFrames && anim.ticksPerFrame > 1;
            std::ranges::copy_if(flipbook->order, std::back_inserter(anim.order), [frames](int frame) {
                return frame >= 0 && frame < frames;
            });
        }
        if (anim.order.empty() && frames > 1) {
            anim.order.resize(static_cast<size_t>(frames));
            std::iota(anim.order.begin(), anim.order.end(), 0);
        }
        const int tile = NewTile();
        tiles[key] = tile;
        TileAlpha alpha;
        double satSum = 0;
        int satN = 0;
        int frameOpaque = 0;
        int opaqueAll = 0;
        int partialAlpha = 0;
        uint8_t* tilePixels = atlas.data() + static_cast<size_t>(tile) * kTilePx * kTilePx * 4;
        const int first = anim.order.empty() ? 0 : anim.order.front();
        ResampleFrame(frameData(first), fw, fh, static_cast<size_t>(w), kTilePx, tilePixels);
        if (opaque)
            MakeOpaque(tilePixels, static_cast<size_t>(kTilePx) * kTilePx);
        for (int y = 0; y < kTilePx; y++) {
            for (int x = 0; x < kTilePx; x++) {
                const uint8_t* src = tilePixels + (static_cast<size_t>(y) * kTilePx + x) * 4;
                if (src[3] > 20 && src[3] < 235)
                    partialAlpha++;
                if (src[3] < 128) {
                    alpha.holes = true;
                    continue;
                }
                opaqueAll++;
                if (src[0] | src[1] | src[2]) {
                    int mx = src[0] > src[1] ? (src[0] > src[2] ? src[0] : src[2])
                                             : (src[1] > src[2] ? src[1] : src[2]);
                    int mn = src[0] < src[1] ? (src[0] < src[2] ? src[0] : src[2])
                                             : (src[1] < src[2] ? src[1] : src[2]);
                    satSum += static_cast<double>(mx - mn) / mx;
                    satN++;
                    if (x == 0 || x == kTilePx - 1 || y == 0 || y == kTilePx - 1)
                        frameOpaque++;
                } else if (x == 0 || x == kTilePx - 1 || y == 0 || y == kTilePx - 1) {
                    frameOpaque++;
                }
            }
        }
        alpha.centerHollow =
            tilePixels[(static_cast<size_t>(kTilePx / 2) * kTilePx + kTilePx / 2) * 4 + 3] < 128;
        alpha.translucent = partialAlpha >= kTilePx * kTilePx / 2;
        if (satN > 0)
            alpha.saturation = static_cast<float>(satSum / satN);
        alpha.frame = static_cast<float>(frameOpaque) / static_cast<float>(4 * (kTilePx - 1));
        alpha.holeFrac = 1.0f - static_cast<float>(opaqueAll) / static_cast<float>(kTilePx * kTilePx);
        SetAlpha(tile, alpha);
        // Identical color images may have different material maps.
        if (maps)
            rayMaterials.Add(tile, *maps);
        else if (anim.order.size() <= 1) {
            uint64_t hash = 1469598103934665603ull;
            const uint64_t* words = reinterpret_cast<const uint64_t*>(tilePixels);
            const size_t count = static_cast<size_t>(kTilePx) * kTilePx / 2;
            for (size_t i = 0; i < count; i++)
                hash = (hash ^ words[i]) * 1099511628211ull;
            const auto same = tileByHash.find(hash);
            if (same != tileByHash.end() &&
                std::memcmp(atlas.data() + static_cast<size_t>(same->second) * kTilePx * kTilePx * 4,
                            tilePixels, static_cast<size_t>(kTilePx) * kTilePx * 4) == 0) {
                EraseAlpha(tile);
                nextTile--;
                atlas.resize(static_cast<size_t>(nextTile) * kTilePx * kTilePx * 4);
                tiles[key] = same->second;
                return same->second;
            }
            tileByHash[hash] = tile;
        }
        pathByTile[tile] = pngRelPath;
        if (anim.order.size() > 1) {
            // Nearest-neighbour enlargement repeats pixels. Blend and compare each source
            // pixel once, then enlarge only changed frames. Filtering must still precede blending.
            const bool blends = java ? java->interpolate : anim.blendFrames;
            anim.framePx = blends && fw == fh && fw <= kTilePx / 2 ? fw : kTilePx;
            const size_t frameBytes = static_cast<size_t>(anim.framePx) * anim.framePx * 4;
            anim.pixels.resize(static_cast<size_t>(frames) * frameBytes);
            for (int f = 0; f < frames; f++)
                ResampleFrame(frameData(f), fw, fh, static_cast<size_t>(w), anim.framePx,
                              anim.pixels.data() + static_cast<size_t>(f) * frameBytes);
            if (opaque)
                MakeOpaque(anim.pixels.data(), anim.pixels.size() / 4);
            if (anim.framePx != kTilePx) {
                const auto* initial = anim.pixels.data() + static_cast<size_t>(first) * frameBytes;
                anim.unscaledFrame.assign(initial, initial + frameBytes);
            }
            animByTile[tile] = std::move(anim);
        }
        return tile;
    }

    int BlockLibrary::SynthTile(const std::string& label) {
        uint32_t h = 2166136261u;
        for (char c : label)
            h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
        if (nextTile + 24 >= MaxTiles()) {
            if (!synthTiles.empty())
                return synthTiles[h % synthTiles.size()];
            if (nextTile >= MaxTiles())
                return 0;
        }
        const int px = tilePx;
        const int tile = NewTile();
        uint8_t* out = atlas.data() + static_cast<size_t>(tile) * px * px * 4;
        const float base[3] = {90.0f + static_cast<float>(h & 0x7F),
                               90.0f + static_cast<float>((h >> 7) & 0x7F),
                               90.0f + static_cast<float>((h >> 14) & 0x7F)};
        for (int y = 0; y < px; y++)
            for (int x = 0; x < px; x++) {
                uint32_t n = h ^ (static_cast<uint32_t>(x / std::max(1, px / 16)) * 374761393u) ^
                             (static_cast<uint32_t>(y / std::max(1, px / 16)) * 668265263u);
                n = (n ^ (n >> 13)) * 1274126177u;
                const float jitter = 0.88f + 0.12f * static_cast<float>(n & 0xFF) / 255.0f;
                const bool edge = x < std::max(1, px / 16) || y < std::max(1, px / 16) ||
                                  x >= px - std::max(1, px / 16) || y >= px - std::max(1, px / 16);
                const float shade = edge ? 0.72f : jitter;
                uint8_t* p = out + (static_cast<size_t>(y) * px + x) * 4;
                for (int c = 0; c < 3; c++)
                    p[c] = static_cast<uint8_t>(std::min(255.0f, base[c] * shade));
                p[3] = 255;
            }
        SetAlpha(tile, TileAlpha{});
        pathByTile[tile] = "synthetic/" + label;
        synthTiles.push_back(tile);
        return tile;
    }

    int BlockLibrary::FetchOrSynth(const std::string& pngRelPath, const std::string& vanillaRpRoot,
                                   const std::string& label,
                                   const std::unordered_map<std::string, std::string>& stems) {
        int tile = FetchTile(pngRelPath, vanillaRpRoot);
        if (tile > 0)
            return tile;
        const size_t slash = pngRelPath.find_last_of('/');
        const std::string stem = slash == std::string::npos ? pngRelPath : pngRelPath.substr(slash + 1);
        std::string blockName = label.substr(0, label.find('/'));
        if (const size_t colon = blockName.find(':'); colon != std::string::npos)
            blockName.erase(0, colon + 1);
        for (const std::string& candidate : {stem, blockName}) {
            const auto found = stems.find(candidate);
            if (found != stems.end()) {
                tile = FetchTile(found->second, vanillaRpRoot);
                if (tile > 0) {
                    tileByPng[pngRelPath] = tile;
                    return tile;
                }
            }
        }
        Log("blocks", "no texture for {} ({}), using a generated tile", label, pngRelPath);
        tile = SynthTile(label);
        if (tile > 0)
            tileByPng[pngRelPath] = tile;
        return tile;
    }

    static uint64_t NextAlphaStamp() {
        static std::atomic<uint64_t> counter{1};
        return counter.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    void BlockLibrary::SetAlpha(int tile, const TileAlpha& alpha) {
        if (tile <= 0)
            return;
        std::unique_lock alphaLock(alphaMutex);
        if (static_cast<size_t>(tile) >= alphaByTile.size()) {
            alphaByTile.resize(static_cast<size_t>(tile) + 1);
            alphaPresent.resize(static_cast<size_t>(tile) + 1, 0);
        }
        alphaByTile[static_cast<size_t>(tile)] = alpha;
        alphaPresent[static_cast<size_t>(tile)] = 1;
        alphaVersion.store(NextAlphaStamp(), std::memory_order_release);
    }

    void BlockLibrary::EraseAlpha(int tile) {
        if (tile <= 0)
            return;
        std::unique_lock alphaLock(alphaMutex);
        if (static_cast<size_t>(tile) < alphaByTile.size()) {
            alphaByTile[static_cast<size_t>(tile)] = TileAlpha{};
            alphaPresent[static_cast<size_t>(tile)] = 0;
        }
        alphaVersion.store(NextAlphaStamp(), std::memory_order_release);
    }

    void BlockLibrary::ClearAlpha() {
        std::unique_lock alphaLock(alphaMutex);
        alphaByTile.clear();
        alphaPresent.clear();
        alphaVersion.store(NextAlphaStamp(), std::memory_order_release);
    }

    BlockLibrary::TileAlpha BlockLibrary::AlphaOf(int tile) const {
        if (tile <= 0)
            return {};
        struct Snapshot {
            const BlockLibrary* owner = nullptr;
            uint64_t version = 0;
            std::vector<TileAlpha> data;
        };
        thread_local Snapshot snap;
        const uint64_t current = alphaVersion.load(std::memory_order_acquire);
        if (snap.owner != this || snap.version != current) {
            std::shared_lock alphaLock(alphaMutex);
            snap.data = alphaByTile;
            snap.version = alphaVersion.load(std::memory_order_relaxed);
            snap.owner = this;
        }
        return static_cast<size_t>(tile) < snap.data.size() ? snap.data[static_cast<size_t>(tile)]
                                                            : TileAlpha{};
    }

    float BlockLibrary::SaturationOf(int tile) const {
        return AlphaOf(tile).saturation;
    }

    std::string BlockLibrary::TilePathOf(int tile) const {
        auto it = pathByTile.find(tile);
        return it == pathByTile.end() ? std::string() : it->second;
    }

    TextureAnimation::Sample BlockLibrary::AnimSrc::At(uint64_t tick) const {
        if (java)
            return java->At(tick);
        const auto ticks = static_cast<uint64_t>(ticksPerFrame);
        const auto frame = static_cast<size_t>((tick / ticks) % order.size());
        const uint64_t subframe = blendFrames ? tick % ticks : 0;
        return {.current = order[frame],
                .next = order[(frame + 1) % order.size()],
                .ticks = ticks,
                .subframe = subframe,
                .key = frame * ticks + subframe};
    }

    bool BlockLibrary::AnimSrc::Draw(const TextureAnimation::Sample& sample, uint8_t* frame) const {
        const size_t frameBytes = static_cast<size_t>(framePx) * framePx * 4;
        const auto* current = pixels.data() + frameBytes * static_cast<size_t>(sample.current);
        const auto* next =
            sample.subframe == 0 ? current : pixels.data() + frameBytes * static_cast<size_t>(sample.next);
        return UpdateAnimationFrame(frame, current, next, frameBytes, sample.ticks, sample.subframe);
    }

    void BlockLibrary::PollAnimation(uint64_t tick,
                                     const std::function<void(int tile, const uint8_t* rgba)>& emit,
                                     const std::function<bool(int tile)>& shown) {
        animationTick = tick;
        if (!ready || animByTile.empty())
            return;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        for (auto& [tile, src] : animByTile) {
            const auto sample = src.At(tick);
            if (sample.key == src.lastSample || (shown && !shown(tile)))
                continue;
            src.lastSample = sample.key;
            auto* dst = atlas.data() + tileBytes * static_cast<size_t>(tile);
            auto* frame = src.framePx == tilePx ? dst : src.unscaledFrame.data();
            if (!src.Draw(sample, frame))
                continue;
            if (frame != dst)
                ResampleFrame(frame, src.framePx, src.framePx, static_cast<size_t>(src.framePx), tilePx, dst);
            emit(tile, dst);
        }
    }

    void BlockLibrary::Reset() {
        std::lock_guard<std::mutex> lock(lookMutex);
        InvalidateCacheIdentity();
        ready = false;
        complete = false;
        glassBuilt = false;
        fetchFails = 0;
        lastFileMisses = -1;
        stallStreak = 0;
        nextTile = 1;
        synthTiles.clear();
        atlas.clear();
        rayMaterials = {};
        tileByPng.clear();
        tileByFlipbook.clear();
        tileByHash.clear();
        animByTile.clear();
        baseTints.clear();
        geometry.Clear();
        serverTextureReads.Clear();
        serverTextureIndex.Clear();
        texturePackDirs.clear();
        texturePackDirsValid = false;
        localTextureReads.Clear();
        customCtx = CustomContext{};
        geometryTried = false;
        ClearAlpha();
        overlayMaskTiles.clear();
        pathByTile.clear();
        glassTiles.clear();
        std::ranges::fill(models.tiles, 0);
        std::ranges::fill(localLook, nullptr);
    }

    std::string BlockLibrary::RuntimeBlockName(int32_t runtimeId) const {
        return BlockPalette::Instance().RuntimeName(runtimeId);
    }

    const BlockAppearance& BlockLibrary::Look(int32_t localId) const {
        static BlockAppearance fallback;
        if (localId <= 0 || localId >= static_cast<int32_t>(BlockRegistry::kCapacity))
            return fallback;
        std::lock_guard<std::mutex> lookLock(lookMutex);
        if (localLook.empty())
            localLook.assign(BlockRegistry::kCapacity, nullptr);
        const BlockAppearance*& cached = localLook[static_cast<size_t>(localId)];
        if (cached)
            return *cached;
        const auto& registry = BlockRegistry::Instance();
        std::string name = registry.Name(static_cast<uint16_t>(localId));
        if (name.empty()) {
            if (!unknownLogged[localId]) {
                unknownLogged[localId] = true;
                if (FILE* f = fopen((paths::DataDir() + "/blocks.log").c_str(), "a")) {
                    fprintf(f,
                            "unknown network block id %d (no vanilla definition produces this hash; "
                            "custom block or newer game data than mojang-blocks.json)\n",
                            registry.Hash(static_cast<uint16_t>(localId)));
                    fclose(f);
                }
            }
            return fallback;
        }
        auto ait = appearances.find(name);
        if (ait == appearances.end())
            return fallback;
        {
            std::string shortName = name;
            if (shortName.starts_with("minecraft:"))
                shortName.erase(0, 10);
            int bit = 0;
            if (shortName == "barrier")
                bit = kBarrier;
            else if (shortName.starts_with("light_block"))
                bit = kLightBlock;
            else if (shortName == "structure_void")
                bit = kStructureVoid;
            else if (shortName == "piston_arm_collision" || shortName == "sticky_piston_arm_collision" ||
                     shortName == "moving_block" || shortName == "movingblock")
                return fallback;
            if (bit && !(technicalMask.load(std::memory_order_relaxed) & bit))
                return fallback;
        }
        cached = &ait->second;
        return *cached;
    }

    void BlockLibrary::SetTechnicalVisible(int mask) const {
        if (technicalMask.exchange(mask) == mask)
            return;
        std::lock_guard<std::mutex> lookLock(lookMutex);
        std::ranges::fill(localLook, nullptr);
        InvalidateCacheIdentity();
    }

    const BlockAppearance* BlockLibrary::LookByName(const std::string& name) const {
        std::unique_lock<std::mutex> lookLock(lookMutex);
        auto it = appearances.find(name);
        if (it == appearances.end()) {
            lookLock.unlock();
            if (name.contains(':') && !name.starts_with("minecraft:"))
                ServerBlocks::Instance().Want(name, ServerBlocks::kNoChunk, 0);
            return nullptr;
        }
        return &it->second;
    }

    bool BlockLibrary::TilePixels(int tile, std::vector<uint8_t>& rgba) const {
        const size_t bytes = static_cast<size_t>(tilePx) * tilePx * 4;
        if (tile < 0 || static_cast<size_t>(tile + 1) * bytes > atlas.size())
            return false;
        rgba.assign(atlas.begin() + static_cast<size_t>(tile) * bytes,
                    atlas.begin() + static_cast<size_t>(tile + 1) * bytes);
        return true;
    }

    bool BlockLibrary::CurrentPixels(int tile, std::vector<uint8_t>& rgba) const {
        const auto it = animByTile.find(tile);
        if (it == animByTile.end())
            return TilePixels(tile, rgba);
        const AnimSrc& src = it->second;
        std::vector<uint8_t> frame(static_cast<size_t>(src.framePx) * src.framePx * 4);
        src.Draw(src.At(animationTick), frame.data());
        rgba.resize(static_cast<size_t>(tilePx) * tilePx * 4);
        ResampleFrame(frame.data(), src.framePx, src.framePx, static_cast<size_t>(src.framePx), tilePx,
                      rgba.data());
        return true;
    }

    void BlockLibrary::TileUV(int tile, float& u0, float& v0, float& u1, float& v1) {
        const int tx = tile % kAtlasTiles, ty = tile / kAtlasTiles;
        const float inv = 1.0f / static_cast<float>(kAtlasTiles);
        const float half = 0.5f * inv / static_cast<float>(tilePxValue);
        u0 = tx * inv + half;
        v0 = ty * inv + half;
        u1 = (tx + 1) * inv - half;
        v1 = (ty + 1) * inv - half;
    }

}
