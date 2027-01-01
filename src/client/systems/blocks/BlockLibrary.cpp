#include "client/systems/blocks/TextureSources.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/resources/AnimationFrame.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/blocks/GrassSideBase.hpp"
#include <cstring>
#include <map>
#include <unordered_set>
#include <algorithm>
#include "world/level/block/BlockData.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TexturePack.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <string_view>
#include "util/Json.hpp"
#include "util/Paths.hpp"
#include "util/ThreadPool.hpp"
#include <unordered_map>
#include "util/FileIo.hpp"
#include "util/Log.hpp"

namespace perlin {
    using namespace block_textures;
    namespace {

        void WriteFile(const std::string& path, const char* content) {
            if (FILE* f = fopen(path.c_str(), "w")) {
                fwrite(content, 1, strlen(content), f);
                fclose(f);
            }
        }

        bool SeedFromExeDir(const char* resourcePath, const std::string& destPath) {
            std::string content;
            if (!resources::Read(resourcePath, content) || content.empty())
                return false;
            WriteFile(destPath, content.c_str());
            return true;
        }

    }

    namespace block_textures {
        std::vector<std::string> BlockTextureCandidates(std::string stem, bool fancy) {
            // Some packs write the whole name of the file, which the game opens as it is.
            if (stem.ends_with(".png") || stem.ends_with(".tga"))
                return {stem};
            if (stem.ends_with("_opaque"))
                stem.resize(stem.size() - std::string_view("_opaque").size());
            const std::string order[] = {fancy ? stem : stem + "_opaque", fancy ? stem + "_opaque" : stem};
            std::vector<std::string> paths;
            for (const auto& base : order) {
                paths.push_back(base + ".tga");
                paths.push_back(base + ".png");
            }
            return paths;
        }

        // Kept for the next world. Only one library loads at a time.
        std::unordered_map<std::string, Texture>& PrefetchCache() {
            static std::unordered_map<std::string, Texture> cache;
            return cache;
        }

    }
    namespace {
        // Decodes the file that FetchTile takes for each texture, under the name it asks for first.
        void PrefetchTextures(const std::string& root, const std::string& terrainText, bool fancy) {
            struct Source {
                std::string root;
                size_t terrain = 0;
                std::filesystem::file_time_type written;
                bool fancy = false;
                bool operator==(const Source&) const = default;
            };
            static std::optional<Source> kept;
            std::error_code ec;
            Source source{root, std::hash<std::string>{}(terrainText),
                          std::filesystem::last_write_time(root + "/textures/blocks", ec), fancy};
            if (kept == source)
                return;
            kept.reset();
            std::vector<std::string> stems;
            size_t at = 0;
            while ((at = terrainText.find("\"textures/", at)) != std::string::npos) {
                const size_t end = terrainText.find('"', at + 1);
                if (end == std::string::npos)
                    break;
                stems.push_back(terrainText.substr(at + 1, end - at - 1));
                at = end + 1;
            }
            std::ranges::sort(stems);
            stems.erase(std::unique(stems.begin(), stems.end()), stems.end());
            std::vector<Texture> decoded(stems.size());
            std::vector<std::string> paths(stems.size());
            ThreadPool pool(BackgroundThreads(), true);
            pool.ParallelFor(stems.size(), [&](size_t i) {
                for (const std::string& candidate : BlockTextureCandidates(stems[i], fancy))
                    if (LoadTexture(root + "/" + candidate, decoded[i])) {
                        paths[i] = BlockTextureReadCache::Key(root + "/" + candidate);
                        return;
                    }
            });
            auto& cache = PrefetchCache();
            cache.clear();
            cache.reserve(paths.size());
            for (size_t i = 0; i < paths.size(); i++)
                if (!paths[i].empty())
                    cache.emplace(std::move(paths[i]), std::move(decoded[i]));
            kept = std::move(source);
        }
    }

    namespace {
        using Tint = std::array<float, 3>;

        struct VanillaDefinitions {
            std::optional<json::Document> blocksDocument, terrainDocument, flipbookDocument;
            json::View blocks, terrainData;
            std::unordered_map<std::string, json::View> flipbooks, flipbooksByPath;

            bool Load(const std::string& vanillaRpRoot, bool prefetch,
                      const std::function<void(const std::string&)>& prefetchTextures) {
                const std::string blocksText = file::Read(vanillaRpRoot + "/blocks.json");
                const std::string terrainText = file::Read(vanillaRpRoot + "/textures/terrain_texture.json");
                if (prefetch)
                    prefetchTextures(terrainText);
                if (blocksText.empty() || terrainText.empty()) {
                    Log("blocks", "cannot read blocks.json/terrain_texture.json under {}", vanillaRpRoot);
                    return false;
                }
                blocksDocument = json::Document::Parse(blocksText, true);
                terrainDocument = json::Document::Parse(terrainText, true);
                if (!blocksDocument || !terrainDocument) {
                    Log("blocks", "cannot parse vanilla blocks.json/terrain_texture.json");
                    return false;
                }
                blocks = blocksDocument->root();
                const json::View terrain = terrainDocument->root();
                terrainData = terrain.contains("texture_data") ? terrain["texture_data"] : terrain;
                LoadFlipbooks(vanillaRpRoot);
                return true;
            }

