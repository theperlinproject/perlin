#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/systems/sprites/PackFileLookup.hpp"
#include "client/systems/hud/DialFrames.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/sprites/IconCursor.hpp"
#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ItemVisualDefinition.hpp"
#include "world/item/Potions.hpp"
#include "world/level/block/Blocks.hpp"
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
#include <set>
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

    const std::vector<ServerPacks::LookupRoot>& UiAssets::ImageRoots() const {
        serverPacks.RefreshLookup(packRoots);
        return packRoots.roots;
    }

    bool UiAssets::MayHaveAsset(const ServerPacks::LookupRoot& dir, const std::string& name) const {
        return !dir.extracted || packFiles.MayExist(packRoots.version, dir.path, name);
    }

    uint64_t UiAssets::TextureGeneration() const {
        return (static_cast<uint64_t>(serverPacks.Generation()) << 32) ^ texturePack.Generation();
    }

    UiAssets::UiAssets()
        : serverPacks(ServerPacks::Instance()), texturePack(TexturePack::Instance()),
          serverBlocks(ServerBlocks::Instance()) {}

    UiAssets& UiAssets::Instance() {
        static UiAssets instance;
        return instance;
    }

    void UiAssets::Configure(const std::string& vanillaRoot, const BlockLibrary* blockLibrary) {
        std::lock_guard lock(mutex);
        if (root != vanillaRoot) {
            sizeCache.clear();
            preparedImages.clear();
            RootGeneration().fetch_add(1, std::memory_order_release);
        }
        root = vanillaRoot;
        blocks = blockLibrary;
        items.clear();
        itemTableLoaded = false;
        langLoaded = false;
        lang.clear();
        sidecars.clear();
    }

    namespace {
        struct FallbackFont {
            std::string path;
            bool trusted = true;
        };

        std::vector<FallbackFont> FindTtfFallbacks(const std::string& dataDir) {
            namespace fs = std::filesystem;
            std::vector<fs::path> dirs = {fs::path(dataDir) / "fonts", fs::path(dataDir) / "font"};
            const size_t ours = dirs.size();
            for (const std::string& pack : ServerPacks::Instance().Directories())
                dirs.push_back(fs::path(pack) / "font");
            const size_t servers = dirs.size();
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
            std::set<fs::path> fromServers;
            for (size_t i = 0; i < dirs.size(); ++i) {
                std::error_code walk;
                for (fs::directory_iterator it(dirs[i], walk), end; !walk && it != end; it.increment(walk)) {
                    std::string ext = it->path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
                        return static_cast<char>(std::tolower(c));
                    });
                    if (ext == ".ttf" || ext == ".otf") {
                        found.push_back(it->path());
                        if (i >= ours && i < servers)
                            fromServers.insert(it->path());
                    }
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
            std::vector<FallbackFont> out;
            for (const fs::path& path : found)
                out.push_back({path.string(), !fromServers.contains(path)});
            return out;
        }

        void Describe(std::string& origin, const char* what, const Texture& t) {
            const std::string_view pixels(reinterpret_cast<const char*>(t.pixels.data()), t.pixels.size());
            origin += std::string(what) + ' ' + std::to_string(t.width) + 'x' + std::to_string(t.height) +
                      ' ' + std::to_string(std::hash<std::string_view>{}(pixels)) + '\n';
        }
    }

    std::string UiAssets::LoadFont(const std::string& dataDir, bool forget) {
        McFont& font = McFont::Instance();
        Texture sheet, accented, nonlatin;
        std::string name = "built-in face";
        bool javaSheets = false;
        const auto usable = [&] {
            return sheet.width >= 16 && sheet.width == sheet.height && sheet.width % 16 == 0;
        };
        {
            std::lock_guard lock(mutex);
            for (const char* rel : {"font/default8.png", "textures/font/default8.png"})
                if (FindImage(rel, sheet) && usable()) {
                    name = std::string("pack ") + rel;
                    break;
                } else {
                    sheet = {};
                }
        }
        for (const char* rel : {"/font/default8.png", "/font/ascii.png"})
            if (sheet.width <= 0) {
                if (!LoadTexture(dataDir + rel, sheet) || !usable()) {
                    sheet = {};
                    continue;
                }
                name = "data dir" + std::string(rel);
                if (std::string_view(rel) == "/font/ascii.png") {
                    javaSheets = true;
                    if (!LoadTexture(dataDir + "/font/accented.png", accented))
                        accented = {};
                    if (!LoadTexture(dataDir + "/font/nonlatin_european.png", nonlatin))
                        nonlatin = {};
                }
            }
        const auto fallbacks = FindTtfFallbacks(dataDir);
        const std::string hexFile = dataDir + "/fonts/unifont.hex";

        // Joining and leaving a server loads the font again, and it is nearly always the same one.
        std::string origin = name + "\n";
        Describe(origin, "sheet", sheet);
        Describe(origin, "accented", accented);
        Describe(origin, "nonlatin", nonlatin);
        std::error_code ec;
        for (const auto& [path, trusted] : fallbacks)
            origin +=
                path + (trusted ? " own " : " server ") + std::to_string(fs::file_size(path, ec)) + '\n';
        origin += "hex " + std::to_string(fs::file_size(hexFile, ec));
        if (font.Holds(origin)) {
            if (forget)
                font.ClearGlyphPages();
            return name;
        }
        if (forget)
            font.UnloadLevelResources();

        if (sheet.width <= 0 || !font.LoadSheet(sheet.pixels.data(), sheet.width, sheet.height))
            font.UseBuiltin();
        if (javaSheets)
            font.LoadVanillaSheets(
                {accented.width > 0 ? accented.pixels.data() : nullptr, accented.width, accented.height},
                {nonlatin.width > 0 ? nonlatin.pixels.data() : nullptr, nonlatin.width, nonlatin.height});
        for (const auto& [path, trusted] : fallbacks)
            if (font.AddTtf(path, trusted))
                Log("font", "fallback font {}", path);
        font.LoadUnihexFile(hexFile);
        font.SetOrigin(std::move(origin));
        return name;
    }

    namespace {
        constexpr std::string_view kWhite = "textures/ui/White";

        // The samples only have white.png, which is a bordered icon.
        std::string VanillaImage(const std::string& rel) {
            return rel == kWhite ? "textures/ui/white_background" : rel;
        }
    }

    bool UiAssets::FindImage(const std::string& rel, Texture& out, bool includeVanilla) const {
        const auto candidates = UiImageCandidates(rel);
        const auto& dirs = ImageRoots();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            for (const auto& name : candidates)
                if (MayHaveAsset(*it, name) && LoadTexture(it->path + "/" + name, out))
                    return true;
        auto& pack = texturePack;
        if (pack.Active() && pack.LoadCandidates(candidates, out))
            return true;
        if (includeVanilla && !root.empty())
            for (const auto& name : UiImageCandidates(VanillaImage(rel)))
                if (LoadTexture(root + "/" + name, out))
                    return true;
        if (rel.starts_with("textures/ui/boss_bar_") && rel.rfind('_') > 21) {
            const bool fill = rel.ends_with("_progress");
            const auto key = rel.substr(21, rel.rfind('_') - 21);
            const bool notch = key.starts_with("notched_");
            if (!notch) {
                const auto suffix = fill ? "_progress" : "_background";
                if (FindImage("textures/ui/bossbar_" + key + suffix, out, includeVanilla) ||
                    FindImage("textures/ui/boss_bar" + std::string(suffix), out, includeVanilla))
                    return true;
            }
            // Fallback for packs that supply neither sprites nor an atlas.
            constexpr std::pair<const char*, unsigned> palette[] = {
                {"pink", 0xec00b8},   {"blue", 0x436aff},   {"red", 0xe73434},  {"green", 0x42ce37},
                {"yellow", 0xf5c934}, {"purple", 0xab34ed}, {"white", 0xffffff}};
            unsigned rgb = 0xec00b8;
            for (const auto& [name, color] : palette)
                if (key == name)
                    rgb = color;
            out.width = 182;
            out.height = 5;
            out.pixels.assign(182 * 5 * 4, 0);
            const int count = key == "notched_6"    ? 6
                              : key == "notched_10" ? 10
                              : key == "notched_12" ? 12
                                                    : 20;
            constexpr int shade[] = {80, 255, 200, 152, 80};
            for (int y = 0; y < 5; ++y)
                for (int x = 0; x < 182; ++x) {
                    auto* dst = &out.pixels[(y * 182 + x) * 4];
                    if (notch) {
                        if (x && x * count / 182 != (x - 1) * count / 182)
                            dst[3] = 180;
                        continue;
                    }
                    if ((x == 0 || x == 181) && (y == 0 || y == 4))
                        continue;
                    const int light = (x == 0 || x == 181 ? 50 : shade[y]) * (fill ? 100 : 32) / 100;
                    for (int c = 0; c < 3; ++c)
                        dst[c] = static_cast<uint8_t>(((rgb >> (16 - c * 8)) & 255) * light / 255);
                    dst[3] = 255;
                }
            return true;
        }
        // The game keeps its crosshair in the corner of the icon sheet.
        Texture icons;
        if (!rel.starts_with("textures/ui/cross_hair") ||
            !FindImage("textures/gui/icons", icons, includeVanilla))
            return false;
        out = ui::BedrockCursorFromIcons(icons);
        return out.width > 0;
    }

    bool UiAssets::FromJavaPack(const std::string& rel) {
        if (const uint64_t generation = TextureGeneration(); generation != javaImagesGeneration) {
            javaImages.clear();
            javaImagesGeneration = generation;
        }
        const auto [known, added] = javaImages.try_emplace(rel, false);
        if (!added)
            return known->second;
        const auto candidates = UiImageCandidates(rel);
        std::lock_guard lock(mutex);
        int w = 0, h = 0;
        for (const auto& dir : ImageRoots())
            for (const auto& name : candidates)
                if (MayHaveAsset(dir, name) && ProbeTextureSize(dir.path + "/" + name, w, h))
                    return false;
        Texture image;
        TexturePack::Match match;
        if (texturePack.Active() && texturePack.LoadCandidates(candidates, image, &match))
            known->second = match.java;
        return known->second;
    }

    bool UiAssets::FindImageSize(const std::string& rel, int& w, int& h) const {
        const auto candidates = UiImageCandidates(rel);
        const auto& dirs = ImageRoots();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            for (const auto& name : candidates)
                if (MayHaveAsset(*it, name) && ProbeTextureSize(it->path + "/" + name, w, h))
                    return true;
        auto& pack = texturePack;
        if (pack.Active()) {
            Texture t; // packs can be archives: decode as FindImage does
            if (pack.LoadCandidates(candidates, t)) {
                w = t.width;
                h = t.height;
                return true;
            }
        }
        if (!root.empty())
            for (const auto& name : UiImageCandidates(VanillaImage(rel)))
                if (ProbeTextureSize(root + "/" + name, w, h))
                    return true;
        if (Texture cursor; rel.starts_with("textures/ui/cross_hair") && FindImage(rel, cursor)) {
            w = cursor.width;
            h = cursor.height;
            return true;
        }
        w = h = 0;
        return false;
    }

    void UiAssets::PrepareHudImages(const std::string& vanilla, const std::vector<std::string>& paths) {
        // This object belongs to the worker. Never hold the live UI mutex during file IO.
        root = vanilla;
        preparedGeneration = TextureGeneration();
        // The first custom icon can otherwise walk every downloaded texture
        // directory while painting the hotbar under the shared asset mutex.
        LoadItemTextureTable();
        BuildStemIndex();
        size_t remaining = 8 * 1024 * 1024;
        for (const auto& path : paths) {
            if (preparedGeneration != TextureGeneration())
                return;
            Sidecar(path);
            int w = 0, h = 0;
            if (!ImageSize(path, w, h) || w <= 0 || h <= 0 || static_cast<uint64_t>(w) * h > remaining / 4)
                continue;
            Texture t;
            if (FindImage(path, t) && t.pixels.size() <= remaining) {
                remaining -= t.pixels.size();
                preparedImages.emplace(path, std::move(t));
            }
        }
    }

    void UiAssets::PublishHudImages(UiAssets& prepared) {
        std::lock_guard lock(mutex);
        if (prepared.root != root || prepared.preparedGeneration != TextureGeneration())
            return;
        sizeGeneration = sidecarGeneration = preparedGeneration = prepared.preparedGeneration;
        std::swap(packRoots, prepared.packRoots);
        std::swap(packFiles, prepared.packFiles);
        sizeCache.swap(prepared.sizeCache);
        sidecars.swap(prepared.sidecars);
        preparedImages.swap(prepared.preparedImages);
        itemTextures.swap(prepared.itemTextures);
        itemTableLoaded = prepared.itemTableLoaded;
        itemTableGeneration = prepared.itemTableGeneration;
        stemIndex.swap(prepared.stemIndex);
        packIcons.swap(prepared.packIcons);
        stemIndexBuilt = prepared.stemIndexBuilt;
    }

    bool UiAssets::DecodeDetached(const std::string& vanilla, const std::string& rel, Texture& out) {
        // Decoder threads own their directory caches. No file IO or pixel decoding
        // while holding the live HUD's asset lock. The pack archive has its own lock.
        static thread_local UiAssets reader;
        reader.root = vanilla;
        return reader.FindImage(rel, out);
    }

    void UiAssets::PrepareImages(const std::string& vanilla, std::span<const std::string> paths,
                                 std::chrono::steady_clock::time_point deadline) {
        constexpr size_t most = 24 * 1024 * 1024;
        const uint64_t wanted = TextureGeneration();
        for (const auto& path : paths) {
            if (std::chrono::steady_clock::now() > deadline)
                return;
            {
                std::lock_guard lock(mutex);
                if ((givenGeneration == wanted && givenImages.contains(path)) ||
                    (preparedGeneration == wanted && preparedImages.contains(path)))
                    continue;
            }
            Texture decoded;
            if (!DecodeDetached(vanilla, path, decoded) || decoded.width <= 0)
                continue;
            std::lock_guard lock(mutex);
            if (root != vanilla || TextureGeneration() != wanted)
                return;
            if (preparedGeneration != wanted) {
                preparedImages.clear();
                preparedGeneration = wanted;
            }
            size_t held = decoded.pixels.size();
            for (const auto& [name, image] : preparedImages)
                held += image.pixels.size();
            if (held > most)
                return;
            preparedImages.try_emplace(path, std::move(decoded));
        }
    }

    bool UiAssets::Image(const std::string& rel, Texture& out) {
        std::lock_guard lock(mutex);
        if (const uint64_t now = TextureGeneration(); givenGeneration != now) {
            givenImages.clear();
            givenGeneration = now;
        }
        givenImages.insert(rel);
        if (!preparedImages.empty() && preparedGeneration == TextureGeneration()) {
            if (auto entry = preparedImages.extract(rel)) {
                out = std::move(entry.mapped());
                return true;
            }
        }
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
        std::string base = VanillaImage(rel);
        if (fs::path(base).extension().empty())
            base += ".png";
        const bool layered = texturePack.Active() || !ImageRoots().empty();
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
        const std::string metadata = base + ".json";
        const auto& dirs = ImageRoots();
        for (auto it = dirs.rbegin(); it != dirs.rend(); ++it)
            if (MayHaveAsset(*it, metadata) && Slurp(it->path + "/" + metadata, text)) {
                found = true;
                break;
            }
        if (!found && texturePack.Active()) {
            const std::vector<std::string> layers = texturePack.ReadTextLayers(base + ".json");
            if (!layers.empty()) {
                text = layers.front();
                found = true;
            }
        }
        // The samples ship no metadata for White; it stretches like its black twin.
        const std::string vanilla = base == kWhite ? "textures/ui/Black" : base;
        if (found || Slurp(root + "/" + vanilla + ".json", text)) {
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
        std::string text;
        if (const auto key = items::potionNameKey(str::StripAnyNamespace(identifier), aux);
            key && i18n::Lang::Get().Find(*key, text))
            return text;
        return ItemName(identifier);
    }

    std::optional<bool> UiAssets::HandEquipped(const std::string& identifier) const {
        return serverBlocks.ItemRules(identifier).handEquipped;
    }

    std::string UiAssets::ItemName(const std::string& identifier) {
        std::lock_guard lock(mutex);
        std::string key, text;
        key.reserve(identifier.size() + 10);
        const auto translated = [&](std::string_view id) {
            key.assign("item.").append(id).append(".name");
            return i18n::Lang::Get().Find(key, text) ||
                   i18n::Lang::Get().Find(key.replace(0, 5, "tile."), text);
        };
        if (translated(identifier))
            return text;
        CustomItemDef custom;
        if (serverBlocks.Item(identifier, custom) && !custom.displayName.empty()) {
            if (i18n::Lang::Get().Find(custom.displayName, text))
                return text;
            return custom.displayName;
        }
        const std::string name(str::StripAnyNamespace(identifier));
        if (translated(name))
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
        const uint32_t generation = serverPacks.Generation();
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
        for (const std::string& dir : serverPacks.Directories())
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
        if (const auto* potion = items::potionItem(name, aux)) {
            candidates.emplace_back(potion->pictures);
            aux = items::potionFrame(*potion, aux);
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
        for (auto at = candidates.begin(); at != candidates.end(); ++at) {
            const std::string& c = *at;
            if (std::find(candidates.begin(), at, c) != at)
                continue;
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
            bool found = FindImage(path, t);
            if (!found) {
                for (const char* sub : {"spawn_eggs/", "candles/", "harness/", "spear/", "nautilus_armor/"}) {
                    if (FindImage(std::string("textures/items/") + sub + c, t)) {
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                if (it == itemTextures.end() ||
                    !FindImage(it->second[static_cast<size_t>(
                                   std::clamp(aux, 0, static_cast<int>(it->second.size()) - 1))],
                               t))
                    continue;
            }

            TakeFirstFrame(t);
            // The body of a firework star is as see-through as the stitches of leather.
            const auto faint = [&t] {
                for (size_t i = 3; i < t.pixels.size(); i += 4)
                    if (t.pixels[i] > 0 && t.pixels[i] < 128)
                        return true;
                return false;
            };
            const bool star = name == "firework_star" && faint();
            if (star || name.starts_with("leather_")) {
                t.frames.reset();
                const uint32_t plain = star ? 0x8A8A8Au : 0xA06540u;
                const uint32_t rgb = dyeColor >= 0 ? static_cast<uint32_t>(dyeColor) & 0xFFFFFFu : plain;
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
            out.frames = std::move(t.frames);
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
