#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/model/DialFrames.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ItemVisualDefinition.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/text/McFont.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/resources/TexturePack.hpp"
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
        bool Slurp(const std::string& path, std::string& out) {
            std::string contents;
            if (!file::Read(path, contents))
                return false;
            out = contents;
            return true;
        }
        std::string Pretty(const std::string& id) {
            std::string out;
            bool up = true;
            for (const char c : std::string(str::StripAnyNamespace(id))) {
                if (c == '_') {
                    out += ' ';
                    up = true;
                } else {
                    out += up ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
                    up = false;
                }
            }
            return out;
        }

        std::vector<std::string> Words(const std::string& s) {
            std::vector<std::string> w;
            std::string cur;
            for (const char c : s) {
                if (c == '_') {
                    w.push_back(cur);
                    cur.clear();
                } else {
                    cur += c;
                }
            }
            w.push_back(cur);
            return w;
        }
    }

    static uint64_t TextureGeneration() {
        return (static_cast<uint64_t>(ServerPacks::Instance().Generation()) << 32) ^
               TexturePack::Instance().Generation();
    }

    UiAssets& UiAssets::Instance() {
        static UiAssets instance;
        return instance;
    }

    void UiAssets::Configure(const std::string& vanillaRoot, const BlockLibrary* blockLibrary) {
        std::lock_guard lock(mutex);
        if (root != vanillaRoot)
            RootGeneration().fetch_add(1, std::memory_order_release);
        root = vanillaRoot;
        blocks = blockLibrary;
        items.clear();
        itemTableLoaded = false;
        langLoaded = false;
        lang.clear();
        sidecars.clear();
    }

    namespace {
        void LoadTtfFallbacks(McFont& font, const std::string& dataDir) {
            namespace fs = std::filesystem;
            std::vector<fs::path> dirs = {fs::path(dataDir) / "fonts", fs::path(dataDir) / "font"};
            for (const std::string& pack : ServerPacks::Instance().Directories())
                dirs.push_back(fs::path(pack) / "font");
            std::error_code ec;
#ifdef _WIN32
            for (const char* root : {"C:/XboxGames/Minecraft for Windows/Content/data",
                                     "C:/XboxGames/Minecraft Preview for Windows/Content/data"})
                dirs.push_back(fs::path(root) / "fonts");
            if (const char* pf = std::getenv("ProgramFiles")) {
                const fs::path apps = fs::path(pf) / "WindowsApps";
                for (fs::directory_iterator it(apps, ec), end; !ec && it != end; it.increment(ec))
                    if (it->path().filename().string().starts_with("Microsoft.MinecraftUWP"))
                        dirs.push_back(it->path() / "data" / "fonts");
            }
#else
            if (const char* home = std::getenv("HOME")) {
                const fs::path versions = fs::path(home) / ".local/share/mcpelauncher/versions";
                for (fs::directory_iterator it(versions, ec), end; !ec && it != end; it.increment(ec))
                    dirs.push_back(it->path() / "assets" / "fonts");
            }
#endif
            std::vector<fs::path> found;
            for (const fs::path& dir : dirs) {
                std::error_code walk;
                for (fs::directory_iterator it(dir, walk), end; !walk && it != end; it.increment(walk)) {
                    std::string ext = it->path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    if (ext == ".ttf" || ext == ".otf")
                        found.push_back(it->path());
                }
            }
            const auto rank = [](const fs::path& path) {
                std::string n = path.filename().string();
                std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (n.contains("mojangles"))
                    return 0;
                if (n.contains("minecraft"))
                    return 1;
                if (n.contains("unifont"))
                    return 3;
                return 2;
            };
            std::ranges::stable_sort(found, [&](const fs::path& a, const fs::path& b) {
                return rank(a) < rank(b);
            });
            for (const fs::path& path : found)
                if (font.AddTtf(path.string()))
                    Log("font", "fallback font {}", path.string());
        }
    }

    std::string UiAssets::LoadFont(const std::string& dataDir) {
        McFont& font = McFont::Instance();
        struct HexLoader {
            McFont& font;
            const std::string& dataDir;
            ~HexLoader() {
                LoadTtfFallbacks(font, dataDir);
                font.LoadUnihexFile(dataDir + "/fonts/unifont.hex");
            }
        } hexLoader{font, dataDir};
        auto apply = [&](const Texture& t) {
            return t.width > 0 && font.LoadSheet(t.pixels.data(), t.width, t.height);
        };
        Texture t;
        {
            std::lock_guard lock(mutex);
            for (const char* rel : {"font/default8.png", "textures/font/default8.png"})
                if (FindImage(rel, t) && apply(t))
                    return std::string("pack ") + rel;
        }
        for (const char* name : {"/font/default8.png", "/font/ascii.png"})
            if (LoadTexture(dataDir + name, t) && apply(t)) {
                if (std::string(name) == "/font/ascii.png") {
                    Texture accented, nonlatin;
                    const bool haveAccented = LoadTexture(dataDir + "/font/accented.png", accented);
                    const bool haveNonlatin = LoadTexture(dataDir + "/font/nonlatin_european.png", nonlatin);
                    font.LoadVanillaSheets(
                        {haveAccented ? accented.pixels.data() : nullptr, accented.width, accented.height},
                        {haveNonlatin ? nonlatin.pixels.data() : nullptr, nonlatin.width, nonlatin.height});
                }
                return "data dir" + std::string(name);
            }
        font.UseBuiltin();
        return "built-in face";
    }

    bool UiAssets::FindImage(const std::string& rel, Texture& out, bool includeVanilla) const {
        const auto candidates = UiImageCandidates(rel);
        const auto dirs = ServerPacks::Instance().Directories();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            for (const auto& name : candidates)
                if (LoadTexture(*it + "/" + name, out))
                    return true;
        auto& pack = TexturePack::Instance();
        if (pack.Active() && pack.LoadCandidates(candidates, out))
            return true;
        if (includeVanilla && !root.empty())
            for (const auto& name : candidates)
                if (LoadTexture(root + "/" + name, out))
                    return true;
        return false;
    }

    bool UiAssets::FindImageSize(const std::string& rel, int& w, int& h) const {
        const auto candidates = UiImageCandidates(rel);
        const auto dirs = ServerPacks::Instance().Directories();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            for (const auto& name : candidates)
                if (ProbeTextureSize(*it + "/" + name, w, h))
                    return true;
        auto& pack = TexturePack::Instance();
        if (pack.Active()) {
            Texture t; // packs can be archives: decode as FindImage does
            if (pack.LoadCandidates(candidates, t)) {
                w = t.width;
                h = t.height;
                return true;
            }
        }
        if (!root.empty())
            for (const auto& name : candidates)
                if (ProbeTextureSize(root + "/" + name, w, h))
                    return true;
        w = h = 0;
        return false;
    }

    bool UiAssets::Image(const std::string& rel, Texture& out) {
        std::lock_guard lock(mutex);
        return FindImage(rel, out);
    }

    bool UiAssets::PackImage(const std::string& rel, Texture& out) {
        std::lock_guard lock(mutex);
        return FindImage(rel, out, false);
    }

    bool UiAssets::ModelTexture(const std::string& rel, Texture& out) {
        if (Image(rel, out) && out.width > 0)
            return true;
        if (rel.find('/') == std::string::npos && LoadTexture(paths::DataDir() + "/assets/" + rel, out) &&
            out.width > 0)
            return true;
        for (const auto& name : UiImageCandidates("java/" + rel))
            if (LoadTexture(paths::DataDir() + "/assets/" + name, out) && out.width > 0)
                return true;
        return false;
    }

    bool UiAssets::ImageSize(const std::string& rel, int& w, int& h) {
        std::lock_guard lock(mutex);
        const uint64_t generation = TextureGeneration();
        if (generation != sizeGeneration) {
            sizeCache.clear();
            sizeGeneration = generation;
        }
        if (const auto it = sizeCache.find(rel); it != sizeCache.end()) {
            w = it->second.first;
            h = it->second.second;
            return w > 0 && h > 0;
        }
        std::string base = rel;
        if (fs::path(base).extension().empty())
            base += ".png";
        const bool layered =
            TexturePack::Instance().Active() || !ServerPacks::Instance().Directories().empty();
        if (!layered) {
            std::ifstream f(root + "/" + base, std::ios::binary);
            unsigned char b[24];
            if (f.read(reinterpret_cast<char*>(b), 24) && b[1] == 'P') {
                w = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19];
                h = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23];
                sizeCache[rel] = {w, h};
                return w > 0 && h > 0;
            }
        }
        // Only the header is read: decoding every image to learn its size made the first layout of
        // an icon-heavy server form take hundreds of milliseconds.
        if (!FindImageSize(rel, w, h)) {
            w = h = 0;
            sizeCache[rel] = {0, 0};
            return false;
        }
        sizeCache[rel] = {w, h};
        return true;
    }

    TextureSidecar UiAssets::Sidecar(const std::string& rel) {
        std::lock_guard lock(mutex);

        const uint64_t generation = TextureGeneration();
        if (generation != sidecarGeneration) {
            sidecars.clear();
            sidecarGeneration = generation;
        }
        auto cached = sidecars.find(rel);
        if (cached != sidecars.end())
            return cached->second;
        TextureSidecar out;
        std::string base = rel;
        const auto extension = str::Lower(fs::path(base).extension().string());
        if (extension == ".png" || extension == ".tga" || extension == ".jpg" || extension == ".jpeg")
            base.resize(base.size() - extension.size());
        std::string text;
        bool found = false;
        const auto dirs = ServerPacks::Instance().Directories();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            if (Slurp(*it + "/" + base + ".json", text)) {
                found = true;
                break;
            }
        if (!found && TexturePack::Instance().Active()) {
            const std::vector<std::string> layers = TexturePack::Instance().ReadTextLayers(base + ".json");
            if (!layers.empty()) {
                text = layers.front();
                found = true;
            }
        }
        if (found || Slurp(root + "/" + base + ".json", text)) {
            json::Value json;
            std::string error;
            if (json::Value::Parse(text, json, error) && json.IsObject()) {
                out = ParseTextureSidecar(json);
            }
        }
        sidecars[rel] = out;
        return out;
    }

    void UiAssets::LoadLang() {}

    std::string UiAssets::Localize(const std::string& key) {
        return i18n::Lang::Get().Tr(key);
    }

    std::string UiAssets::ItemName(const std::string& identifier, int aux) {
        const std::string name = std::string(str::StripAnyNamespace(identifier));
        const bool splash = name == "splash_potion", linger = name == "lingering_potion";
        if (name == "potion" || splash || linger) {
            static const char* kBase[] = {
                "emptyPotion",    "mundane",     "mundane",        "thick",          "awkward",
                "nightVision",    "nightVision", "invisibility",   "invisibility",   "jump",
                "jump",           "jump",        "fireResistance", "fireResistance", "moveSpeed",
                "moveSpeed",      "moveSpeed",   "moveSlowdown",   "moveSlowdown",   "waterBreathing",
                "waterBreathing", "heal",        "heal",           "harm",           "harm",
                "poison",         "poison",      "poison",         "regeneration",   "regeneration",
                "regeneration",   "damageBoost", "damageBoost",    "damageBoost",    "weakness",
                "weakness",       "wither",      "turtleMaster",   "turtleMaster",   "turtleMaster",
                "slowFalling",    "slowFalling", "moveSlowdown",   "windCharged",    "weaving",
                "oozing",         "infested"};
            if (aux >= 0 && aux < static_cast<int>(sizeof(kBase) / sizeof(kBase[0]))) {
                std::string key = std::string("potion.") + kBase[aux];
                if (aux == 2)
                    key += ".extended";
                key += splash ? ".splash.name" : linger ? ".linger.name" : ".name";
                std::string text;
                if (i18n::Lang::Get().Find(key, text))
                    return text;
            }
        }
        return ItemName(identifier);
    }

    std::string UiAssets::ItemName(const std::string& identifier) {
        std::lock_guard lock(mutex);
        const std::string name = std::string(str::StripAnyNamespace(identifier));
        std::string text;
        for (const char* prefix : {"item.", "tile."})
            if (i18n::Lang::Get().Find(std::string(prefix) + identifier + ".name", text))
                return text;
        CustomItemDef custom;
        if (ServerBlocks::Instance().Item(identifier, custom) && !custom.displayName.empty()) {
            if (i18n::Lang::Get().Find(custom.displayName, text))
                return text;
            return custom.displayName;
        }
        for (const char* prefix : {"item.", "tile."})
            if (i18n::Lang::Get().Find(std::string(prefix) + name + ".name", text))
                return text;
        static const std::unordered_map<std::string, std::string> legacy = [] {
            std::unordered_map<std::string, std::string> out;
            std::string data;
            if (resources::Read(resources::path::kItemNames, data)) {
                size_t pos = 0;
                while (pos < data.size()) {
                    size_t end = data.find('\n', pos);
                    if (end == std::string::npos)
                        end = data.size();
                    const std::string line = data.substr(pos, end - pos);
                    pos = end + 1;
                    if (const size_t eq = line.find('='); eq != std::string::npos)
                        out[line.substr(0, eq)] = line.substr(eq + 1);
                }
            }
            return out;
        }();
        if (const auto it = legacy.find(name); it != legacy.end() && i18n::Lang::Get().Find(it->second, text))
            return text;
        return Pretty(identifier);
    }

    void UiAssets::LoadItemTextureTable() {
        const uint32_t generation = ServerPacks::Instance().Generation();
        if (itemTableLoaded && generation == itemTableGeneration)
            return;
        if (itemTableLoaded) {
            items.clear();
            itemTextures.clear();
            stemIndexBuilt = false;
        }
        itemTableLoaded = true;
        itemTableGeneration = generation;
        std::vector<std::string> files = {root + "/textures/item_texture.json"};
        for (const std::string& dir : ServerPacks::Instance().Directories())
            files.push_back(dir + "/textures/item_texture.json");
        for (const std::string& file : files) {
            std::string text;
            if (!Slurp(file, text))
                continue;
            json::Value json;
            std::string error;
            if (!json::Value::Parse(text, json, error) || !json.IsObject())
                continue;
            const json::Value* data = json.Find("texture_data");
            if (!data || !data->IsObject())
                continue;
            for (const auto& entry : data->ObjectOrEmpty()) {
                const json::Value* textures = entry.second.Find("textures");
                if (!textures)
                    continue;
                std::vector<std::string> paths;
                const auto add = [&](const json::Value& v) {
                    if (v.IsString())
                        paths.push_back(v.StringOrEmpty());
                    else if (v.IsObject())
                        if (const json::Value* p = v.Find("path"); p && p->IsString())
                            paths.push_back(p->StringOrEmpty());
                };
                if (textures->IsArray())
                    for (const json::Value& v : textures->ArrayOrEmpty())
                        add(v);
                else
                    add(*textures);
                if (!paths.empty())
                    itemTextures[entry.first] = std::move(paths);
            }
        }
    }

    bool UiAssets::ItemTextureFrame(const std::string& key, size_t frame, Texture& out) {
        std::lock_guard lock(mutex);
        LoadItemTextureTable();
        const auto it = itemTextures.find(key);
        return it != itemTextures.end() && frame < it->second.size() && FindImage(it->second[frame], out);
    }

    bool UiAssets::FlatSprite(const std::string& name, int aux, ItemSprite& out, int64_t dyeColor,
                              const std::string& iconKey) {
        LoadItemTextureTable();
        std::vector<std::string> candidates;
        if (!iconKey.empty()) {
            candidates.push_back(iconKey);
            // Component icon values may also be direct resource-pack paths.
            if (iconKey.starts_with("textures/")) {
                Texture t;
                if (FindImage(iconKey, t) && t.width > 0 && t.height > 0) {
                    out.ok = true;
                    out.w = t.width;
                    out.h = t.height;
                    out.rgba = std::move(t.pixels);
                    return true;
                }
            }
        }
        candidates.push_back(name);
        const auto replaceWord = [&](const std::string& from, const std::string& to) {
            std::string s;
            for (const std::string& w : Words(name)) {
                if (!s.empty())
                    s += '_';
                s += w == from ? to : w;
            }
            return s;
        };
        candidates.push_back(name + "_standby");
        candidates.push_back(replaceWord("golden", "gold"));
        candidates.push_back(replaceWord("wooden", "wood"));
        {
            static const std::pair<const char*, const char*> kAlias[] = {
                {"beef", "beef_raw"},
                {"porkchop", "porkchop_raw"},
                {"chicken", "chicken_raw"},
                {"mutton", "mutton_raw"},
                {"cod", "fish"},
                {"cooked_cod", "cooked_fish"},
                {"tropical_fish", "clownfish"},
                {"enchanted_golden_apple", "apple_golden"},
                {"melon_slice", "melon"},
                {"potion", "potion_bottle_drinkable"},
                {"glass_bottle", "potion_bottle_empty"},
                {"milk_bucket", "bucket_milk"},
                {"tropical_fish_bucket", "bucket_tropical"},
                {"bone_meal", "dye_powder_white"},
                {"ink_sac", "dye_powder_black"},
                {"lapis_lazuli", "dye_powder_blue"},
                {"cocoa_beans", "dye_powder_brown"},
                {"slime_ball", "slimeball"},
                {"minecart", "minecart_normal"},
                {"glistering_melon_slice", "melon_speckled"},
                {"firework_star", "fireworks_charge"},
                {"redstone", "redstone_dust"},
                {"dark_oak_sign", "sign_darkoak"},
                {"iron_chain", "chain"},
                {"totem_of_undying", "totem"},
                {"fire_charge", "fireball"},
                {"firework_rocket", "fireworks"},
                {"splash_potion", "potion_bottle_splash"},
                {"lingering_potion", "potion_bottle_lingering"},
                {"oak_sign", "sign"},
                {"popped_chorus_fruit", "chorus_fruit_popped"},
                {"sugar_cane", "reeds"},
                {"book", "book_normal"},
                {"writable_book", "book_writable"},
                {"written_book", "book_written"},
                {"enchanted_book", "book_enchanted"},
                {"compass", "compass_item"},
                {"clock", "clock_item"},
                {"recovery_compass", "recovery_compass_item"},
                {"turtle_scute", "turtle_shell_piece"}};
            if (name.size() > 4 && name.compare(name.size() - 4, 4, "_dye") == 0) {
                std::string color = name.substr(0, name.size() - 4);
                if (color == "light_gray")
                    color = "silver";
                const bool fresh =
                    color == "black" || color == "brown" || color == "blue" || color == "white";
                candidates.push_back("dye_powder_" + color + (fresh ? "_new" : ""));
            }
            if (name == "glow_ink_sac")
                candidates.push_back("dye_powder_glow");
            // Bedrock's spawn egg sprites are textures/items/spawn_eggs/spawn_egg_<mob>.
            if (std::string egg = SpawnEggTextureKey(name); !egg.empty()) {
                if (name == "zombie_pigman_spawn_egg")
                    candidates.push_back("spawn_egg_zombie_pigman");
                candidates.push_back(std::move(egg));
            }
            if (name.starts_with("music_disc_"))
                candidates.push_back("record_" + name.substr(11));
            for (const auto& [from, to] : kAlias)
                if (name == from)
                    candidates.push_back(to);
        }
        {
            const auto w = Words(name);
            if (w.size() >= 2) {
                std::string swapped = w.back();
                for (size_t i = 0; i + 1 < w.size(); i++)
                    swapped += "_" + w[i];
                candidates.push_back(swapped);
                std::string rotated = w[1];
                for (size_t i = 2; i < w.size(); i++)
                    rotated += "_" + w[i];
                candidates.push_back(rotated + "_" + w[0]);
            }
        }
        if (name.size() > 5 && name.compare(name.size() - 5, 5, "_door") == 0) {
            const std::string kind = name.substr(0, name.size() - 5);
            candidates.push_back("door_" + (kind == "oak" ? std::string("wood") : kind));
        }
        for (const std::string& c : candidates) {
            std::string path;
            auto it = itemTextures.find(c);
            if (it != itemTextures.end() && it->second.size() == 1) {
                path = it->second[0];
            } else if (it != itemTextures.end() && c != name) {
                const auto& paths = it->second;
                path = paths[static_cast<size_t>(std::clamp(aux, 0, static_cast<int>(paths.size()) - 1))];
            } else {
                path = "textures/items/" + c;
            }
            Texture t;
            if (!FindImage(path, t) && !FindImage("textures/items/spawn_eggs/" + c, t)) {
                if (it == itemTextures.end() ||
                    !FindImage(it->second[static_cast<size_t>(
                                   std::clamp(aux, 0, static_cast<int>(it->second.size()) - 1))],
                               t))
                    continue;
            }

            if (t.width > 0 && t.height > t.width && t.height % t.width == 0 &&
                t.pixels.size() >= static_cast<size_t>(t.width) * t.width * 4) {
                t.pixels.resize(static_cast<size_t>(t.width) * t.width * 4);
                t.height = t.width;
            }
            if (name.starts_with("leather_")) {
                const uint32_t rgb = dyeColor >= 0 ? static_cast<uint32_t>(dyeColor) & 0xFFFFFFu : 0xA06540u;
                const float cr = ((rgb >> 16) & 255) / 255.0f, cg = ((rgb >> 8) & 255) / 255.0f,
                            cb = (rgb & 255) / 255.0f;
                // Bedrock's change-colour convention (as BakeColorMask does for worn armour): opaque pixels
                // are the dyed leather and take the colour; nearly transparent ones are the undyed overlay
                // (stitching, buckles) and are shown as they are, made opaque. Undyed leather is Java's
                // default #A06540.
                for (size_t i = 0; i + 3 < t.pixels.size(); i += 4) {
                    uint8_t* px = &t.pixels[i];
                    if (px[3] == 0)
                        continue;
                    if (px[3] >= 128) {
                        px[0] = static_cast<uint8_t>(std::clamp(px[0] * cr, 0.0f, 255.0f));
                        px[1] = static_cast<uint8_t>(std::clamp(px[1] * cg, 0.0f, 255.0f));
                        px[2] = static_cast<uint8_t>(std::clamp(px[2] * cb, 0.0f, 255.0f));
                    }
                    px[3] = 255;
                }
            }
            out.ok = true;
            out.block = false;
            out.w = t.width;
            out.h = t.height;
            out.rgba = std::move(t.pixels);
            const bool tool = name.contains("sword") || name.contains("pickaxe") || name.contains("_axe") ||
                              name.contains("shovel") || name.contains("hoe") || name == "stick" ||
                              name.starts_with("bow") || name.starts_with("crossbow") ||
                              name.contains("rod") || name == "trident" || name == "mace" ||
                              name == "shears" || name == "carrot_on_a_stick" || name == "blaze_rod" ||
                              name == "bone";
            out.handheld = tool;
            return true;
        }
        return false;
    }

}