        private:
            void LoadFlipbooks(const std::string& vanillaRpRoot) {
                const std::string text = file::Read(vanillaRpRoot + "/textures/flipbook_textures.json");
                if (text.empty())
                    return;
                flipbookDocument = json::Document::Parse(text, true);
                if (flipbookDocument)
                    for (const json::View e : flipbookDocument->root().items())
                        if (e.isObject() && e["atlas_tile"].isString() && e["flipbook_texture"].isString())
                            flipbooks[e["atlas_tile"].str()] = e;
                // Terrain aliases can use a different atlas name for the same strip.
                // A shared strip (e.g. fire) needs an explicit name to select its sequence.
                for (const auto& [name, def] : flipbooks) {
                    const auto [it, inserted] = flipbooksByPath.emplace(def["flipbook_texture"].str(), def);
                    if (!inserted)
                        it->second = {};
                }
            }
        };

        struct LocalDefinitions {
            std::optional<json::Document> document;
            json::View overrides;
            std::unordered_map<std::string, std::string> aliases = {{"iron_chain", "chain"}};
            std::unordered_map<std::string, Tint> tints;
            std::vector<std::string> flatContains;

            static std::optional<json::Document> ReadSeeded(const std::string& dir,
                                                            const char* resourcePath) {
                const std::string path = dir + "/" + std::filesystem::path(resourcePath).filename().string();
                if (file::Read(path).empty())
                    SeedFromExeDir(resourcePath, path);
                const std::string text = file::Read(path);
                if (text.empty())
                    return std::nullopt;
                auto parsed = json::Document::Parse(text, true);
                if (!parsed)
                    Log("blocks", "ignoring unreadable {}", path);
                return parsed;
            }

            void Load(const std::string& perlinPackDir) {
                document = ReadSeeded(perlinPackDir, resources::path::kBlockDefaults);
                const json::View root = document ? document->root() : json::View();
                for (const auto [k, v] : root["aliases"].members())
                    aliases[k] = v.str();
                for (const auto [k, v] : root["tints"].members())
                    if (v.isArray() && v.size() >= 3)
                        tints[k] = {v[0].real(), v[1].real(), v[2].real()};
                overrides = root["blocks"].isObject() ? root["blocks"] : root;
                if (const auto shapes = ReadSeeded(perlinPackDir, resources::path::kBlockShapes))
                    for (const json::View e : shapes->root()["flat_contains"].items())
                        if (e.isString())
                            flatContains.push_back(e.str());
            }
        };

        std::string FaceTexture(json::View e, const char* face) {
            if (e.isString())
                return e.str();
            if (!e.isObject())
                return {};
            if (const json::View f = e[face]; f.isString())
                return f.str();
            if (!std::strcmp(face, "side")) {
                for (const char* key : {"side", "east", "west", "north", "south"})
                    if (const json::View s = e[key]; s.isString())
                        return s.str();
            }
            if (!std::strcmp(face, "up") || !std::strcmp(face, "top"))
                if (const json::View t = e["top"]; t.isString())
                    return t.str();
            return {};
        }

        struct FaceNames {
            std::string top, side, bottom;
            bool Empty() const {
                return top.empty() && side.empty() && bottom.empty();
            }
            bool PerFace() const {
                return !(top == side && side == bottom);
            }
        };

        uint8_t IsotropicFaces(json::View setting) {
            if (!setting.isObject())
                return setting.boolean() ? 0x3f : 0;
            constexpr const char* faces[] = {"down", "up", "north", "south", "west", "east"};
            const bool sides = setting["side"].boolean();
            uint8_t mask = 0;
            for (size_t i = 0; i < std::size(faces); ++i)
                if (setting[faces[i]].boolean(i >= 2 && sides))
                    mask |= static_cast<uint8_t>(1u << i);
            return mask;
        }

        FaceNames VanillaFaces(json::View vit) {
            std::string top, side, bottom;
            if (vit.isObject() && vit.contains("textures")) {
                const json::View t = vit["textures"];
                top = FaceTexture(t, "up");
                bottom = FaceTexture(t, "down");
                side = FaceTexture(t, "side");
                if (side.empty())
                    side = top;
                if (bottom.empty())
                    bottom = top;
                if (top.empty())
                    top = side;
            }
            return {top, side, bottom};
        }

        bool WaterNamed(const std::string& t) {
            return t.contains("still_water") || t.contains("water_flow") || t.contains("flowing_water") ||
                   t.contains("water_still");
        }
    }

    class TextureResolver {
    public:
        TextureResolver(BlockLibrary& library, const std::string& vanillaRoot,
                        const VanillaDefinitions& vanilla)
            : lib(library), root(vanillaRoot), vanilla(vanilla) {}

        int Resolve(const std::string& texName, std::string* resolvedPath = nullptr);
        int ResolveCarried(const std::string& name);
        // A picture by its path, with the sequence and the speed that the game gives an animated one.
        int Fetch(const std::string& path, std::string* resolvedPath = nullptr) {
            if (const auto it = vanilla.flipbooksByPath.find(path);
                it != vanilla.flipbooksByPath.end() && it->second) {
                const int tile = FetchFlipbook(it->second, resolvedPath);
                if (tile)
                    lib.tileByPng.try_emplace(path, tile);
                return tile;
            }
            const int tile = lib.FetchTile(path, root);
            if (tile && resolvedPath)
                *resolvedPath = path;
            return tile;
        }
        bool ApplyJavaGrassSide(BlockAppearance& app, const std::string& path) {
            return lib.ApplyJavaGrassSide(app, root, path);
        }

    private:
        int FetchFlipbook(json::View def, std::string* resolvedPath);
        int ResolveUnlisted(const std::string& texName, std::string* resolvedPath);
        int ResolveListed(const json::View& entry, std::string* resolvedPath);
        void NoteOverlay(const json::View& e, int tile);
        void RememberBaseTint(const std::string& texName, const json::View& entry);

