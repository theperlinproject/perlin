#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/blocks/AnimationFrame.hpp"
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
                for (const auto& [key, value] : data->object) {
                    const json::Value* tex = value.Find("textures");
                    if (!tex)
                        continue;
                    if (tex->IsArray() && !tex->array.empty())
                        tex = &tex->array[0];
                    if (tex->IsObject())
                        tex = tex->Find("path");
                    if (tex && tex->IsString())
                        pathByKey[key] = tex->string;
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
                for (const auto& [blockName, entry] : doc.object) {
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
                        faces["*"] = tex->string;
                    } else if (tex->IsObject()) {
                        for (const auto& [face, v] : tex->object)
                            if (v.IsString())
                                faces[face] = v.string;
                    }
                    if (!faces.empty())
                        legacyFaces[key] = std::move(faces);
                }
            }
        }

        void ScanTextureStems(const std::vector<std::string>& serverDirs, PathMap& stems) {
            for (const std::string& dir : serverDirs) {
                std::error_code ec;
                for (std::filesystem::recursive_directory_iterator
                         it(std::filesystem::path(dir) / "textures",
                            std::filesystem::directory_options::skip_permission_denied, ec),
                     end;
                     !ec && it != end; it.increment(ec)) {
                    if (!it->is_regular_file(ec))
                        continue;
                    std::string name = it->path().filename().string();
                    constexpr std::string_view kSet = ".texture_set.json";
                    std::string stem;
                    size_t extSize = 0;
                    if (name.size() > kSet.size() &&
                        name.compare(name.size() - kSet.size(), kSet.size(), kSet) == 0) {
                        stem = name.substr(0, name.size() - kSet.size());
                        extSize = kSet.size();
                    } else {
                        const std::string ext = it->path().extension().string();
                        if (ext != ".png" && ext != ".tga")
                            continue;
                        stem = it->path().stem().string();
                        extSize = ext.size();
                    }
                    std::string rel = std::filesystem::relative(it->path(), dir, ec).generic_string();
                    rel.resize(rel.size() - extSize);
                    stems.emplace(std::move(stem), std::move(rel));
                }
            }
        }
    }

    void BlockLibrary::BuildCustomContext(const std::string& vanillaRpRoot,
                                          const std::vector<std::string>& serverDirs,
                                          const std::string& ctxKey) {
        customCtx = CustomContext{};
        localTextureReads.Clear();
        customCtx.key = ctxKey;
        // Decode server images only when a block actually references them. A
        // large server pack may include hundreds of unrelated cosmetics and
        // decorative sheets; scanning them all eagerly delays the first frame.
        serverTextureReads.Clear();
        ReadServerTexturePaths(serverDirs, customCtx.pathByKey);
        ReadVanillaTexturePaths(vanillaRpRoot, customCtx.vanillaPathByKey);
        ReadLegacyFaces(serverDirs, customCtx.legacyFaces);
        ScanTextureStems(serverDirs, customCtx.stems);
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
        if (top < 0 && side < 0 && bottom < 0) {
            if (const BlockAppearance* base = FindVanillaBaseFor(def.name)) {
                BlockAppearance copy = *base;
                copy.cutout = def.cutout || base->cutout;
                StoreAppearance(def.name, std::move(copy));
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
        StoreAppearance(def.name, std::move(a));
    }

    bool BlockLibrary::ApplyCustom(const std::string& vanillaRpRoot, double budgetMs) {
        if (!ServerBlocks::Instance().Pending()) {

            serverTextureReads.Clear();
            localTextureReads.Clear();
            return false;
        }
        ServerBlocks& serverBlocks = ServerBlocks::Instance();
        std::vector<CustomBlockDef> defs = serverBlocks.Take();

        const std::vector<std::string> serverDirs = serverPacks.Directories();
        std::string ctxKey = vanillaRpRoot;
        for (const std::string& dir : serverDirs)
            ctxKey += "|" + dir;
        if (customCtx.key != ctxKey)
            BuildCustomContext(vanillaRpRoot, serverDirs, ctxKey);
        const auto& stems = customCtx.stems;
        bool any = false;
        const BlockGeometry::FetchFn fetchGeometry = [this, &stems](const std::string& p,
                                                                    const std::string& root) {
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
        const auto buildStart = std::chrono::steady_clock::now();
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
                    defs.begin() + static_cast<std::ptrdiff_t>(defIndex), defs.end()));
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
