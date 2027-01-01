#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/systems/hud/DialFrames.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/resources/PlayerHeadTextures.hpp"
#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/sprites/TrimTexture.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ItemVisualDefinition.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/text/McFont.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/blocks/ScaffoldingModel.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/TextureStems.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <glm/glm.hpp>
#include <cctype>
#include <iostream>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <unordered_set>
#include "util/Log.hpp"
#include "util/Strings.hpp"
#include "util/FileIo.hpp"

namespace fs = std::filesystem;

namespace perlin::ui {
    namespace {
        void Multiply(std::vector<uint8_t>& rgba, float r, float g, float b) {
            for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
                rgba[i] = static_cast<uint8_t>(std::clamp(rgba[i] * r, 0.0f, 255.0f));
                rgba[i + 1] = static_cast<uint8_t>(std::clamp(rgba[i + 1] * g, 0.0f, 255.0f));
                rgba[i + 2] = static_cast<uint8_t>(std::clamp(rgba[i + 2] * b, 0.0f, 255.0f));
            }
        }
    }

    void UiAssets::BuildStemIndex() {
        stemIndexBuilt = true;
        stemIndex.clear();
        packIcons.clear();
        namespace fs = std::filesystem;
        const auto dirs = serverPacks.Directories();
        for (auto layer = dirs.rbegin(); layer != dirs.rend(); ++layer) {
            const auto& dir = *layer;
            ReadPackIcons(dir);
            const size_t inside = texture_stems::InsideStart(dir);
            // Scan textures/items before textures/ so flat item icons win over block UV sheets
            // sharing the same stem (e.g. candles).
            const fs::path roots[2] = {fs::path(dir) / "textures" / "items", fs::path(dir) / "textures"};
            for (const fs::path& base : roots) {
                std::error_code ec;
                for (fs::recursive_directory_iterator
                         it(base, fs::directory_options::skip_permission_denied, ec),
                     end;
                     !ec && it != end; it.increment(ec)) {
                    if (!it->is_regular_file(ec))
                        continue;
                    const std::string path = it->path().generic_string();
                    const std::string_view name = std::string_view(path).substr(path.rfind('/') + 1);
                    const size_t ending = texture_stems::EndingLength(name);
                    if (!ending)
                        continue;
                    std::string rel = it->is_symlink(ec) ? fs::relative(it->path(), dir, ec).generic_string()
                                                         : path.substr(inside);
                    if (ec || rel.size() < ending)
                        continue;
                    rel.resize(rel.size() - ending);
                    stemIndex.emplace(name.substr(0, name.size() - ending), std::move(rel));
                }
            }
        }
    }

    std::string UiAssets::FindByStem(const std::string& stem) {
        if (!stemIndexBuilt)
            BuildStemIndex();
        const auto it = stemIndex.find(stem);
        return it == stemIndex.end() ? std::string() : it->second;
    }

    void UiAssets::ReadPackIcons(const std::string& pack) {
        std::error_code ec;
        for (fs::recursive_directory_iterator
                 it(fs::path(pack) / "items", fs::directory_options::skip_permission_denied, ec),
             end;
             !ec && it != end; it.increment(ec)) {
            std::string text, error;
            json::Value document;
            if (it->path().extension() != ".json" || !file::Read(it->path(), text) ||
                !json::Value::Parse(text, document, error))
                continue;
            const json::Value* item = document.Find("minecraft:item");
            const json::Value* description = item ? item->Find("description") : nullptr;
            const json::Value* id = description ? description->Find("identifier") : nullptr;
            const json::Value* components = item ? item->Find("components") : nullptr;
            std::string icon = itemvisual::IconKey(components ? components->Find("minecraft:icon") : nullptr);
            if (id && !icon.empty())
                packIcons.emplace(id->StringOrEmpty(), std::move(icon));
        }
    }

    std::string UiAssets::PackIcon(const std::string& id) {
        if (!stemIndexBuilt)
            BuildStemIndex();
        const auto it = packIcons.find(id);
        return it == packIcons.end() ? std::string() : it->second;
    }

    namespace {
        void MakeGenericIcon(const std::string& name, ItemSprite& out) {
            uint32_t h = 2166136261u;
            for (char c : name)
                h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
            const float hue = static_cast<float>(h % 360) / 60.0f;
            const auto channel = [&](float n) {
                const float k = std::fmod(n + hue, 6.0f);
                return 0.35f + 0.45f * (1.0f - std::max(0.0f, std::min({k, 4.0f - k, 1.0f})));
            };
            const float r = channel(5.0f), g = channel(3.0f), b = channel(1.0f);
            out.w = out.h = 16;
            out.rgba.assign(16 * 16 * 4, 0);
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) {
                    const int dx = std::abs(x * 2 - 15), dy = std::abs(y * 2 - 15);
                    const int d = (dx + dy) / 2;
                    if (d > 7)
                        continue;
                    const bool edge = d == 7;
                    const float shade =
                        edge ? 0.45f : (y < 8 ? 1.15f : 0.85f) - 0.02f * static_cast<float>(d);
                    uint8_t* px = &out.rgba[static_cast<size_t>(y * 16 + x) * 4];
                    px[0] = static_cast<uint8_t>(std::min(1.0f, r * shade) * 255.0f);
                    px[1] = static_cast<uint8_t>(std::min(1.0f, g * shade) * 255.0f);
                    px[2] = static_cast<uint8_t>(std::min(1.0f, b * shade) * 255.0f);
                    px[3] = 255;
                }
            out.ok = true;
            out.generic = true;
        }
    }

    bool UiAssets::BlocksReady(std::string_view itemKey) {
        if (itemvisual::FromServer(itemKey) && serverBlocks.Pending())
            return false;
        std::lock_guard lock(mutex);
        return blocks && blocks->Ready();
    }

    const BlockAppearance* UiAssets::CubeItem(const std::string& id) const {
        CustomItemDef item;
        if (!itemvisual::FromServer(id) || !blocks || !blocks->Ready() ||
            (serverBlocks.Item(id, item) && !item.icon.empty()))
            return nullptr;
        const auto* block = blocks->LookByName(id);
        return block && block->carriedFaces[0] ? block : nullptr;
    }

    namespace {
        // Java's item grass colour: GrassColor.get(0.5, 1.0) from colormap/grass.png.
        constexpr uint32_t kJavaItemGrass = 0x7CBD6B;

        // The constant / grass "tints" of Java's items/*.json for the plant items (0: untinted).
        uint32_t JavaItemTint(std::string_view name) {
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            if (name == "spruce_leaves")
                return 0x619961;
            if (name == "birch_leaves")
                return 0x80A755;
            if (name == "mangrove_leaves")
                return 0x92C648;
            if (name == "oak_leaves" || name == "jungle_leaves" || name == "acacia_leaves" ||
                name == "dark_oak_leaves" || name == "vine")
                return 0x48B518;
            if (name == "lily_pad" || name == "waterlily")
                return 0x71C35C;
            if (name == "short_grass" || name == "tallgrass" || name == "fern" || name == "large_fern" ||
                name == "tall_grass" || name == "grass_block" || name == "grass" || name == "bush")
                return kJavaItemGrass;
            return 0;
        }
    }

    const ItemSprite* UiAssets::Item(const std::string& key) {
        std::lock_guard lock(mutex);
        if (itemTableLoaded && itemTableGeneration != serverPacks.Generation()) {
            items.clear();
            itemTextures.clear();
            itemTableLoaded = false;
            stemIndexBuilt = false;
        }
        auto it = items.find(key);
        if (it != items.end()) {

            if (blocks && blocks->Ready() && unbuiltIcons.contains(key) &&
                blocks->LookByName(itemvisual::BlockAppearanceKey(key)) != nullptr) {
                unbuiltIcons.erase(key);
                items.erase(it);
                it = items.end();
            }
        }
        if (it != items.end())
            return it->second.ok ? &it->second : nullptr;
        ItemSprite sprite;
        const size_t idEnd = key.find_first_of(";@!#");
        const std::string id = key.substr(0, idEnd);
        const int aux =
            idEnd != std::string::npos && key[idEnd] == ';' ? std::atoi(key.c_str() + idEnd + 1) : 0;
        const size_t atAt = key.find('@');
        const int64_t dye = atAt == std::string::npos
                                ? -1
                                : static_cast<int64_t>(std::strtoul(key.c_str() + atAt + 1, nullptr, 10));
        std::string name = std::string(str::StripAnyNamespace(id));
        if (name == "tallgrass")
            name = "short_grass";

        if (const size_t dialAt = key.find("!d"); dialAt != std::string::npos) {
            const int count = DialFrameCount(id);
            Texture atlas;
            if (count > 0 && FindImage(std::string(DialAtlas(id)), atlas) && atlas.width > 0 &&
                atlas.height >= atlas.width &&
                atlas.pixels.size() >= static_cast<size_t>(atlas.width) * atlas.height * 4) {
                const int frames = atlas.height / atlas.width;
                const int wanted = std::clamp(std::atoi(key.c_str() + dialAt + 2), 0, count - 1);
                const int frame = std::clamp(wanted * frames / count, 0, frames - 1);
                const size_t frameBytes = static_cast<size_t>(atlas.width) * atlas.width * 4;
                sprite.ok = true;
                sprite.w = sprite.h = atlas.width;
                sprite.rgba.assign(atlas.pixels.begin() + static_cast<std::ptrdiff_t>(frameBytes * frame),
                                   atlas.pixels.begin() +
                                       static_cast<std::ptrdiff_t>(frameBytes * (frame + 1)));
                auto inserted = items.emplace(key, std::move(sprite)).first;
                return &inserted->second;
            }
        }

        CustomItemDef custom;
        const bool customItem = serverBlocks.Item(id, custom);
        const bool customId = itemvisual::FromServer(id);
        bool flat = false;
        if (customId) {
            for (const auto& icon : itemvisual::IconCandidates(id, custom.icon)) {
                // FlatSprite normally also tries the short name. Do not let
                // that fallback mask a valid namespaced atlas key.
                if (FlatSprite(icon, aux, sprite, dye, icon)) {
                    flat = true;
                    break;
                }
            }
            if (!flat && custom.icon.empty() && !CubeItem(id))
                if (const std::string icon = PackIcon(id); !icon.empty())
                    flat = FlatSprite(icon, aux, sprite, dye, icon);
        } else {
            // A loaded crossbow shows its arrow or its rocket.
            constexpr std::string_view loadedTag = "!loaded=";
            if (const size_t loadedAt = key.find(loadedTag); loadedAt != std::string::npos) {
                const bool rocket = key.compare(loadedAt + loadedTag.size(), 6, "rocket") == 0;
                LoadItemTextureTable();
                const auto frames = itemTextures.find("crossbow_pulling");
                const size_t frame = rocket ? 4 : 3;
                if (frames != itemTextures.end() && frame < frames->second.size())
                    flat = FlatSprite(name, 0, sprite, dye, frames->second[frame]);
                else
                    flat = FlatSprite(rocket ? "crossbow_firework" : "crossbow_arrow", 0, sprite, dye);
            }
            if (!flat)
                flat = FlatSprite(name, aux, sprite, dye);
        }
        constexpr std::string_view trimTag = "!trim=";
        if (const size_t trimAt = key.find(trimTag); flat && trimAt != std::string::npos)
            if (const std::string mark = IconTrim(id); !mark.empty()) {
                const size_t from = trimAt + trimTag.size();
                Texture icon{.width = sprite.w, .height = sprite.h, .pixels = std::move(sprite.rgba)};
                PaintTrim(icon, mark, std::string_view(key).substr(from, key.find('!', from) - from),
                          [&](const std::string& path, Texture& out) {
                              return FindImage(path, out);
                          });
                sprite.w = icon.width;
                sprite.h = icon.height;
                sprite.rgba = std::move(icon.pixels);
                sprite.frames.reset();
            }
        if (!flat && !customItem && (!id.contains(':') || id.starts_with("minecraft:"))) {
            const char* path = ui::FlatBlockItemTexture(name);
            Texture texture;
            if (path && FindImage(path, texture)) {
                if (texture.animation)
                    TakeFirstFrame(texture);
                sprite.frames = texture.frames;
                sprite.ok = true;
                sprite.w = texture.width;
                sprite.h = texture.height;
                sprite.rgba = std::move(texture.pixels);
                flat = true;
            }
        }
        // The file named after a cube block is one of its faces, not an item icon.
        if (!flat && !CubeItem(id)) {
            std::vector<std::string> stems;
            if (customId)
                stems = itemvisual::IconCandidates(id, custom.icon);
            else
                stems.push_back(name);
            if (customItem && !custom.icon.empty()) {
                const size_t slash = custom.icon.find_last_of('/');
                if (slash != std::string::npos)
                    stems.push_back(custom.icon.substr(slash + 1));
            }
            for (const std::string& stem : stems) {
                const std::string rel = FindByStem(stem);
                Texture t;
                if (!rel.empty() && FindImage(rel, t) && t.width > 0) {
                    sprite.ok = true;
                    sprite.w = t.width;
                    sprite.h = t.height;
                    sprite.rgba = std::move(t.pixels);
                    flat = true;
                    break;
                }
            }
        }
        std::string blockIcon = itemvisual::FallbackBlock(id, custom.blockIcon);
        if (!flat && customId && blockIcon.empty()) {
            const size_t hashAt = key.find('#');
            if (hashAt != std::string::npos) {
                const auto hash = static_cast<int32_t>(std::strtoul(key.c_str() + hashAt + 1, nullptr, 10));
                if (blocks) {
                    const auto block = blocks->RuntimeBlockName(hash);
                    if (block != "minecraft:air")
                        blockIcon = block;
                }
            }
        }
        if (!flat && blocks && blocks->Ready()) {
            const BlockAppearance* a = blocks->LookByName(itemvisual::BlockAppearanceKey(id));
            if (!a && !blockIcon.empty())
                a = blocks->LookByName(blockIcon);
            if (!a)
                a = blocks->LookByName("minecraft:" + name);
            if (a) {
                const int px = BlockLibrary::TilePx();
                sprite.tile = px;
                sprite.fromBlock = true;
                const bool cube =
                    a->shape == BlockAppearance::Shape::Cube || a->shape == BlockAppearance::Shape::Wall;
                std::vector<uint8_t> top, side;
                if (blocks->TilePixels(a->top, top) && blocks->TilePixels(a->side, side)) {
                    float tr = a->tintR, tg = a->tintG, tb = a->tintB;
                    const bool unsetTint = tr >= 0.999f && tg >= 0.999f && tb >= 0.999f;
                    bool tintTop = a->tintTop, tintSide = a->tintSide;
                    // Java's item tints (items/*.json "tints"): constant foliage colours and the grass colour
                    // at temperature 0.5 / downfall 1.0. Such items take the pack's grey texture times the
                    // Java colour, not Bedrock's pre-coloured "carried" texture.
                    bool javaTint = false;
                    if (unsetTint) {
                        auto set = [&](uint32_t rgb) {
                            tr = ((rgb >> 16) & 255) / 255.0f;
                            tg = ((rgb >> 8) & 255) / 255.0f;
                            tb = (rgb & 255) / 255.0f;
                        };
                        if (const uint32_t java = JavaItemTint(name)) {
                            set(java);
                            tintTop = tintSide = javaTint = true;
                        } else if (a->overlayTile != 0) {
                            set(kJavaItemGrass);
                            tintTop = true;
                        }
                    }
                    if (tintTop)
                        Multiply(top, tr, tg, tb);
                    if (a->overlayTile != 0) {
                        std::vector<uint8_t> ov;
                        if (blocks->TilePixels(a->overlayTile, ov) && ov.size() == side.size()) {
                            if (unsetTint)
                                Multiply(ov, tr, tg, tb);
                            else
                                Multiply(ov, a->tintR, a->tintG, a->tintB);
                            for (size_t i = 0; i + 3 < ov.size(); i += 4) {
                                const float al = ov[i + 3] / 255.0f;
                                if (al <= 0)
                                    continue;
                                for (int c = 0; c < 3; c++)
                                    side[i + c] =
                                        static_cast<uint8_t>(side[i + c] * (1 - al) + ov[i + c] * al);
                                side[i + 3] = 255;
                            }
                        }
                        tintSide = false;
                    }
                    bool carriedUsed = false;
                    if (!a->carriedTex.empty() && !javaTint) {
                        Texture carried;
                        if (FindImage(a->carriedTex, carried) && carried.width == px &&
                            carried.height == px) {
                            side = carried.pixels;
                            carriedUsed = true;
                            if (a->hasCarriedRGB)
                                Multiply(side, a->carriedR, a->carriedG, a->carriedB);
                        }
                    }
                    if (!carriedUsed && tintSide)
                        Multiply(side, tr, tg, tb);
                    if (cube) {
                        sprite.ok = true;
                        sprite.block = true;
                        sprite.top = std::move(top);
                        sprite.left = side;
                        sprite.right = std::move(side);
                    } else {
                        // Each face was tinted once above. The inventory sprite is the carried texture when
                        // the pack has one; Java-tinted plants and flat blocks (rails, lily pad) use the top
                        // (a double plant's "up" is its flower/top half, as Java's item); others the side.
                        sprite.ok = true;
                        sprite.block = false;
                        sprite.w = sprite.h = px;
                        const bool useTop =
                            javaTint || (a->shape == BlockAppearance::Shape::Flat && !carriedUsed);
                        sprite.rgba = useTop ? std::move(top) : std::move(side);
                    }
                }
            }
        }
        if (!sprite.ok && blockIcon == "minecraft:tnt") {
            // The block atlas may still be building on the first inventory frame.
            // Prefer real TNT faces from the active pack to a generic placeholder.
            Texture top, side;
            if (FindImage("textures/blocks/tnt_top", top) && FindImage("textures/blocks/tnt_side", side) &&
                top.width > 0 && top.width == top.height && top.width == side.width &&
                side.width == side.height) {
                sprite.ok = sprite.block = sprite.fromBlock = true;
                sprite.tile = top.width;
                sprite.top = std::move(top.pixels);
                sprite.left = side.pixels;
                sprite.right = std::move(side.pixels);
            }
        }
        if (!sprite.ok) {
            static std::unordered_set<std::string> reported;
            if (blocks && blocks->Ready() && reported.insert(id).second)
                Log("items", "no texture found for {}{}, using a generic icon", id,
                    (customItem ? " (icon '" + custom.icon + "')" : std::string()));
            MakeGenericIcon(id, sprite);
            if (itemvisual::RetryGenericIcon(id, blocks && blocks->Ready()))
                unbuiltIcons.insert(key);
        }
        // An icon found before the server's block was built is looked up again afterwards.
        if (customId && !(blocks && blocks->LookByName(itemvisual::BlockAppearanceKey(id))))
            unbuiltIcons.insert(key);
        auto inserted = items.emplace(key, std::move(sprite)).first;
        return &inserted->second;
    }

    void UiAssets::ClearItemCache() {
        std::lock_guard lock(mutex);
        items.clear();
        itemTextures.clear();
        sidecars.clear();
        sizeCache.clear();
        preparedImages.clear();
        givenImages.clear();
        stemIndex.clear();
        packIcons.clear();
        stemIndexBuilt = false;
        itemTableLoaded = false;
        generation++;
    }

    void UiAssets::ClearLevelCache() {
        ClearItemCache();
        std::lock_guard lock(mutex);

        std::erase_if(heads, [](const auto& entry) {
            return !entry.first.starts_with("fs:");
        });
        lang.clear();
        langLoaded = false;
    }

    bool UiAssets::HasHead(const std::string& key) {
        std::lock_guard lock(mutex);
        return heads.contains(key);
    }
    void UiAssets::SetHead(const std::string& key, Texture head) {
        std::lock_guard lock(mutex);
        heads[key] = std::move(head);
    }
    void UiAssets::EraseHead(const std::string& key) {
        std::lock_guard lock(mutex);
        heads.erase(key);
    }
    bool UiAssets::Head(const std::string& key, Texture& out) {
        std::lock_guard lock(mutex);
        const auto it = heads.find(key);
        if (it == heads.end())
            return false;
        out = it->second;
        return true;
    }

    namespace {
        void CenterIconPixels(Texture& t) {
            if (t.width <= 0 || t.height <= 0 ||
                t.pixels.size() < static_cast<size_t>(t.width) * t.height * 4)
                return;
            int x0 = t.width, x1 = -1, y0 = t.height, y1 = -1;
            for (int y = 0; y < t.height; y++)
                for (int x = 0; x < t.width; x++)
                    if (t.pixels[(static_cast<size_t>(y) * t.width + x) * 4 + 3] > 8) {
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
            if (x1 < 0)
                return;
            const int dx = (t.width - 1 - x1 - x0) / 2, dy = (t.height - 1 - y1 - y0) / 2;
            if (dx == 0 && dy == 0)
                return;
            std::vector<uint8_t> shifted(t.pixels.size(), 0);
            for (int y = 0; y < t.height; y++)
                for (int x = 0; x < t.width; x++) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= t.width || ny >= t.height)
                        continue;
                    std::copy_n(&t.pixels[(static_cast<size_t>(y) * t.width + x) * 4], 4,
                                &shifted[(static_cast<size_t>(ny) * t.width + nx) * 4]);
                }
            t.pixels = std::move(shifted);
        }

        // What Bedrock draws for a block item in place of Java's model. Empty without a shape of its own.
        std::vector<ModelQuad> BedrockItemQuads(std::string_view name, const BlockAppearance& look) {
            if (str::StripAnyNamespace(name) == "scaffolding")
                return scaffolding::ItemModel(look);
            return BlockGeometry::CarriedCube(look.carriedFaces);
        }

        bool IsWholeCube(const std::vector<const ModelQuad*>& quads) {
            for (const ModelQuad* quad : quads)
                for (const auto& corner : quad->pos)
                    for (const float at : corner)
                        if (std::abs(at) > 1e-4f && std::abs(at - 1.0f) > 1e-4f)
                            return false;
            return quads.size() == 6;
        }
    }

    bool UiAssets::ItemMesh(const HudItem& item, bool bedrock, std::vector<attachable::Quad>& out,
                            Texture& atlas) {
        out.clear();
        if (!blocks || !blocks->Ready())
            return false;
        const BlockModels& models = blocks->Models();
        std::vector<ModelQuad> customQuads;
        uint32_t tintRgb = 0;

        // The atlas includes only the textures actually used by this item,
        // instead of allocating a full terrain atlas for every held model.
        // A slot is a tile, tinted or not (key = tile * 2 + tinted).
        std::vector<int> usedSlots;
        std::unordered_map<int, size_t> tileSlots;
        std::vector<std::pair<const ModelQuad*, int>> faces;
        const auto collect = [&](const auto& quads) {
            for (const ModelQuad& q : quads) {
                const bool tinted = q.tint >= 0 && !q.tile;
                // No known item colour: keep the tinted sprite path rather than draw grey foliage.
                if (tinted && !tintRgb)
                    return false;
                const int tile =
                    q.tile ? q.tile
                           : (q.tex != 0xffff && q.tex < models.tiles.size() ? models.tiles[q.tex] : 0);
                if (tile <= 0)
                    continue;
                const int key = tile * 2 + (tinted ? 1 : 0);
                if (!tileSlots.contains(key)) {
                    tileSlots[key] = usedSlots.size();
                    usedSlots.push_back(key);
                }
                faces.emplace_back(&q, key);
            }
            return true;
        };
        if (item.name.contains(':') && !item.name.starts_with("minecraft:")) {
            customQuads = blocks->Geometry().ItemQuads(item.name, item.blockRuntimeId);
            if (const auto* cube = customQuads.empty() ? CubeItem(item.name) : nullptr)
                customQuads = BlockGeometry::CarriedCube(cube->carriedFaces);
            if (!collect(customQuads))
                return false;
        } else if (bedrock) {
            const auto* appearance = blocks->LookByName(itemvisual::BlockAppearanceKey(item.name));
            if (!appearance)
                return false;
            customQuads = BedrockItemQuads(item.name, *appearance);
            if (customQuads.empty() || !collect(customQuads))
                return false;
        } else {
            const std::string javaName = itemdisplay::JavaItemName(str::StripAnyNamespace(item.name));
            const ModelEntry* entry = models.FindItem(javaName);
            if (!entry)
                return false;
            tintRgb = JavaItemTint(javaName);
            for (const auto& group : entry->groups)
                if (!group.empty() && !collect(models.Variant(group.front().variant)))
                    return false;
        }
        if (faces.empty() || usedSlots.empty())
            return false;
        const int tilePx = BlockLibrary::TilePx();
        if (tilePx <= 0 || usedSlots.size() > 64)
            return false;
        atlas.width = tilePx * static_cast<int>(usedSlots.size());
        atlas.height = tilePx;
        atlas.pixels.assign(static_cast<size_t>(atlas.width) * atlas.height * 4, 0);
        for (size_t slot = 0; slot < usedSlots.size(); ++slot) {
            std::vector<uint8_t> pixels;
            if (!blocks->TilePixels(usedSlots[slot] / 2, pixels) ||
                pixels.size() < static_cast<size_t>(tilePx) * tilePx * 4)
                return false;
            if (usedSlots[slot] & 1)
                Multiply(pixels, ((tintRgb >> 16) & 255) / 255.0f, ((tintRgb >> 8) & 255) / 255.0f,
                         (tintRgb & 255) / 255.0f);
            for (int y = 0; y < tilePx; ++y)
                std::copy_n(pixels.data() + static_cast<size_t>(y) * tilePx * 4,
                            static_cast<size_t>(tilePx) * 4,
                            atlas.pixels.data() + (static_cast<size_t>(y) * atlas.width + slot * tilePx) * 4);
        }
        out.reserve(faces.size());
        for (const auto& [source, key] : faces) {
            const float slot = static_cast<float>(tileSlots.at(key));
            const float columns = static_cast<float>(usedSlots.size());
            attachable::Quad q{};
            for (int i = 0; i < 4; ++i) {
                q.p[i] = glm::vec3(source->pos[i][0], source->pos[i][1], source->pos[i][2]);
                q.uv[i] = glm::vec2((slot + source->uv[i][0] / 16.0f) / columns, source->uv[i][1] / 16.0f);
            }
            const glm::vec3 n = glm::cross(q.p[1] - q.p[0], q.p[3] - q.p[0]);
            if (glm::dot(n, n) < 1.0e-12f)
                continue;
            q.n = glm::normalize(n);
            out.push_back(q);
        }
        return !out.empty();
    }

    namespace {
        // One textured quad for the software GUI rasteriser: model-space corners (0..1 block),
        // normalised UVs and the texture it samples.
        struct IconQuad {
            glm::vec3 p[4];
            glm::vec2 uv[4];
            glm::vec3 n{0.0f};
            const std::vector<uint8_t>* texture = nullptr;
            int texW = 0, texH = 0;
            glm::vec3 tint{1.0f};
            bool shade = true;
            bool oneSided = false; // its back is not seen, also not through the holes of others
            bool blend = false;    // shows what is behind it, but not its own back
        };

        constexpr uint8_t kOpaque = 250;

        void Blend(uint8_t* dst, const glm::vec3& color, uint8_t alpha) {
            const float a = static_cast<float>(alpha) / 255.0f;
            const float below = static_cast<float>(dst[3]) / 255.0f * (1.0f - a);
            const float total = a + below;
            for (int i = 0; i < 3; i++)
                dst[i] = static_cast<uint8_t>(
                    std::min(255.0f, (color[i] * a + static_cast<float>(dst[i]) * below) / total));
            dst[3] = static_cast<uint8_t>(std::lround(total * 255.0f));
        }

        // Draws an item the way GuiRenderer does: a 16x16 slot is `size` pixels, the model is placed with
        // translate(8, 8) * scale(16, -16, 16) * ItemTransform.apply(gui) and depth tested. "side" lit
        // models take the two GUI 3D lights; "front" lit ones are lit flat from the viewer.
        // `pad` adds that many pixels around the slot on every side, for models that reach outside their
        // 16x16 slot in Java (the shield, banners, beds): the image is then (size + 2 * pad) square.
        bool RasterIcon(const std::vector<IconQuad>& quads, const glm::mat4& pose, bool frontLight, int size,
                        Texture& out, int pad = 0) {
            const int ss = 2;
            const int slot = size * ss;
            const int full = size + 2 * pad;
            const int big = full * ss;
            std::vector<uint8_t> color(static_cast<size_t>(big) * big * 4, 0);
            std::vector<float> depth(static_cast<size_t>(big) * big, -1e9f);
            const float half = static_cast<float>(big) * 0.5f;
            const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(pose)));
            // Lighting.ITEMS_3D ("side") and ITEMS_FLAT ("front") from the Java client: the level's two
            // diffuse lights (0.2, 1, -0.7) and (-0.2, 1, 0.7) turned by the GUI's light matrices, expressed
            // here in the y-up space the icon is built in. Top faces come out brightest, the left face of a
            // block next and the right face darkest, as in Java's inventory.
            const glm::vec3 l0 = frontLight ? glm::vec3(-0.222519f, 0.171499f, 0.959726f)
                                            : glm::vec3(-0.933439f, 0.262695f, -0.244300f);
            const glm::vec3 l1 = frontLight ? glm::vec3(-0.215012f, 0.971825f, 0.096568f)
                                            : glm::vec3(-0.103571f, 0.976607f, 0.188446f);
            bool any = false;
            const auto draw = [&](const IconQuad& q, bool clear) {
                if (!q.texture || q.texW <= 0 || q.texH <= 0 ||
                    q.texture->size() < static_cast<size_t>(q.texW) * q.texH * 4)
                    return;
                float sx[4], sy[4], sz[4];
                for (int i = 0; i < 4; i++) {
                    const glm::vec4 v = pose * glm::vec4(q.p[i], 1.0f);
                    sx[i] = half + v.x * static_cast<float>(slot);
                    sy[i] = half - v.y * static_cast<float>(slot);
                    sz[i] = v.z;
                }
                glm::vec3 n = q.n;
                if (glm::dot(n, n) < 1e-12f)
                    n = glm::cross(q.p[1] - q.p[0], q.p[3] - q.p[0]);
                n = normalMatrix * n;
                const float nl = glm::length(n);
                if (nl < 1e-6f || ((q.blend || q.oneSided) && n.z < 0.0f))
                    return;
                n /= nl;
                if (n.z < 0.0f)
                    n = -n;
                float shade = 1.0f;
                if (q.shade)
                    shade = std::min(
                        1.0f,
                        (std::max(0.0f, glm::dot(n, l0)) + std::max(0.0f, glm::dot(n, l1))) * 0.6f + 0.4f);
                const glm::vec3 lit = q.tint * shade;
                const std::vector<uint8_t>& tex = *q.texture;
                const int tris[2][3] = {{0, 1, 2}, {0, 2, 3}};
                for (const auto& t : tris) {
                    const float x0 = sx[t[0]], y0 = sy[t[0]], x1 = sx[t[1]], y1 = sy[t[1]], x2 = sx[t[2]],
                                y2 = sy[t[2]];
                    const float det = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
                    if (std::fabs(det) < 1e-6f)
                        continue;
                    const int minX = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
                    const int maxX = std::min(big - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
                    const int minY = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
                    const int maxY = std::min(big - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));
                    for (int y = minY; y <= maxY; y++)
                        for (int x = minX; x <= maxX; x++) {
                            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                            const float w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / det;
                            const float w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / det;
                            const float w0 = 1.0f - w1 - w2;
                            if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f)
                                continue;
                            // The two halves of a face may not both blend the line between them.
                            if (clear && &t != tris && w2 <= 1e-4f)
                                continue;
                            const float z = w0 * sz[t[0]] + w1 * sz[t[1]] + w2 * sz[t[2]];
                            const size_t at = static_cast<size_t>(y) * big + x;
                            if (z < depth[at])
                                continue;
                            const float u = w0 * q.uv[t[0]].x + w1 * q.uv[t[1]].x + w2 * q.uv[t[2]].x;
                            const float v = w0 * q.uv[t[0]].y + w1 * q.uv[t[1]].y + w2 * q.uv[t[2]].y;
                            const int tx =
                                std::clamp(static_cast<int>(u * static_cast<float>(q.texW)), 0, q.texW - 1);
                            const int ty =
                                std::clamp(static_cast<int>(v * static_cast<float>(q.texH)), 0, q.texH - 1);
                            const uint8_t* src = &tex[(static_cast<size_t>(ty) * q.texW + tx) * 4];
                            if (src[3] < 8 || (q.blend && clear != (src[3] < kOpaque)))
                                continue;
                            uint8_t* dst = &color[at * 4];
                            any = true;
                            if (clear) {
                                Blend(dst, glm::vec3(src[0], src[1], src[2]) * lit, src[3]);
                                continue;
                            }
                            depth[at] = z;
                            dst[0] = static_cast<uint8_t>(std::min(255.0f, src[0] * lit.r));
                            dst[1] = static_cast<uint8_t>(std::min(255.0f, src[1] * lit.g));
                            dst[2] = static_cast<uint8_t>(std::min(255.0f, src[2] * lit.b));
                            dst[3] = src[3];
                        }
                }
            };
            std::vector<std::pair<float, const IconQuad*>> clear;
            for (const IconQuad& q : quads) {
                draw(q, false);
                if (q.blend)
                    clear.emplace_back((pose * glm::vec4((q.p[0] + q.p[2]) * 0.5f, 1.0f)).z, &q);
            }
            std::ranges::stable_sort(clear, {}, &std::pair<float, const IconQuad*>::first);
            for (const auto& [distance, quad] : clear)
                draw(*quad, true);
            if (!any)
                return false;
            out.width = out.height = full;
            out.pixels.assign(static_cast<size_t>(full) * full * 4, 0);
            for (int y = 0; y < full; y++)
                for (int x = 0; x < full; x++) {
                    int sum[4] = {0, 0, 0, 0};
                    for (int dy = 0; dy < ss; dy++)
                        for (int dx = 0; dx < ss; dx++) {
                            const uint8_t* c =
                                &color[(static_cast<size_t>(y * ss + dy) * big + x * ss + dx) * 4];
                            sum[0] += c[0] * c[3];
                            sum[1] += c[1] * c[3];
                            sum[2] += c[2] * c[3];
                            sum[3] += c[3];
                        }
                    uint8_t* dst = &out.pixels[(static_cast<size_t>(y) * full + x) * 4];
                    if (sum[3] > 0) {
                        dst[0] = static_cast<uint8_t>(sum[0] / sum[3]);
                        dst[1] = static_cast<uint8_t>(sum[1] / sum[3]);
                        dst[2] = static_cast<uint8_t>(sum[2] / sum[3]);
                        dst[3] = static_cast<uint8_t>(sum[3] / (ss * ss));
                    }
                }
            return true;
        }

        // The GUI pose of an inventory model: its own "gui" display transform when the Java table has one,
        // otherwise block/block.json's (30, 225, 0) at 0.625.
        glm::mat4 GuiPose(const itemdisplay::Entry* display) {
            if (display && display->found && display->gui.present)
                return itemdisplay::Pose(display->gui, false);
            itemdisplay::Transform block;
            block.present = true;
            block.rotation = {30.0f, 225.0f, 0.0f};
            block.scale = glm::vec3(0.625f);
            return itemdisplay::Pose(block, false);
        }

        // The Java item id of an icon key ("minecraft:bed;14@...": Bedrock id, aux and decorations).
        std::string IconBaseName(const std::string& key) {
            const size_t end = key.find_first_of(";@!#");
            int aux = -1;
            if (end != std::string::npos && key[end] == ';')
                aux = std::atoi(key.c_str() + end + 1);
            return itemdisplay::JavaItemName(str::StripAnyNamespace(key.substr(0, end)), aux);
        }
    }

    bool UiAssets::BakeSpecialIcon(const std::string& name, Texture& out, const std::string& headTexture) {
        const itemdisplay::Entry& display = itemdisplay::LookupJava(name, itemdisplay::Context::Gui);
        if (!display.found || display.kind != itemdisplay::Entry::Kind::Special)
            return false;
        std::vector<special::Part> parts;
        if (!special::Build(display, "minecraft:" + name, parts))
            return false;
        std::vector<Texture> textures(parts.size());
        std::vector<IconQuad> quads;
        for (size_t i = 0; i < parts.size(); i++) {
            const bool customHead =
                name == "player_head" && !headTexture.empty() && playerheads::Get(headTexture, textures[i]);
            if (!customHead && !ModelTexture(parts[i].texture, textures[i]))
                continue;
            for (const attachable::Quad& q : parts[i].quads) {
                IconQuad iq;
                std::copy_n(q.p, 4, iq.p);
                std::copy_n(q.uv, 4, iq.uv);
                iq.n = q.n;
                if (parts[i].shell) {
                    const glm::mat4 pose = special::CrystalPose(parts[i].shell, 0);
                    for (auto& p : iq.p)
                        p = glm::vec3(pose * glm::vec4(p, 1.0f));
                    iq.n = glm::normalize(glm::mat3(pose) * q.n);
                }
                iq.texture = &textures[i].pixels;
                iq.texW = textures[i].width;
                iq.texH = textures[i].height;
                iq.tint = parts[i].tint;
                quads.push_back(iq);
            }
        }
        // Drawn with a margin so a model that reaches outside its slot (the shield's top, a banner) is not
        // cut off; Canvas::Item recognises the size and places the margin around the slot.
        return RasterIcon(quads, GuiPose(&display), display.frontLight, kOverflowIconSlotPx, out,
                          (kOverflowIconPx - kOverflowIconSlotPx) / 2);
    }

    bool UiAssets::ItemIcon(const std::string& key, Texture& out) {
        const auto headTexture = playerheads::FromItemKey(key);
        // The Java item model decides how the icon is drawn, whatever block state ("#runtime id") the
        // stack carries: a special renderer (shield, chest, bed, ...), the item's own inventory mesh
        // (a fence icon has rails, stairs face the Java way, a shelf shows its front), or a flat sprite
        // (lantern, chain, doors, ...). Custom (non-minecraft) items keep the pack's own icon.
        const size_t idEnd = key.find_first_of(";@!#");
        const bool vanilla =
            key.find(':') == std::string::npos || key.starts_with("minecraft:") || key.find(':') > idEnd;
        const bool modelled = vanilla && key.find("!d") == std::string::npos;
        if (!vanilla && BakeServerBlockIcon(key, out))
            return true;
        const std::string base = modelled ? IconBaseName(key) : std::string();
        const itemdisplay::Entry& display = itemdisplay::LookupJava(base, itemdisplay::Context::Gui);
        if (modelled) {
            if (display.found && display.kind == itemdisplay::Entry::Kind::Special &&
                BakeSpecialIcon(base, out, headTexture) &&
                (base != "shield" || special::VisibleIcon(out.pixels)))
                return true;
            const bool blockModel = !display.found || display.kind == itemdisplay::Entry::Kind::Block;
            if (blockModel && blocks && blocks->Ready() && blocks->Models().FindItem(base) &&
                BakeModelIcon(base, 0, 64, out, true))
                return true;
        }
        // This opens many files, so an icon with a model does without it.
        const ItemSprite* s = Item(key.substr(0, key.find("!head=")));
        if (modelled) {
            if (base == "shield" && (!s || s->generic || !special::VisibleIcon(s->rgba))) {
                special::ShieldIcon(out);
                return true;
            }
            if (display.found && display.kind == itemdisplay::Entry::Kind::Flat && (!s || s->fromBlock)) {
                // Java draws it as a flat item, but no item texture was found under the Bedrock id:
                // try the Java texture's name and the Java id.
                const size_t slash = display.model.find_last_of('/');
                const std::string texture =
                    slash == std::string::npos ? display.model : display.model.substr(slash + 1);
                ItemSprite flat;
                for (const std::string& candidate : {texture, base})
                    if (!candidate.empty() && FlatSprite(candidate, 0, flat) && flat.ok &&
                        !flat.rgba.empty()) {
                        out.width = flat.w;
                        out.height = flat.h;
                        out.pixels = std::move(flat.rgba);
                        out.frames = std::move(flat.frames);
                        return true;
                    }
            }
            // Vines and sculk veins cover the faces of a block, but the item is one flat picture of them.
            constexpr std::string_view kCovers[] = {"vine", "glow_lichen", "sculk_vein", "resin_clump"};
            if (std::ranges::contains(kCovers, base) && s && s->block && !s->generic && blocks &&
                blocks->Ready()) {
                const BlockAppearance* look = blocks->LookByName("minecraft:" + base);
                const int tile = !look ? 0 : look->side ? look->side : look->top;
                if (tile > 0 && blocks->TilePixels(tile, out.pixels)) {
                    out.width = out.height = BlockLibrary::TilePx();
                    if (const uint32_t tint = JavaItemTint(base))
                        Multiply(out.pixels, static_cast<float>((tint >> 16) & 255) / 255.0f,
                                 static_cast<float>((tint >> 8) & 255) / 255.0f,
                                 static_cast<float>(tint & 255) / 255.0f);
                    return true;
                }
            }
            // Saplings, flowers, grass, ...: Java's item is the block's own texture as a flat sprite, which
            // is what the non-cube block sprite already is (tinted like the plant).
            if (display.found && display.kind == itemdisplay::Entry::Kind::Flat && s && s->ok && !s->block &&
                !s->generic && !s->rgba.empty()) {
                out.width = s->w;
                out.height = s->h;
                out.pixels = s->rgba;
                out.frames = s->frames;
                return true;
            }
        }
        if (!s || s->fromBlock || s->generic) {
            const size_t hashAt = key.find('#');
            if (hashAt != std::string::npos && blocks && blocks->Ready()) {
                const size_t semi = key.rfind(';', hashAt);
                std::string name = std::string(str::StripAnyNamespace(
                    semi == std::string::npos ? key.substr(0, hashAt) : key.substr(0, semi)));
                if (name == "tallgrass")
                    name = "short_grass";
                const int32_t hash =
                    static_cast<int32_t>(std::strtoul(key.c_str() + hashAt + 1, nullptr, 10));
                if (BakeModelIcon(name, hash, 64, out)) {
                    CenterIconPixels(out);
                    return true;
                }
            }
        }
        if (!s) {
            out.width = out.height = 16;
            out.pixels.assign(16 * 16 * 4, 255);
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) {
                    const bool pink = ((x / 8) + (y / 8)) % 2 == 0;
                    uint8_t* p = &out.pixels[(y * 16 + x) * 4];
                    p[0] = pink ? 248 : 0;
                    p[1] = 0;
                    p[2] = pink ? 248 : 0;
                    p[3] = 255;
                }
            return true;
        }
        if (s->block) {
            BakeCubeIcon(*s, 64, out);
            CenterIconPixels(out);
            return true;
        }
        out.width = s->w;
        out.height = s->h;
        out.pixels = s->rgba;
        out.frames = s->frames;
        return true;
    }

    bool UiAssets::BakeModelIcon(const std::string& name, int32_t hash, int size, Texture& out,
                                 bool inventory) {
        const BlockModels& bm = blocks->Models();
        if (!bm.Loaded())
            return false;
        const ModelEntry* entry = inventory ? bm.FindItem(name) : bm.Find(hash);
        if (!entry)
            return false;
        const BlockAppearance* app = blocks->LookByName("minecraft:" + name);
        const auto own =
            inventory && bedrockRendering && app ? BedrockItemQuads(name, *app) : std::vector<ModelQuad>{};
        std::vector<const ModelQuad*> quads;
        if (entry->direct) {
            for (const ModelQuad& q : entry->quads)
                quads.push_back(&q);
        } else {
            for (const auto& group : entry->groups)
                if (!group.empty())
                    for (const ModelQuad& q : bm.Variant(group[0].variant))
                        quads.push_back(&q);
        }
        // Bedrock carries leaves, grass and pistons with other pictures than it places them.
        if (!own.empty() && (IsWholeCube(quads) || !app->carriedFaces[0])) {
            quads.clear();
            for (const ModelQuad& q : own)
                quads.push_back(&q);
        }
        if (quads.empty())
            return false;
        // Bedrock shows a trapdoor at half height.
        const float lift = inventory && bedrockRendering && name.ends_with("trapdoor") ? 13.0f / 32.0f : 0.0f;
        glm::vec3 tint(1.0f);
        bool tinted = false;
        {
            auto set = [&](uint32_t rgb) {
                tint = glm::vec3(static_cast<float>((rgb >> 16) & 255), static_cast<float>((rgb >> 8) & 255),
                                 static_cast<float>(rgb & 255)) /
                       255.0f;
                tinted = true;
            };
            if (const uint32_t java = JavaItemTint(name))
                set(java);
            else if (app && (app->tintTop || app->tintSide)) {
                tint = glm::vec3(app->tintR, app->tintG, app->tintB);
                tinted = true;
            }
        }
        const int tpx = BlockLibrary::TilePx();
        std::unordered_map<int, std::vector<uint8_t>> tiles;
        std::vector<IconQuad> iconQuads;
        iconQuads.reserve(quads.size());
        for (const ModelQuad* mq : quads) {
            const ModelQuad& q = *mq;
            const int tile =
                q.tile ? q.tile : ((q.tex != 0xFFFF && q.tex < bm.tiles.size()) ? bm.tiles[q.tex] : 0);
            if (!tile)
                continue;
            auto found = tiles.find(tile);
            if (found == tiles.end()) {
                std::vector<uint8_t> px;
                if (!blocks->TilePixels(tile, px))
                    px.clear();
                found = tiles.emplace(tile, std::move(px)).first;
            }
            IconQuad iq;
            for (int i = 0; i < 4; i++) {
                iq.p[i] = glm::vec3(q.pos[i][0], q.pos[i][1] + lift, q.pos[i][2]);
                iq.uv[i] = glm::vec2(q.uv[i][0], q.uv[i][1]) / 16.0f;
            }
            iq.oneSided = true;
            iq.blend = blocks->AlphaOf(tile).translucent;
            iq.texture = &found->second;
            iq.texW = iq.texH = tpx;
            iq.shade = q.shade != 0;
            if (tinted && q.tint >= 0 && !q.tile)
                iq.tint = tint;
            iconQuads.push_back(iq);
        }
        // An inventory model is drawn with its Java "gui" transform; a placed block state keeps the
        // generic block view.
        const itemdisplay::Entry* display =
            inventory ? &itemdisplay::LookupJava(name, itemdisplay::Context::Gui) : nullptr;
        return RasterIcon(iconQuads, GuiPose(display), display && display->found && display->frontLight, size,
                          out);
    }

    bool UiAssets::BakeServerBlockIcon(const std::string& key, Texture& out) {
        const std::string id = key.substr(0, key.find_first_of(";@!#"));
        CustomItemDef item;
        if (!blocks || !blocks->Ready() || (serverBlocks.Item(id, item) && !item.icon.empty()))
            return false;
        const size_t hash = key.find('#');
        const auto state = hash == std::string::npos
                               ? 0u
                               : static_cast<uint32_t>(std::strtoul(key.c_str() + hash + 1, nullptr, 10));
        const std::vector<ModelQuad> quads = blocks->Geometry().ItemQuads(id, state);
        std::unordered_map<int, std::vector<uint8_t>> tiles;
        std::vector<IconQuad> iconQuads;
        iconQuads.reserve(quads.size());
        for (const ModelQuad& q : quads) {
            const auto [tile, added] = tiles.try_emplace(q.tile);
            if (added && !blocks->TilePixels(q.tile, tile->second))
                tile->second.clear();
            IconQuad& icon = iconQuads.emplace_back();
            for (int i = 0; i < 4; i++) {
                icon.p[i] = glm::vec3(q.pos[i][0], q.pos[i][1], q.pos[i][2]);
                icon.uv[i] = glm::vec2(q.uv[i][0], q.uv[i][1]) / 16.0f;
            }
            icon.texture = &tile->second;
            icon.texW = icon.texH = BlockLibrary::TilePx();
            icon.shade = q.shade != 0;
            icon.blend = blocks->AlphaOf(q.tile).translucent;
        }
        if (!RasterIcon(iconQuads, GuiPose(nullptr), false, 64, out))
            return false;
        CenterIconPixels(out);
        return true;
    }

    void BakeCubeIcon(const ItemSprite& sprite, int size, Texture& out) {
        out.width = out.height = size;
        out.pixels.assign(static_cast<size_t>(size) * size * 4, 0);
        struct Face {
            float n[3];
            float o[3];
            float u[3];
            float v[3];
            int which;
        };
        const Face faces[] = {
            {{0, 1, 0}, {-.5f, .5f, -.5f}, {1, 0, 0}, {0, 0, 1}, 0},
            {{0, -1, 0}, {-.5f, -.5f, .5f}, {1, 0, 0}, {0, 0, -1}, 0},
            {{0, 0, 1}, {-.5f, .5f, .5f}, {1, 0, 0}, {0, -1, 0}, 1},
            {{0, 0, -1}, {.5f, .5f, -.5f}, {-1, 0, 0}, {0, -1, 0}, 1},
            {{1, 0, 0}, {.5f, .5f, .5f}, {0, 0, -1}, {0, -1, 0}, 2},
            {{-1, 0, 0}, {-.5f, .5f, -.5f}, {0, 0, 1}, {0, -1, 0}, 2},
        };
        const float ry = 225.0f * 3.14159265f / 180.0f, rx = 30.0f * 3.14159265f / 180.0f;
        const auto rotate = [&](const float* p, float* r) {
            const float x1 = p[0] * std::cos(ry) + p[2] * std::sin(ry);
            const float z1 = -p[0] * std::sin(ry) + p[2] * std::cos(ry);
            r[0] = x1;
            r[1] = p[1] * std::cos(rx) - z1 * std::sin(rx);
            r[2] = p[1] * std::sin(rx) + z1 * std::cos(rx);
        };
        const float scale = 10.0f * static_cast<float>(size) / 16.0f;
        const float centre = static_cast<float>(size) * 0.5f;
        // Java's GUI "side" lights (see RasterIcon).
        const float l0[3] = {-0.933439f, 0.262695f, -0.244300f};
        const float l1[3] = {-0.103571f, 0.976607f, 0.188446f};
        const int tile = sprite.tile;
        for (const Face& f : faces) {
            float n[3];
            rotate(f.n, n);
            if (n[2] <= 0.001f)
                continue;
            const auto dot = [&](const float* l) {
                return std::max(0.0f, n[0] * l[0] + n[1] * l[1] + n[2] * l[2]);
            };
            const float shade = std::min(1.0f, (dot(l0) + dot(l1)) * 0.6f + 0.4f);
            float o[3], u[3], v[3], tmp[3];
            rotate(f.o, o);
            for (int i = 0; i < 3; i++)
                tmp[i] = f.o[i] + f.u[i];
            rotate(tmp, u);
            for (int i = 0; i < 3; i++)
                tmp[i] = f.o[i] + f.v[i];
            rotate(tmp, v);
            const float ox = centre + o[0] * scale, oy = centre - o[1] * scale;
            const float ux = centre + u[0] * scale - ox, uy = centre - u[1] * scale - oy;
            const float vx = centre + v[0] * scale - ox, vy = centre - v[1] * scale - oy;
            const float det = ux * vy - uy * vx;
            if (std::fabs(det) < 1e-4f)
                continue;
            const std::vector<uint8_t>& image =
                f.which == 0 ? sprite.top : (f.which == 1 ? sprite.left : sprite.right);
            if (image.size() < static_cast<size_t>(tile) * tile * 4)
                continue;
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++) {
                    const float px = x + 0.5f - ox, py = y + 0.5f - oy;
                    const float a = (px * vy - py * vx) / det;
                    const float b = (ux * py - uy * px) / det;
                    if (a < 0 || a >= 1 || b < 0 || b >= 1)
                        continue;
                    const int tx = std::min(tile - 1, static_cast<int>(a * tile));
                    const int ty = std::min(tile - 1, static_cast<int>(b * tile));
                    const uint8_t* src = &image[(static_cast<size_t>(ty) * tile + tx) * 4];
                    if (src[3] == 0)
                        continue;
                    uint8_t* dst = &out.pixels[(static_cast<size_t>(y) * size + x) * 4];
                    dst[0] = static_cast<uint8_t>(src[0] * shade);
                    dst[1] = static_cast<uint8_t>(src[1] * shade);
                    dst[2] = static_cast<uint8_t>(src[2] * shade);
                    dst[3] = src[3];
                }
        }
    }

}