        std::unordered_map<std::string, int> carriedTiles;
        BlockLibrary& lib;
        const std::string& root;
        const VanillaDefinitions& vanilla;
    };

    class AppearanceBuilder {
    public:
        AppearanceBuilder(BlockLibrary& library, TextureResolver& textures, const VanillaDefinitions& vanilla,
                          const LocalDefinitions& local, const BlockPalette& palette)
            : lib(library), textures(textures), vanilla(vanilla), local(local), palette(palette) {}

        std::optional<BlockAppearance> Build(const std::string& name) const;
        void ResolveCarriedFaces(const std::string& name, BlockAppearance& app) const;

    private:
        struct VanillaFlags {
            bool carried = false, isotropic = false, ambientOcclusion = false;
        };

        std::string VanillaKey(const std::string& name, const std::string& bare) const;
        FaceNames ChooseFaceNames(const json::View& ov, const FaceNames& vanillaFaces) const;
        void ResolveFaces(BlockAppearance& app, const FaceNames& names, const std::string& bare,
                          bool hasOverride, std::string* sidePath) const;
        void ApplyTints(BlockAppearance& app, const json::View& ov, const FaceNames& names) const;
        const Tint* FindTint(const std::string& tex) const;
        static void ApplyCarriedTexture(BlockAppearance& app, const json::View& vit, const FaceNames& names,
                                        const VanillaFlags& flags);
        BlockAppearance::Shape ChooseShape(const BlockAppearance& app, const std::string& name,
                                           const std::string& bare, const FaceNames& names,
                                           const VanillaFlags& flags) const;
        static void ApplyCutoutOverride(BlockAppearance& app, const json::View& ov);

        BlockLibrary& lib;
        TextureResolver& textures;
        const VanillaDefinitions& vanilla;
        const LocalDefinitions& local;
        const BlockPalette& palette;
    };

    void TextureResolver::NoteOverlay(const json::View& e, int tile) {
        if (tile && e.isObject() && e["overlay_color"].isString())
            lib.overlayMaskTiles.insert(tile);
    }

