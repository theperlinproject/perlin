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
#include "world/level/block/Blocks.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/TextureStems.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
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
    namespace {
        std::string AfterColon(const std::string& s) {
            const size_t c = s.find(':');
            return c == std::string::npos ? s : s.substr(c + 1);
        }

        using PathMap = std::unordered_map<std::string, std::string>;

        void ReadServerTexturePaths(const std::vector<std::string>& dirs, PathMap& pathByKey) {
            for (const std::string& dir : dirs) {
                std::string text;
                {
                    std::string contents;
                    if (!file::Read(dir + "/textures/terrain_texture.json", contents))
                        continue;
                    text = contents;
                }
                json::Value doc;
                std::string error;
                if (!json::Value::Parse(text, doc, error))
                    continue;
                const json::Value* data = doc.Find("texture_data");
                if (!data || !data->IsObject())
                    continue;
                for (const auto& [key, value] : data->ObjectOrEmpty()) {
                    const json::Value* tex = value.Find("textures");
                    if (!tex)
                        continue;
                    if (tex->IsArray() && !tex->ArrayOrEmpty().empty())
                        tex = &tex->ArrayOrEmpty()[0];
                    if (tex->IsObject())
                        tex = tex->Find("path");
                    if (tex && tex->IsString())
                        pathByKey[key] = tex->StringOrEmpty();
                }
            }
        }

        void ReadVanillaTexturePaths(const std::string& vanillaRpRoot, PathMap& vanillaPathByKey) {
            {
                std::string terrainText;
                if (file::Read(vanillaRpRoot + "/textures/terrain_texture.json", terrainText)) {
                    if (const auto doc = json::Document::Parse(terrainText, true))
                        for (const auto member : doc->root()["texture_data"].members()) {
                            json::View tex = member.value["textures"];
                            if (tex.isArray())
                                tex = tex[static_cast<size_t>(0)];
                            if (tex.isObject())
                                tex = tex["path"];
                            if (tex.isString())
                                vanillaPathByKey.emplace(member.key, tex.str());
                        }
                }
            }
        }

        void
        ReadLegacyFaces(const std::vector<std::string>& serverDirs,
                        std::unordered_map<std::string, std::map<std::string, std::string>>& legacyFaces) {
            for (const std::string& dir : serverDirs) {
                std::string contents;
                if (!file::Read(dir + "/blocks.json", contents))
                    continue;
                json::Value doc;
                std::string error;
                if (!json::Value::Parse(contents, doc, error) || !doc.IsObject())
                    continue;
                for (const auto& [blockName, entry] : doc.ObjectOrEmpty()) {
                    if (!entry.IsObject())
                        continue;
                    const json::Value* tex = entry.Find("textures");
                    if (!tex)
                        continue;
                    std::string key = blockName;
                    if (!key.contains(':'))
                        key = "minecraft:" + key;
                    std::map<std::string, std::string> faces;
                    if (tex->IsString()) {
                        faces["*"] = tex->StringOrEmpty();
                    } else if (tex->IsObject()) {
                        for (const auto& [face, v] : tex->ObjectOrEmpty())
                            if (v.IsString())
                                faces[face] = v.StringOrEmpty();
                    }
                    if (!faces.empty())
                        legacyFaces[key] = std::move(faces);
                }
            }
        }

        void ScanTextureStems(const std::vector<std::string>& serverDirs, PathMap& stems) {
            for (const std::string& dir : serverDirs) {
                const size_t inside = texture_stems::InsideStart(dir);
                std::error_code ec;
                for (std::filesystem::recursive_directory_iterator
                         it(std::filesystem::path(dir) / "textures",
                            std::filesystem::directory_options::skip_permission_denied, ec),
                     end;
                     !ec && it != end; it.increment(ec)) {
                    if (!it->is_regular_file(ec))
                        continue;
                    std::string path = it->path().generic_string();
                    const size_t name = path.rfind('/') + 1;
                    const size_t ending = texture_stems::EndingLength(std::string_view(path).substr(name));
                    if (!ending)
                        continue;
                    path.resize(path.size() - ending);
                    stems.try_emplace(path.substr(name), path, inside);
                }
            }
        }
    }

    std::string BlockLibrary::CustomContextKey(const std::string& vanillaRpRoot,
                                               const std::vector<std::string>& serverDirs) {
        std::string key = vanillaRpRoot;
        for (const std::string& dir : serverDirs)
            key += "|" + dir;
        return key;
    }

    BlockLibrary::CustomContext BlockLibrary::ReadCustomContext(const std::string& vanillaRpRoot,
                                                                const std::vector<std::string>& serverDirs,
                                                                std::string key) {
        CustomContext context;
        context.key = std::move(key);
        ReadServerTexturePaths(serverDirs, context.pathByKey);
        for (const auto& dir : serverDirs) {
            const auto doc =
                json::Document::Parse(file::Read(dir + "/textures/flipbook_textures.json"), true);
            if (!doc)
                continue;
            for (const auto def : doc->root().items()) {
                auto animation = ParseFlipbook(def);
                if (!animation.atlasTile.empty() && !animation.path.empty())
                    context.flipbooks.insert_or_assign(animation.atlasTile, std::move(animation));
            }
        }
        ReadVanillaTexturePaths(vanillaRpRoot, context.vanillaPathByKey);
        ReadLegacyFaces(serverDirs, context.legacyFaces);
        ScanTextureStems(serverDirs, context.stems);
        return context;
    }

    void BlockLibrary::UseCustomContext(CustomContext context) {
        customCtx = std::move(context);
        localTextureReads.Clear();
        // Decode server images only when a block actually references them. A
        // large server pack may include hundreds of unrelated cosmetics and
        // decorative sheets; scanning them all eagerly delays the first frame.
        serverTextureReads.Clear();
        serverTextureIndex.Clear();
        texturePackDirsValid = false;
    }

    bool BlockLibrary::PrepareCustom(const std::string& vanillaRpRoot) {
        if (customCtxJob.valid()) {
            if (customCtxJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return false;
            UseCustomContext(customCtxJob.get());
        }
        std::vector<std::string> dirs = serverPacks.Directories();
        std::string key = CustomContextKey(vanillaRpRoot, dirs);
        if (customCtx.key == key)
            return true;
        customCtxJob = std::async(std::launch::async,
                                  [vanillaRpRoot, dirs = std::move(dirs), key = std::move(key)]() mutable {
                                      return ReadCustomContext(vanillaRpRoot, dirs, std::move(key));
                                  });
        return false;
    }

    int BlockLibrary::FetchCustomAnimation(const std::string& atlasTile, const std::string& path,
                                           const std::string& root) {
        const auto found = customCtx.flipbooks.find(atlasTile);
        if (found == customCtx.flipbooks.end())
            return 0;
        auto animation = found->second;
        // A geometry sheet can supply several independently cropped tiles of this animation.
        animation.atlasTile = "server:" + atlasTile;
        if (const auto hash = path.find('#'); hash != std::string::npos) {
            animation.path += path.substr(hash);
            animation.atlasTile += path.substr(hash);
        }
        return FetchTile(animation.path, root, &animation);
    }

    int BlockLibrary::ResolveCustomFace(const CustomBlockDef& def,
                                        const std::map<std::string, std::string>& faceTex,
                                        std::initializer_list<const char*> faces, std::string& pathOut,
                                        const std::string& vanillaRpRoot) {
        for (const char* face : faces) {
            const auto f = faceTex.find(face);
            if (f == faceTex.end())
                continue;
            const auto p = customCtx.pathByKey.find(f->second);
            const auto v = customCtx.vanillaPathByKey.find(f->second);
            const std::string path = p != customCtx.pathByKey.end()          ? p->second
                                     : v != customCtx.vanillaPathByKey.end() ? v->second
                                                                             : "textures/blocks/" + f->second;
            pathOut = path;
            if (const int tile = FetchCustomAnimation(f->second, path, vanillaRpRoot))
                return tile;
            return FetchOrSynth(path, vanillaRpRoot, def.name + "/" + f->second, customCtx.stems);
        }
        return -1;
    }

    const BlockAppearance* BlockLibrary::FindVanillaBaseFor(const std::string& blockName) const {
        const std::string shortName = AfterColon(blockName);
        static const char* const kSuffixes[] = {"_double_slab", "_stairs", "_slab",
                                                "_wall",        "_fence",  "_pillar"};
        for (const char* suffix : kSuffixes) {
            const size_t n = std::strlen(suffix);
            if (shortName.size() <= n || shortName.compare(shortName.size() - n, n, suffix) != 0)
                continue;
            const std::string stem = shortName.substr(0, shortName.size() - n);
            for (const std::string& candidate : {stem, stem + "_planks", stem + "s", stem + "_block"}) {
                const auto found = appearances.find("minecraft:" + candidate);
                if (found != appearances.end() && found->second.shape == BlockAppearance::Shape::Cube &&
                    (found->second.top | found->second.side | found->second.bottom) != 0)
                    return &found->second;
            }
            break;
        }
        return nullptr;
    }

    void BlockLibrary::StoreAppearance(const std::string& blockName, BlockAppearance appearance) {
        std::lock_guard<std::mutex> lock(lookMutex);
        appearances[blockName] = std::move(appearance);
    }

    void BlockLibrary::StoreCustomAppearance(const std::string& blockName, BlockAppearance appearance) {
        // The game shows a server block without geometry of its own as a full cube.
        appearance.carriedFaces = {};
        if (!geometry.Has(blockName)) {
            const auto side = [&](int i) {
                return appearance.sideTile[i] ? appearance.sideTile[i] : appearance.side;
            };
            appearance.carriedFaces = {appearance.bottom, appearance.top, side(3), side(2), side(1), side(0)};
        }
        StoreAppearance(blockName, std::move(appearance));
    }

    void BlockLibrary::AddCustomAppearance(const CustomBlockDef& def, const std::string& vanillaRpRoot) {
        std::map<std::string, std::string> faceTex = def.faceTexture;
        if (faceTex.empty())
            if (const auto legacy = customCtx.legacyFaces.find(def.name);
                legacy != customCtx.legacyFaces.end())
                faceTex = legacy->second;
        const auto resolve = [&](std::initializer_list<const char*> faces, std::string& pathOut) {
            return ResolveCustomFace(def, faceTex, faces, pathOut, vanillaRpRoot);
        };
        std::string pTop, pSide, pBottom;
        int top = resolve({"up", "*"}, pTop);
        int side = resolve({"side", "north", "south", "east", "west", "*"}, pSide);
        int bottom = resolve({"down", "*"}, pBottom);
        // A model of its own names its materials after the parts of the model, not after the faces.
        if (top < 0 && side < 0 && bottom < 0 && !faceTex.empty()) {
            auto pick = faceTex.find("small");
            if (pick == faceTex.end())
                pick = faceTex.begin();
            std::string path;
            const std::map<std::string, std::string> fallback{{"*", pick->second}};
            if (const int tile = ResolveCustomFace(def, fallback, {"*"}, path, vanillaRpRoot); tile > 0) {
                top = bottom = side = tile;
                pTop = pBottom = pSide = path;
            }
        }
        if (top < 0 && side < 0 && bottom < 0) {
            if (const BlockAppearance* base = FindVanillaBaseFor(def.name)) {
                BlockAppearance copy = *base;
                copy.cutout = def.cutout || base->cutout;
                StoreCustomAppearance(def.name, std::move(copy));
                return;
            }
            const std::string guess = "textures/blocks/" + AfterColon(def.name);
            side = FetchOrSynth(guess, vanillaRpRoot, def.name, customCtx.stems);
            pSide = guess;
        }
        if (side < 0)
            side = top >= 0 ? top : bottom;
        if (top < 0)
            top = side;
        if (bottom < 0)
            bottom = side;
        BlockAppearance a;
        static constexpr const char* kFaces[4] = {"east", "west", "south", "north"};
        for (int i = 0; i < 4; i++) {
            std::string unusedPath;
            if (faceTex.contains(kFaces[i])) {
                const int t = resolve({kFaces[i]}, unusedPath);
                if (t > 0 && t != side)
                    a.sideTile[i] = t;
            }
        }
        a.top = top;
        a.side = side;
        a.bottom = bottom;
        a.texTop = pTop.empty() ? pSide : pTop;
        a.texSide = pSide;
        a.texBottom = pBottom.empty() ? pSide : pBottom;
        a.cutout = def.cutout;
        StoreCustomAppearance(def.name, std::move(a));
    }

    bool BlockLibrary::ApplyCustom(const std::string& vanillaRpRoot, double budgetMs) {
        if (!ServerBlocks::Instance().Pending()) {

            serverTextureReads.Clear();
            serverTextureIndex.Clear();
            texturePackDirsValid = false;
            localTextureReads.Clear();
            return false;
        }
        const auto buildStart = std::chrono::steady_clock::now();
        ServerBlocks& serverBlocks = ServerBlocks::Instance();
        std::vector<CustomBlockDef> defs = serverBlocks.Take();

        const std::vector<std::string> serverDirs = serverPacks.Directories();
        if (std::string key = CustomContextKey(vanillaRpRoot, serverDirs); customCtx.key != key)
            UseCustomContext(ReadCustomContext(vanillaRpRoot, serverDirs, std::move(key)));
        const auto& stems = customCtx.stems;
        bool any = false;
        const BlockGeometry::FetchFn fetchGeometry =
            [this, &stems](const BlockGeometry::MaterialTexture& texture, const std::string& root) {
                const auto& p = texture.path;
                if (const int tile = FetchCustomAnimation(texture.atlasTile, p, root))
                    return tile;
                fetchingGeometry = true;
                int tile = FetchTile(p, root);
                if (tile == 0) {
                    const size_t hash = p.find('#');
                    const std::string base = p.substr(0, hash),
                                      cell = hash == std::string::npos ? "" : p.substr(hash);
                    const size_t slash = base.find_last_of('/');
                    const auto found = stems.find(slash == std::string::npos ? base : base.substr(slash + 1));
                    if (found != stems.end())
                        tile = FetchTile(found->second + cell, root);
                }
                fetchingGeometry = false;
                return tile;
            };

        const auto isSlabSheet = [](const CustomBlockDef& d) {
            const std::string shortName = AfterColon(d.name);
            return d.json.contains(".slab.") || (shortName.size() > 5 && shortName.ends_with("_slab"));
        };
        const size_t slabCount =
            static_cast<size_t>(std::stable_partition(defs.begin(), defs.end(), isSlabSheet) - defs.begin());
        customBuildTotal.store(static_cast<int>(defs.size()));
        customBuildDone.store(0);
        for (size_t defIndex = 0; defIndex < defs.size(); defIndex++) {
            customBuildDone.store(static_cast<int>(defIndex), std::memory_order_relaxed);

            if (budgetMs > 0 && defIndex > 0 &&
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - buildStart)
                        .count() > budgetMs) {
                ServerBlocks::Instance().Return(std::vector<CustomBlockDef>(
                    std::make_move_iterator(defs.begin() + static_cast<std::ptrdiff_t>(defIndex)),
                    std::make_move_iterator(defs.end())));
                defs.resize(defIndex);
                break;
            }
            const CustomBlockDef& def = defs[defIndex];
            if (defIndex == slabCount && slabCount > 0)
                geometry.CutCustomSheets(vanillaRpRoot, fetchGeometry);
            if (!def.json.empty())
                geometry.AddCustom(def.name, def.json, serverDirs, vanillaRpRoot, fetchGeometry);
            AddCustomAppearance(def, vanillaRpRoot);
            any = true;
        }
        for (const CustomBlockDef& def : defs)
            ServerBlocks::Instance().MarkBuilt(def.name);
        customBuildTotal.store(0);
        customBuildDone.store(0);
        if (any) {
            geometry.CutCustomSheets(vanillaRpRoot, fetchGeometry);
            InvalidateCacheIdentity();
        }
        // Final sheet extraction still needs the decoded sources. Release them
        // only after cutting, and retain them across budgeted build slices.
        if (!ServerBlocks::Instance().Pending()) {
            serverTextureReads.Clear();
            serverTextureIndex.Clear();
            texturePackDirsValid = false;
            localTextureReads.Clear();
        }
        Log("blocks", "custom blocks built: {} definitions, {} atlas tiles in total, {} ms", defs.size(),
            TilesLoaded(),
            static_cast<int>(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - buildStart)
                    .count()));
        return any;
    }

}