    void TextureResolver::RememberBaseTint(const std::string& texName, const json::View& entry) {
        const json::View tintColor = entry["tint_color"];
        if (!tintColor.isString())
            return;
        const std::string hex = tintColor.str();
        unsigned r = 255, g = 255, b = 255;
        if (hex.size() == 7 && hex[0] == '#' && sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) == 3)
            lib.baseTints[texName] = {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                                      static_cast<float>(b) / 255.0f};
    }

    int TextureResolver::ResolveUnlisted(const std::string& texName, std::string* resolvedPath) {
        int t = Fetch(texName, resolvedPath);
        if (t == 0 && !texName.contains('/'))
            t = Fetch(std::string("textures/blocks/") + texName, resolvedPath);
        return t;
    }

    int TextureResolver::ResolveListed(const json::View& entry, std::string* resolvedPath) {
        json::View list;
        if (entry.isObject() && entry.contains("textures")) {
            const json::View tx = entry["textures"];
            if (tx.isObject() && tx["path"].isString()) {
                const int t = Fetch(tx["path"].str(), resolvedPath);
                NoteOverlay(tx, t);
                return t;
            }
            if (tx.isString())
                return Fetch(tx.str(), resolvedPath);
            list = tx;
        } else if (entry.isArray()) {
            list = entry;
        }
        if (list.empty())
            return 0;
        int first = 0;
        for (const json::View e : list.items()) {
            std::string path;
            if (e.isString())
                path = e.str();
            else if (e["path"].isString())
                path = e["path"].str();
            if (path.empty())
                continue;
            const int tile = Fetch(path, first ? nullptr : resolvedPath);
            NoteOverlay(e, tile);
            if (tile != 0 && !first)
                first = tile;
        }
        return first;
    }

    BlockLibrary::Flipbook BlockLibrary::ParseFlipbook(const json::View& def) {
        Flipbook flipbook;
        flipbook.path = def["flipbook_texture"].str();
        flipbook.atlasTile = def["atlas_tile"].str();
        constexpr int maxInt = std::numeric_limits<int>::max();
        const double ticks = def["ticks_per_frame"].number(1);
        if (ticks >= 1 && ticks <= maxInt)
            flipbook.ticksPerFrame = static_cast<int>(ticks);
        flipbook.blendFrames = def["blend_frames"].boolean(true);
        for (const json::View frame : def["frames"].items()) {
            const double index = frame.number(-1);
            if (index >= 0 && index <= maxInt && std::floor(index) == index)
                flipbook.order.push_back(static_cast<int>(index));
        }
        return flipbook;
    }

    int TextureResolver::FetchFlipbook(json::View def, std::string* resolvedPath) {
        const auto flipbook = BlockLibrary::ParseFlipbook(def);
        const int tile = lib.FetchTile(flipbook.path, root, &flipbook);
        if (tile && resolvedPath)
            *resolvedPath = flipbook.path;
        return tile;
    }

    int TextureResolver::Resolve(const std::string& texName, std::string* resolvedPath) {
        if (texName.starts_with("path:"))
            return Fetch(texName.substr(5), resolvedPath);
        if (const auto fb = vanilla.flipbooks.find(texName); fb != vanilla.flipbooks.end()) {
            if (const int tile = FetchFlipbook(fb->second, resolvedPath))
                return tile;
        }
        if (!vanilla.terrainData.contains(texName))
            return ResolveUnlisted(texName, resolvedPath);
        const json::View entry = vanilla.terrainData[texName];
        RememberBaseTint(texName, entry);
        if (entry.isString())
            return Fetch(entry.str(), resolvedPath);
        return ResolveListed(entry, resolvedPath);
    }

    int TextureResolver::ResolveCarried(const std::string& name) {
        if (name.empty())
            return 0;
        auto [it, inserted] = carriedTiles.try_emplace(name, 0);
        if (!inserted)
            return it->second;
        const int tile = Resolve(name);
        if (!tile)
            return 0;
        const auto texture = vanilla.terrainData[name]["textures"];
        const std::string overlay = texture["overlay_color"].str();
        if (overlay.empty())
            return it->second = tile;

        // Carried grass can share the world's alpha mask but has its own fixed overlay colour.
        unsigned r, g, b;
        if (lib.nextTile >= lib.MaxTiles() || overlay.size() != 7 ||
            sscanf(overlay.c_str(), "#%02x%02x%02x", &r, &g, &b) != 3)
            return 0;
        const int tinted = lib.NewTile();
        const size_t bytes = static_cast<size_t>(lib.tilePx) * lib.tilePx * 4;
        auto* dst = lib.atlas.data() + tinted * bytes;
        std::copy_n(lib.atlas.data() + tile * bytes, bytes, dst);
        TintGrassSideBase({dst, bytes}, {r / 255.0f, g / 255.0f, b / 255.0f});
        return it->second = tinted;
    }

    void AppearanceBuilder::ResolveCarriedFaces(const std::string& name, BlockAppearance& app) const {
        if (app.shape != BlockAppearance::Shape::Cube || !name.starts_with("minecraft:"))
            return;
        const auto carried = vanilla.blocks[VanillaKey(name, name.substr(10))]["carried_textures"];
        if (carried.isString()) {
            app.carriedFaces.fill(textures.ResolveCarried(carried.str()));
            return;
        }
        if (!carried.isObject())
            return;
        constexpr const char* faces[] = {"down", "up", "north", "south", "west", "east"};
        for (size_t i = 0; i < app.carriedFaces.size(); ++i) {
            const auto face = carried[faces[i]];
            const auto key = i >= 2 && !face.isString() ? carried["side"] : face;
            app.carriedFaces[i] = textures.ResolveCarried(key.str());
            if (!app.carriedFaces[i]) {
                app.carriedFaces.fill(0);
                return;
            }
        }
    }

    std::string AppearanceBuilder::VanillaKey(const std::string& name, const std::string& bare) const {
        const json::View& blocks = vanilla.blocks;
        const auto al = local.aliases.find(bare);
        std::string vkey = al == local.aliases.end() ? bare : al->second;
        if (!blocks.contains(vkey) && blocks.contains(bare))
            vkey = bare;
        if (!blocks.contains(vkey))
            for (const auto& [current, previous] : local.aliases)
                if (previous == bare && blocks.contains(current)) {
                    vkey = current;
                    break;
                }
        if (!blocks.contains(vkey)) {
            const std::string rpKey = palette.ResourcePackKey(name);
            if (!rpKey.empty() && blocks.contains(rpKey))
                vkey = rpKey;
        }
        return vkey;
    }

    FaceNames AppearanceBuilder::ChooseFaceNames(const json::View& ov, const FaceNames& v) const {
        const auto pick = [&](const char* key, const std::string& vanillaName) {
            return ov[key].isString() ? ov[key].str() : vanillaName;
        };
        const std::string all = ov["texture"].str();
        if (!all.empty())
            return {all, all, all};
        return {pick("top", v.top), pick("side", v.side.empty() ? v.top : v.side),
                pick("bottom", v.bottom.empty() ? v.top : v.bottom)};
    }

    void AppearanceBuilder::ResolveFaces(BlockAppearance& app, const FaceNames& names,
                                         const std::string& bare, bool hasOverride,
                                         std::string* sidePath) const {
        app.top = names.top.empty() ? 0 : textures.Resolve(names.top);
        app.side = names.side.empty() ? app.top : textures.Resolve(names.side, sidePath);
        app.bottom = names.bottom.empty() ? app.top : textures.Resolve(names.bottom);
        app.varTop.clear();
        app.varSide.clear();
        app.varBottom.clear();
        app.texTop = names.top;
        app.texSide = names.side;
        app.texBottom = names.bottom;
        if (bare == "kelp" && !hasOverride)
            for (const char* texture : {"kelp_a", "kelp_b", "kelp_c", "kelp_d"})
                app.varTop.push_back(textures.Resolve(texture));
    }

    const Tint* AppearanceBuilder::FindTint(const std::string& tex) const {
        if (const auto base = lib.baseTints.find(tex); base != lib.baseTints.end())
            return &base->second;
        if (const auto tint = local.tints.find(tex); tint != local.tints.end())
            return &tint->second;
        return nullptr;
    }

    void AppearanceBuilder::ApplyTints(BlockAppearance& app, const json::View& ov,
                                       const FaceNames& names) const {
        if (ov["tint_faces"].isArray()) {
            const auto has = [&](const char* f) {
                for (const json::View e : ov["tint_faces"].items())
                    if (e.isString() && e.str() == f)
                        return true;
                return false;
            };
            if (has("top") || has("side") || has("bottom")) {
                Tint colour = {1, 1, 1};
                if (ov["tint"].isArray() && ov["tint"].size() >= 3)
                    colour = {ov["tint"][0].real(), ov["tint"][1].real(), ov["tint"][2].real()};
                else if (const Tint* found = FindTint(names.top))
                    colour = *found;
                app.tintR = colour[0];
                app.tintG = colour[1];
                app.tintB = colour[2];
                app.tintTop = has("top");
                app.tintSide = has("side");
                app.tintBottom = has("bottom");
            }
            if (ov["cutout"].isBool())
                app.cutout = ov["cutout"].boolean();
            return;
        }
        // Snow and ice are never tinted (no tintindex in Java, no biome colour in Bedrock). A pack's
        // terrain_texture "tint_color" on the snow texture used to turn snow blocks and layers water-blue.
        const auto untinted = [](const std::string& t) {
            const auto slash = t.find_last_of('/');
            const std::string_view base =
                slash == std::string::npos ? std::string_view(t) : std::string_view(t).substr(slash + 1);
            return base.contains("snow") || base == "ice" || base.ends_with("_ice") ||
                   base.starts_with("ice_");
        };
        if (untinted(names.top) && (names.side.empty() || untinted(names.side)))
            return;
        const Tint* top = untinted(names.top) ? nullptr : FindTint(names.top);
        const Tint* side = untinted(names.side) ? nullptr : FindTint(names.side);
        const Tint* bottom = untinted(names.bottom) ? nullptr : FindTint(names.bottom);
        if (!top && !side && !bottom)
            return;
        const Tint& colour = top ? *top : (side ? *side : *bottom);
        app.tintR = colour[0];
        app.tintG = colour[1];
        app.tintB = colour[2];
        app.tintTop = top != nullptr;
        app.tintSide = side != nullptr;
        app.tintBottom = bottom != nullptr;
    }

    void AppearanceBuilder::ApplyCarriedTexture(BlockAppearance& app, const json::View& vit,
                                                const FaceNames& names, const VanillaFlags& flags) {
        if (!flags.carried || flags.isotropic || flags.ambientOcclusion || names.PerFace())
            return;
        const json::View ct = vit["carried_textures"];
        if (ct.isString()) {
            app.carriedTex = ct.str();
            app.useCarriedColor = app.carriedTex != names.top;
        } else if (ct["side"].isString()) {
            app.carriedTex = ct["side"].str();
            app.useCarriedColor = app.carriedTex != names.side;
        }
    }

    BlockAppearance::Shape AppearanceBuilder::ChooseShape(const BlockAppearance& app, const std::string& name,
                                                          const std::string& bare, const FaceNames& names,
                                                          const VanillaFlags& flags) const {
        using Shape = BlockAppearance::Shape;
        const bool perFace = names.PerFace();
        bool flat = palette.Registry().HasProperty(name, "height");
        if (!flat && !perFace && flags.carried && palette.Registry().HasProperty(name, "growth"))
            flat = lib.AlphaOf(app.top).holes;
        if (!flat)
            flat = std::ranges::any_of(local.flatContains, [&](const std::string& sub) {
                return !sub.empty() && bare.contains(sub);
            });
        const bool hasUpper = palette.Registry().HasProperty(name, "upper_block_bit");
        const bool hasHalf = palette.Registry().HasProperty(name, "minecraft:vertical_half");
        if ((app.top | app.side | app.bottom) == 0)
            return Shape::Cube;
        if (flat)
            return Shape::Flat;
        if (hasHalf || hasUpper)
            return hasUpper ? Shape::Cross : Shape::Cube;
        if (!perFace && (palette.Registry().HasProperty(name, "facing_direction") ||
                         palette.Registry().HasProperty(name, "vine_direction_bits")))
            return lib.AlphaOf(app.top).holes ? Shape::Wall : Shape::Cube;
        if (!perFace) {
            const BlockLibrary::TileAlpha a = lib.AlphaOf(app.top);
            if (!a.holes || (flags.carried && (flags.isotropic || flags.ambientOcclusion)) || a.frame >= 0.5f)
                return Shape::Cube;
            return Shape::Cross;
        }
        const BlockLibrary::TileAlpha at = lib.AlphaOf(app.top), as = lib.AlphaOf(app.side),
                                      ab = lib.AlphaOf(app.bottom);
        const bool anySolid = (app.top && !at.holes) || (app.side && !as.holes) || (app.bottom && !ab.holes);
        return anySolid ? Shape::Cube : Shape::Cross;
    }

    bool BlockLibrary::SplitOverlayTile(BlockAppearance& app) {
        app.overlayFrac = 0;
        if (!app.side || !overlayMaskTiles.contains(app.side) || nextTile + 2 > MaxTiles())
            return false;
        const int src = app.side;
        const size_t px = static_cast<size_t>(tilePx) * tilePx;
        bool anyMask = false, anyClear = false;
        for (size_t i = 0; i < px; i++) {
            const bool opaque = atlas[(static_cast<size_t>(src) * px + i) * 4 + 3] >= 128;
            anyMask = anyMask || opaque;
            anyClear = anyClear || !opaque;
        }
        if (!anyMask || !anyClear)
            return false;
        const int maskTile = NewTile();
        const int baseTile = NewTile();
        for (size_t i = 0; i < px; i++) {
            const uint8_t* s = atlas.data() + (static_cast<size_t>(src) * px + i) * 4;
            uint8_t* o = atlas.data() + (static_cast<size_t>(maskTile) * px + i) * 4;
            uint8_t* b = atlas.data() + (static_cast<size_t>(baseTile) * px + i) * 4;
            o[0] = b[0] = s[0];
            o[1] = b[1] = s[1];
            o[2] = b[2] = s[2];
            o[3] = s[3] >= kGrassMaskAlphaThreshold ? 255 : 0;
            b[3] = s[3];
        }
        TintGrassSideBase({atlas.data() + static_cast<size_t>(baseTile) * px * 4, px * 4},
                          BiomeTints::kDefaultGrass);
        TileAlpha overlayAlpha;
        overlayAlpha.holes = true;
        SetAlpha(maskTile, overlayAlpha);
        pathByTile[maskTile] = std::string("__grass_overlay_") + std::to_string(src);
        SetAlpha(baseTile, TileAlpha{});
        pathByTile[baseTile] = std::string("__grass_base_") + std::to_string(src);
        app.overlayTile = maskTile;
        app.overlayFrac = 1.0f;
        app.side = baseTile;
        app.varSide.clear();
        return true;
    }

    bool BlockLibrary::ApplyJavaGrassSide(BlockAppearance& app, const std::string& root,
                                          const std::string& path) {
        std::string_view stem(path);
        if (stem.ends_with("_opaque"))
            stem.remove_suffix(std::string_view("_opaque").size());
        if (!app.side || (stem != "textures/blocks/grass_side" && stem != "textures/blocks/grass_block_side"))
            return false;
        auto& pack = texturePack;
        if (!pack.Active())
            return false;
        const auto candidates = BlockTextureCandidates(path, fancy);
        // Bedrock server resources have higher priority than the local pack stack.
        Texture scratch;
        for (const auto& dir : serverPacks.Directories())
            for (const auto& candidate : candidates)
                if (serverTextureReads.Read(dir + "/" + candidate, scratch, LoadTexture))
                    return false;

        auto layers = pack.LoadJavaGrassLayers(candidates);
        if (!layers.baseIsJava && layers.overlay.pixels.empty())
            return false;
        // A partial Java pack inherits missing artwork. Use the vanilla Bedrock
        // side mask if no Java overlay is available in the stack.
        if (layers.overlay.pixels.empty()) {
            for (const auto& candidate : BlockTextureCandidates("textures/blocks/grass_side", fancy)) {
                Texture fallback;
                if (!LoadTexture(root + "/" + candidate, fallback))
                    continue;
                bool opaque = false, clear = false;
                for (size_t i = 3; i < fallback.pixels.size(); i += 4) {
                    opaque |= fallback.pixels[i] >= 128;
                    clear |= fallback.pixels[i] < 128;
                }
                if (opaque && clear) {
                    layers.overlay = std::move(fallback);
                    break;
                }
            }
        }
        if (layers.overlay.pixels.empty()) {
            // The Java side is already complete even if no fallback overlay exists.
            if (layers.baseIsJava)
                app.tintSide = false;
            return layers.baseIsJava;
        }

        // Java's RGB base is already a complete side; never interpret its alpha
        // as Bedrock's grass mask. For an overlay-only pack, restore the alpha of
        // the underlying Bedrock base before applying the replacement overlay.
        const bool nativeMask =
            !layers.baseIsJava && overlayMaskTiles.contains(app.side) && AlphaOf(app.side).holes;
        const std::string key = "__java_grass_overlay/" + std::string(stem);
        const std::string baseKey = "__java_grass_base/" + std::to_string(app.side);
        const int existingOverlay = tileByPng.contains(key) ? tileByPng.at(key) : 0;
        const int existingBase = nativeMask && tileByPng.contains(baseKey) ? tileByPng.at(baseKey) : 0;
        const int needed = (existingOverlay == 0) + (nativeMask && existingBase == 0);
        if (nextTile + needed > MaxTiles())
            return false;
        const size_t pixels = static_cast<size_t>(tilePx) * tilePx;
        if (nativeMask) {
            int base = existingBase;
            if (!base) {
                base = NewTile();
                const auto* src = atlas.data() + static_cast<size_t>(app.side) * pixels * 4;
                auto* dst = atlas.data() + static_cast<size_t>(base) * pixels * 4;
                std::copy_n(src, pixels * 4, dst);
                TintGrassSideBase({dst, pixels * 4}, BiomeTints::kDefaultGrass);
                SetAlpha(base, TileAlpha{});
                pathByTile[base] = baseKey;
                tileByPng[baseKey] = base;
            }
            app.side = base;
        }
        const int overlay = StoreTile(key, layers.overlay, nullptr);
        if (!overlay)
            return false;
        app.overlayTile = overlay;
        app.overlayFrac = 1.0f;
        app.tintSide = false;
        app.varSide.clear();
        // Do not let the inventory replace the composed Java side with an
        // imported, untinted Bedrock carried-texture alias.
        app.carriedTex.clear();
        app.useCarriedColor = false;
        return true;
    }

    void AppearanceBuilder::ApplyCutoutOverride(BlockAppearance& app, const json::View& ov) {
        using Shape = BlockAppearance::Shape;
        if (!ov["cutout"].isBool())
            return;
        if (ov["cutout"].boolean()) {
            if (app.shape != Shape::Flat && app.shape != Shape::Wall)
                app.shape = Shape::Cross;
            app.cutout = true;
        } else {
            app.cutout = false;
            if (app.shape == Shape::Cross || app.shape == Shape::Wall)
                app.shape = Shape::Cube;
        }
    }

    std::optional<BlockAppearance> AppearanceBuilder::Build(const std::string& name) const {
        using Shape = BlockAppearance::Shape;
        const std::string bare = name.starts_with("minecraft:") ? name.substr(10) : name;
        const json::View vit = vanilla.blocks[VanillaKey(name, bare)];
        VanillaFlags flags;
        if (vit.isObject()) {
            flags.carried = vit.contains("carried_textures");
            flags.isotropic = vit.contains("isotropic");
            flags.ambientOcclusion = vit.contains("ambient_occlusion_exponent");
        }
        const json::View ov = local.overrides[name];
        FaceNames vanillaFaces = VanillaFaces(vit);
        // The lower half uses the down texture. The side entry is a legacy placeholder.
        if (bare == "tall_grass" && vanillaFaces.side == "sunflower_additional")
            vanillaFaces.side = vanillaFaces.bottom;
        const FaceNames names = ChooseFaceNames(ov, vanillaFaces);
        if (names.Empty())
            return std::nullopt;

        BlockAppearance app;
        app.isotropicFaces = IsotropicFaces(ov.contains("isotropic") ? ov["isotropic"] : vit["isotropic"]);
        if (flags.ambientOcclusion && vit["ambient_occlusion_exponent"].isNumber())
            app.ambientOcclusionExponent = std::max(0.0f, vit["ambient_occlusion_exponent"].real());
        const bool grassBlock = bare == "grass_block" || bare == "grass";
        std::string sidePath;
        ResolveFaces(app, names, bare, ov.isObject(), grassBlock ? &sidePath : nullptr);
        ApplyTints(app, ov, names);
        ApplyCarriedTexture(app, vit, names, flags);
        app.shape = ChooseShape(app, name, bare, names, flags);
        if (app.shape == Shape::Cross || app.shape == Shape::Wall)
            app.cutout = true;
        if (!(grassBlock && textures.ApplyJavaGrassSide(app, sidePath)))
            lib.SplitOverlayTile(app);
        ApplyCutoutOverride(app, ov);
        return app;
    }

    namespace {
        struct AtlasAverage {
            double r = 0, g = 0, b = 0;
            int count = 0;
        };

        AtlasAverage AverageOpaque(const std::vector<uint8_t>& atlas, int tile, int tilePx) {
            AtlasAverage sum;
            const size_t base = static_cast<size_t>(tile) * tilePx * tilePx;
            for (int y = 0; y < tilePx; y++)
                for (int x = 0; x < tilePx; x++) {
                    const uint8_t* d = atlas.data() + (base + static_cast<size_t>(y) * tilePx + x) * 4;
                    if (d[3] < 128)
                        continue;
                    sum.r += d[0];
                    sum.g += d[1];
                    sum.b += d[2];
                    sum.count++;
                }
            return sum;
        }

        void WriteBlockLog(const std::vector<std::string>& allNames,
                           const std::unordered_map<std::string, BlockAppearance>& appearances, int tiles,
                           const std::function<std::string(int)>& tilePath) {
            FILE* f = fopen((paths::DataDir() + "/blocks.log").c_str(), "w");
            if (!f)
                return;
            fprintf(f, "tiles=%d\n", tiles);
            for (const std::string& name : allNames) {
                const auto ait = appearances.find(name);
                if (ait == appearances.end()) {
                    fprintf(f, "  %s MISSING\n", name.c_str());
                    continue;
                }
                const BlockAppearance& a = ait->second;
                const char* sh = a.shape == BlockAppearance::Shape::Cross  ? "cross"
                                 : a.shape == BlockAppearance::Shape::Flat ? "flat"
                                 : a.shape == BlockAppearance::Shape::Wall ? "wall"
                                                                           : "cube";
                fprintf(f, "  %s top=%d side=%d bottom=%d tint=%d shape=%s%s%s\n", name.c_str(), a.top,
                        a.side, a.bottom, static_cast<int>(a.tintTop || a.tintSide), sh,
                        a.hasCarriedRGB ? " carriedRGB" : "", a.overlayFrac > 0 ? " overlay" : "");
                fprintf(f, "    tex top=%s side=%s bottom=%s%s%s\n", a.texTop.c_str(), a.texSide.c_str(),
                        a.texBottom.c_str(), a.carriedTex.empty() ? "" : " carried=",
                        a.carriedTex.empty() ? "" : a.carriedTex.c_str());
                fprintf(f, "    path top=%s side=%s bottom=%s\n", tilePath(a.top).c_str(),
                        tilePath(a.side).c_str(), tilePath(a.bottom).c_str());
            }
            fclose(f);
        }
    }

    bool BlockLibrary::EnsureNameTables(const std::string& vanillaRpRoot) {
        LoadBlockData();
        const std::string defs = vanillaRpRoot + "/../metadata/vanilladata_modules/mojang-blocks.json";
        if (!BlockPalette::Instance().LoadVanillaDefinitions(defs)) {
            Log("blocks", "cannot load {}", defs);
            return false;
        }
        return true;
    }

    void BlockLibrary::LoadBlockModels(const std::string& perlinPackDir, TextureResolver& textures) {
        if (!modelsTried) {
            modelsTried = true;
            if (!models.Load(perlinPackDir + "/block_models.bin"))
                resources::Use(resources::path::kBlockModels, [this](std::string_view bundled) {
                    models.LoadFromMemory(bundled);
                });
            if (!models.Loaded())
                Log("models", "block_models.bin not found; using hand-built block shapes");
        }
        if (!models.Loaded())
            return;
        const auto& names = models.Textures();
        for (size_t i = 0; i < names.size(); i++)
            if (models.tiles[i] == 0)
                models.tiles[i] = textures.Fetch(names[i]);
    }

    void BlockLibrary::ScanBlockGeometry(const std::string& perlinPackDir, const std::string& vanillaRpRoot) {
        if (geometryTried)
            return;
        geometryTried = true;
        const BlockGeometry::FetchFn fetch = [this](const BlockGeometry::MaterialTexture& texture,
                                                    const std::string& root) {
            fetchingGeometry = true;
            const int tile = FetchTile(texture.path, root);
            fetchingGeometry = false;
            return tile;
        };
        geometry.ScanPack(vanillaRpRoot, vanillaRpRoot + "/../behavior_pack/blocks", fetch);
        std::error_code ec;
        const std::filesystem::path extra = std::filesystem::path(perlinPackDir) / "packs";
        if (std::filesystem::is_directory(extra, ec))
            for (const auto& dir : std::filesystem::directory_iterator(extra, ec))
                if (dir.is_directory())
                    geometry.ScanPack(dir.path().string(), (dir.path() / "blocks").string(), fetch);
    }

    void BlockLibrary::AverageCarriedColours(TextureResolver& textures) {
        for (auto& [name, app] : appearances) {
            if (app.carriedTex.empty())
                continue;
            const int tile = textures.Resolve(app.carriedTex);
            if (tile <= 0)
                continue;
            const AtlasAverage avg = AverageOpaque(atlas, tile, tilePx);
            if (avg.count == 0)
                continue;
            app.hasCarriedRGB = true;
            app.carriedR = static_cast<float>(avg.r / avg.count / 255.0);
            app.carriedG = static_cast<float>(avg.g / avg.count / 255.0);
            app.carriedB = static_cast<float>(avg.b / avg.count / 255.0);
        }
    }

    void BlockLibrary::TintWaterAppearances(const std::string& vanillaRpRoot) {
        const std::array<float, 3> water = ResolveDefaultWater(vanillaRpRoot);
        for (auto& [name, app] : appearances) {
            if (!WaterNamed(app.texTop) && !WaterNamed(app.texSide))
                continue;
            app.tintR = water[0];
            app.tintG = water[1];
            app.tintB = water[2];
            app.tintTop = app.tintSide = app.tintBottom = true;
        }
    }

    bool BlockLibrary::EnsureLoaded(const std::string& perlinPackDir, const std::string& vanillaRpRoot) {
        if (ready && complete)
            return true;
        fetchFails = 0;
        // Do not retain pack misses or source pixels across a completed load.
        struct ClearReads {
            BlockTextureReadCache& a;
            BlockTextureReadCache& b;
            BlockTextureDirectoryIndex& index;
            ~ClearReads() {
                a.Clear();
                b.Clear();
                index.Clear();
            }
        } clearReads{serverTextureReads, localTextureReads, serverTextureIndex};
        serverTextureIndex.Clear();
        texturePackDirsValid = false;

        VanillaDefinitions vanilla;
        if (!vanilla.Load(vanillaRpRoot, HardwareThreads() >= 4, [&](const std::string& terrainText) {
                PrefetchTextures(vanillaRpRoot, terrainText, fancy);
            }))
            return false;
        if (!EnsureNameTables(vanillaRpRoot))
            return false;
        const auto& palette = BlockPalette::Instance();
        const std::vector<std::string> allNames = palette.Registry().GameNames();

        LocalDefinitions local;
        local.Load(perlinPackDir);
        if (atlas.empty()) {
            nextTile = 1;
            synthTiles.clear();
            atlas.assign(static_cast<size_t>(tilePx) * tilePx * 4, 255);
        }

        TextureResolver textures(*this, vanillaRpRoot, vanilla);
        const AppearanceBuilder builder(*this, textures, vanilla, local, palette);
        appearances["minecraft:air"] = BlockAppearance{};
        int noTexture = 0;
        for (const std::string& name : allNames) {
            if (name == "minecraft:air")
                continue;
            try {
                if (auto app = builder.Build(name))
                    appearances[name] = std::move(*app);
                else
                    noTexture++;
            } catch (const std::exception& e) {
                printf("[blocks] bad entry for %s: %s\n", name.c_str(), e.what());
            }
        }

        // Hardened glass (hard_glass, hard_<colour>_stained_glass and their panes) has no art of its own
        // in the vanilla pack; it looks like the plain glass of the same colour.
        for (const std::string& name : allNames) {
            if (!name.starts_with("minecraft:hard_"))
                continue;
            const auto own = appearances.find(name);
            if (own != appearances.end() && (own->second.top | own->second.side | own->second.bottom) != 0)
                continue;
            const auto plain =
                appearances.find("minecraft:" + name.substr(std::string("minecraft:hard_").size()));
            if (plain == appearances.end())
                continue;
            appearances[name] = plain->second;
            if (own == appearances.end() && noTexture > 0)
                noTexture--;
        }

        LoadBlockModels(perlinPackDir, textures);
        ScanBlockGeometry(perlinPackDir, vanillaRpRoot);
        if (fetchFails > 0)
            Log("blocks", "{} textures missing; continuing without them", fetchFails);
        lastFileMisses = 0;
        stallStreak = 0;
        BuildGlassVariants();
        AverageCarriedColours(textures);
        TintWaterAppearances(vanillaRpRoot);
        // Keep terrain tile indices stable and publish only after all item faces are available.
        // Resolving item faces can allocate tiles. Use the same sorted palette order
        // as terrain so the atlas does not depend on the hash table implementation.
        for (const auto& name : allNames) {
            if (auto it = appearances.find(name); it != appearances.end())
                builder.ResolveCarriedFaces(name, it->second);
        }
        complete = true;
        ready = true;
        {
            std::lock_guard lock(lookMutex);
            std::ranges::fill(localLook, nullptr);
            InvalidateCacheIdentity();
        }
        Log("blocks", "appearances: {} names, {} without vanilla textures, {} atlas tiles", allNames.size(),
            noTexture, nextTile);
        WriteBlockLog(allNames, appearances, nextTile, [this](int tile) {
            return TilePathOf(tile);
        });
        return true;
    }

}
