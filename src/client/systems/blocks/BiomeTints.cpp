#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/blocks/JavaGrass.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "util/Json.hpp"
#include "util/FileIo.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <numeric>
#include <random>
#include "util/Log.hpp"

namespace perlin {
    namespace {

        bool ParseHex(const std::string& hex, std::array<float, 3>& out) {
            if (hex.size() != 7 || hex[0] != '#')
                return false;
            unsigned r = 0, g = 0, b = 0;
            if (sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b) != 3)
                return false;
            out = {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                   static_cast<float>(b) / 255.0f};
            return true;
        }

        std::string WaterBiomeKey(const std::string& name) {
            return name == "default" || name.contains(':') ? name : "minecraft:" + name;
        }

        void ApplyWaterAppearance(BiomeColorRule& rule, json::View color, json::View opacity) {
            if (ParseHex(color.str(), rule.water))
                rule.hasWater = true;
            if (opacity.isNumber())
                rule.waterOpacity = std::clamp(opacity.real(), 0.0f, 1.0f);
        }

        bool ResolveTint(json::View value,
                         const std::unordered_map<std::string, std::array<float, 3>>& mapAvg,
                         std::array<float, 3>& out) {
            if (value.isString())
                return ParseHex(value.str(), out);
            const json::View colorMap = value["color_map"];
            if (!colorMap.isString())
                return false;
            const std::string mapName = colorMap.str();
            if (mapName == "grass" || mapName == "foliage" || mapName == "dry_foliage")
                return false;
            const auto it = mapAvg.find(colorMap.str());
            if (it == mapAvg.end())
                return false;
            out = it->second;
            return true;
        }

        int SwampGrassColumn(int x, int z) {
            // Bedrock samples the last row of the swamp palette with one octave of fixed-seed 2D simplex noise.
            static const auto permutation = [] {
                std::array<uint8_t, 512> values{};
                std::iota(values.begin(), values.begin() + 256, 0);
                std::mt19937 random(2345);
                random.discard(3); // The sampler's unused 3D offsets consume three draws before the shuffle.
                for (int i = 0; i < 256; ++i) {
                    std::swap(values[i], values[i + random() % (256 - i)]);
                    values[i + 256] = values[i];
                }
                return values;
            }();
            constexpr std::array<std::array<int, 2>, 12> gradients{{
                {1, 1},
                {-1, 1},
                {1, -1},
                {-1, -1},
                {1, 0},
                {-1, 0},
                {1, 0},
                {-1, 0},
                {0, 1},
                {0, -1},
                {0, 1},
                {0, -1},
            }};
            constexpr float kSkew = 0.366025388f, kUnskew = 0.211324871f;
            const float sx = static_cast<float>(x) * 0.0225f;
            const float sz = static_cast<float>(z) * 0.0225f;
            const float skew = (sx + sz) * kSkew;
            const float gx = sx + skew, gz = sz + skew;
            const int ix = static_cast<int>(gx) - (gx <= 0.0f);
            const int iz = static_cast<int>(gz) - (gz <= 0.0f);
            const float unskew = static_cast<float>(ix + iz) * kUnskew;
            const float dx = sx - (static_cast<float>(ix) - unskew);
            const float dz = sz - (static_cast<float>(iz) - unskew);
            const int mx = dx > dz, mz = 1 - mx;
            const auto corner = [&](int ox, int oz, float px, float pz) -> float {
                const float px2 = px * px, pz2 = pz * pz;
                const float weight = (0.5f - px2) - pz2;
                if (weight < 0)
                    return 0;
                const auto& g = gradients[permutation[(ix & 255) + ox + permutation[(iz & 255) + oz]] % 12];
                const float dotX = g[0] * px, dotZ = g[1] * pz;
                return (dotX + dotZ) * (((weight * weight) * weight) * weight);
            };
            const float noise =
                (corner(0, 0, dx, dz) + corner(mx, mz, (dx - mx) + kUnskew, (dz - mz) + kUnskew) +
                 corner(1, 1, (dx - 1.0f) + 2.0f * kUnskew, (dz - 1.0f) + 2.0f * kUnskew)) *
                70.0f;
            return std::clamp(static_cast<int>((noise + 0.6f) * 255.0f), 0, 255);
        }

        std::array<float, 3> GrassPixel(const std::vector<uint8_t>& map, int x, int y, bool shaded = false) {
            const auto* pixel = map.data() + (y * 256 + x) * 3;
            if (!shaded)
                return {pixel[0] / 255.0f, pixel[1] / 255.0f, pixel[2] / 255.0f};
            return {((pixel[0] + 0x28) / 2) / 255.0f, ((pixel[1] + 0x34) / 2) / 255.0f,
                    ((pixel[2] + 0x0a) / 2) / 255.0f};
        }

    }

    bool BiomeTints::EnsureLoaded(const std::string& vanillaRpRoot, bool hasServerPacks) {
        if (ready.load(std::memory_order_acquire))
            return true;
        attempts++;
        vanillaGrassBlend = !hasServerPacks && !TexturePack::Instance().Active();
        mapAvg.clear();
        mapRGB.clear();
        packMaps.clear();
        rules.clear();
        climate.clear();
        idToName.clear();
        nameToId.clear();

        static const char* kMaps[] = {"grass",     "foliage",     "dry_foliage",   "birch",
                                      "evergreen", "swamp_grass", "swamp_foliage", "mangrove_swamp_foliage"};
        bool anyMap = false;
        for (const char* m : kMaps) {
            std::string full = vanillaRpRoot + "/textures/colormap/" + m + ".png";
            Texture tex;
            bool fromPack = false;
            if (TexturePack::Instance().Active())
                for (const char* ext : {".png", ".tga"})
                    if (TexturePack::Instance().Load(std::string("textures/colormap/") + m + ext, tex) &&
                        tex.width > 0 && tex.height > 0) {
                        fromPack = true;
                        break;
                    }
            if (!fromPack && (!LoadTexture(full, tex) || tex.width <= 0 || tex.height <= 0)) {
                std::string tga = vanillaRpRoot + "/textures/colormap/" + m + ".tga";
                if (!LoadTexture(tga, tex) || tex.width <= 0 || tex.height <= 0)
                    continue;
            }
            if (fromPack)
                packMaps.insert(m);
            double sr = 0, sg = 0, sb = 0;
            int n = 0;
            for (size_t i = 0; i < tex.pixels.size(); i += 4) {
                int r = tex.pixels[i], g = tex.pixels[i + 1], b = tex.pixels[i + 2];
                if (r > 240 && g > 240 && b > 240)
                    continue;
                sr += r;
                sg += g;
                sb += b;
                n++;
            }
            if (n > 0) {
                mapAvg[m] = {static_cast<float>(sr / n / 255.0), static_cast<float>(sg / n / 255.0),
                             static_cast<float>(sb / n / 255.0)};
            }
            anyMap = true;
            bool wantFull = !strcmp(m, "grass") || !strcmp(m, "swamp_grass") || !strcmp(m, "foliage") ||
                            !strcmp(m, "dry_foliage");
            if (wantFull) {
                std::vector<uint8_t> rgb(static_cast<size_t>(256) * 256 * 3, 255);
                for (int yy = 0; yy < 256; yy++)
                    for (int xx = 0; xx < 256; xx++) {
                        int sx = xx * tex.width / 256, sy = yy * tex.height / 256;
                        const uint8_t* s = tex.pixels.data() + (static_cast<size_t>(sy) * tex.width + sx) * 4;
                        uint8_t* d = rgb.data() + (static_cast<size_t>(yy) * 256 + xx) * 3;
                        d[0] = s[0];
                        d[1] = s[1];
                        d[2] = s[2];
                    }
                mapRGB[m] = std::move(rgb);
            }
        }
        if (!anyMap)
            return false;

        {
            std::string defs =
                file::Read(vanillaRpRoot + "/../metadata/vanilladata_modules/mojang-biomes.json");
            if (const auto document = json::Document::Parse(defs)) {
                for (const json::View e : document->root()["data_items"].items()) {
                    if (!e["id"].isNumber() || !e["name"].isString())
                        continue;
                    const int id = e["id"].integer();
                    const std::string name = e["name"].str();
                    idToName[id] = name;
                    nameToId[name] = id;
                }
            }
        }

        // Java grass uses horizontal biome blending, shared with foliage. Retain the
        // legacy volumetric blend only for registries with no recognized vanilla biomes.
        if (std::any_of(idToName.begin(), idToName.end(), [](const auto& entry) {
                return JavaFoliageBiome(entry.second) != nullptr;
            }))
            vanillaGrassBlend = false;

        {
            std::error_code dirEc;
            for (const auto& dirEntry :
                 std::filesystem::directory_iterator(vanillaRpRoot + "/../behavior_pack/biomes", dirEc)) {
                if (!dirEntry.path().filename().string().ends_with(".biome.json"))
                    continue;
                {
                    std::string full = dirEntry.path().string();
                    std::string txt = file::Read(full);
                    if (txt.empty())
                        continue;
                    const auto document = json::Document::Parse(txt, true);
                    if (!document)
                        continue;
                    const json::View biome = document->root()["minecraft:biome"];
                    const json::View ident = biome["description"]["identifier"];
                    const json::View climateNode = biome["components"]["minecraft:climate"];
                    const json::View temperature = climateNode["temperature"];
                    const json::View downfall = climateNode["downfall"];
                    if (!ident.isString() || !temperature.isNumber() || !downfall.isNumber())
                        continue;
                    climate[ident.str()] = {temperature.real(), downfall.real()};
                }
            }
        }
        const auto applyLegacyWater = [&](const std::string& txt) {
            if (const auto doc = json::Document::Parse(txt, true))
                for (const auto member : doc->root()["biomes"].members()) {
                    const auto value = member.value;
                    if (value["water_surface_color"].isString() ||
                        value["water_surface_transparency"].isNumber())
                        ApplyWaterAppearance(rules[WaterBiomeKey(member.key)], value["water_surface_color"],
                                             value["water_surface_transparency"]);
                }
        };
        applyLegacyWater(file::Read(vanillaRpRoot + "/biomes_client.json"));

        const auto applyClientBiome = [&](const std::string& txt, bool packLayer) {
            if (txt.empty())
                return;
            const auto document = json::Document::Parse(txt, true);
            if (!document)
                return;
            const json::View biome = document->root()["minecraft:client_biome"];
            const json::View ident = biome["description"]["identifier"];
            const json::View components = biome["components"];
            if (!ident.isString() || !components.valid())
                return;
            BiomeColorRule& rule = rules[ident.str()];
            std::array<float, 3> c;
            const json::View grass = components["minecraft:grass_appearance"];
            const json::View grassColor = grass["color"];
            if (grassColor.isString() && ParseHex(grassColor.str(), c)) {
                rule.grass = c;
                rule.hasGrass = true;
                rule.swampGrass = false;
                rule.packGrass = packLayer;
            } else if (const std::string map = grassColor["color_map"].str();
                       map == "grass" || map == "swamp_grass") {
                rule.hasGrass = false;
                rule.swampGrass = map == "swamp_grass";
                rule.packGrass = packLayer;
            }
            if (const json::View shaded = grass["grass_is_shaded"]; shaded.isBool()) {
                rule.shadedGrass = shaded.boolean();
                if (packLayer)
                    rule.packGrass = true;
            }
            if (const auto v = components["minecraft:foliage_appearance"]["color"];
                ResolveTint(v, mapAvg, c)) {
                rule.foliage = c;
                rule.hasFoliage = true;
                rule.packFoliage = packLayer;
            }
            if (const auto v = components["minecraft:dry_foliage_color"]["color"];
                ResolveTint(v, mapAvg, c)) {
                rule.dryFoliage = c;
                rule.hasDry = true;
                rule.packDry = packLayer;
            }
            const auto water = components["minecraft:water_appearance"];
            if (water.isObject())
                ApplyWaterAppearance(rules[WaterBiomeKey(ident.str())], water["surface_color"],
                                     water["surface_opacity"]);
        };
        {
            std::error_code dirEc;
            for (const auto& dirEntry :
                 std::filesystem::directory_iterator(vanillaRpRoot + "/biomes", dirEc)) {
                if (!dirEntry.path().filename().string().ends_with(".client_biome.json"))
                    continue;
                applyClientBiome(file::Read(dirEntry.path().string()), false);
            }
        }
        if (TexturePack::Instance().Active()) {
            for (const char* path : {"biomes_client.json", "biome_client.json"})
                for (const auto& layer : TexturePack::Instance().ReadTextLayers(path))
                    applyLegacyWater(layer);
            const auto names = TexturePack::Instance().ListFiles("biomes", ".client_biome.json");
            for (const std::string& rel : names)
                for (const std::string& text : TexturePack::Instance().ReadTextLayers(rel))
                    applyClientBiome(text, true);
        }

        defaultWater = ResolveDefaultWater(vanillaRpRoot);

        auto avg = [&](const char* m, std::array<float, 3> fb) {
            auto it = mapAvg.find(m);
            return it == mapAvg.end() ? fb : it->second;
        };
        std::array<float, 3> plainsG = Grass("minecraft:plains");
        std::array<float, 3> plainsF = Foliage("minecraft:plains");
        Log("biomes",
            "colormaps={} rules={} climates={} plainsGrass=({},{},{}) plainsFoliage=({},{},{}) "
            "grassAvg=({},{},{}) water=({},{},{})",
            mapAvg.size(), rules.size(), climate.size(), plainsG[0], plainsG[1], plainsG[2], plainsF[0],
            plainsF[1], plainsF[2], avg("grass", {0, 0, 0})[0], avg("grass", {0, 0, 0})[1],
            avg("grass", {0, 0, 0})[2], defaultWater[0], defaultWater[1], defaultWater[2]);

        bool complete = mapRGB.contains("grass") && mapRGB.contains("foliage") && !climate.empty() &&
                        !rules.empty() && !idToName.empty();
        if (!complete && attempts < 2)
            return false;

        ready.store(true, std::memory_order_release);
        return true;
    }

    std::array<float, 3> BiomeTints::MapAverage(const std::string& mapName) const {
        auto it = mapAvg.find(mapName);
        if (it != mapAvg.end())
            return it->second;
        return {1, 1, 1};
    }

    std::array<float, 3> BiomeTints::SampleMap(const std::vector<uint8_t>& rgb, float temperature,
                                               float downfall) const {
        const double t = Clamp01(temperature);
        const double d = Clamp01(downfall);
        int x = static_cast<int>((1.0 - t) * 255.0);
        int y = static_cast<int>((1.0 - t * d) * 255.0);
        if (x < 0)
            x = 0;
        if (x > 255)
            x = 255;
        if (y < 0)
            y = 0;
        if (y > 255)
            y = 255;
        const uint8_t* p = rgb.data() + (static_cast<size_t>(y) * 256 + x) * 3;
        return {static_cast<float>(p[0]) / 255.0f, static_cast<float>(p[1]) / 255.0f,
                static_cast<float>(p[2]) / 255.0f};
    }

    bool BiomeTints::GrassVariesWithPosition(const std::string& biomeName) const {
        const auto rule = rules.find(biomeName);
        if (rule == rules.end() || !rule->second.packGrass) {
            if (const auto* java = JavaFoliageBiome(biomeName))
                return JavaSwampGrass(java->biome);
        }
        return rule != rules.end() && rule->second.swampGrass && mapRGB.contains("swamp_grass");
    }

    std::array<float, 3> BiomeTints::Grass(const std::string& biomeName, int x, int z) const {
        const auto it = rules.find(biomeName);
        const BiomeColorRule* rule = it != rules.end() ? &it->second : nullptr;
        if (!rule || !rule->packGrass) {
            if (const auto* java = JavaFoliageBiome(biomeName)) {
                if (JavaSwampGrass(java->biome))
                    return TintRgb(JavaSwampGrassRgb(x, z));
                if (!JavaFixedGrass(java->biome) && packMaps.contains("grass")) {
                    const auto map = mapRGB.find("grass");
                    if (map != mapRGB.end()) {
                        auto rgb = SampleMap(map->second, java->temperature, java->downfall);
                        if (java->biome == "dark_forest") {
                            const auto byte = [](float c) {
                                return static_cast<uint32_t>(c * 255.0f + 0.5f);
                            };
                            return TintRgb(JavaDarkForestGrass((byte(rgb[0]) << 16) | (byte(rgb[1]) << 8) |
                                                               byte(rgb[2])));
                        }
                        return rgb;
                    }
                }
                return TintRgb(JavaGrassRgb(*java));
            }
        }
        if (rule && rule->hasGrass)
            return rule->grass;
        if (rule && rule->swampGrass) {
            const auto map = mapRGB.find("swamp_grass");
            return map != mapRGB.end() ? GrassPixel(map->second, SwampGrassColumn(x, z), 255) : kDefaultGrass;
        }
        const auto gm = mapRGB.find("grass");
        auto cl = climate.find(biomeName);
        if (cl == climate.end())
            cl = climate.find(NameForId(1));
        if (cl != climate.end() && gm != mapRGB.end()) {
            const float t = Clamp01(cl->second[0]), d = Clamp01(cl->second[1]);
            const float humidity = t * d;
            const int col = static_cast<int>((1.0f - t) * 255.0f);
            const int row = static_cast<int>((1.0f - humidity) * 255.0f);
            return GrassPixel(gm->second, col, row, rule && rule->shadedGrass);
        }
        return rule && rule->shadedGrass ? TintRgb(0x5d7831) : kDefaultGrass;
    }

    std::array<float, 3> BiomeTints::Foliage(const std::string& biomeName) const {
        const auto rule = rules.find(biomeName);
        if (rule != rules.end() && rule->second.packFoliage)
            return rule->second.foliage;
        const auto* java = JavaFoliageBiome(biomeName);
        const auto map = mapRGB.find("foliage");
        if (java) {
            if (!java->explicitFoliage && packMaps.contains("foliage") && map != mapRGB.end())
                return SampleMap(map->second, java->temperature, java->downfall);
            return TintRgb(java->foliage);
        }
        if (rule != rules.end() && rule->second.hasFoliage)
            return rule->second.foliage;
        const auto cl = climate.find(biomeName);
        if (cl != climate.end() && map != mapRGB.end())
            return SampleMap(map->second, cl->second[0], cl->second[1]);
        return TintRgb(0x48b518);
    }

    std::array<float, 3> BiomeTints::DryFoliage(const std::string& biomeName) const {
        const auto rule = rules.find(biomeName);
        if (rule != rules.end() && rule->second.packDry)
            return rule->second.dryFoliage;
        const auto* java = JavaFoliageBiome(biomeName);
        const auto map = mapRGB.find("dry_foliage");
        if (java) {
            if (!java->explicitDry && packMaps.contains("dry_foliage") && map != mapRGB.end())
                return SampleMap(map->second, java->temperature, java->downfall);
            return TintRgb(java->dry);
        }
        if (rule != rules.end() && rule->second.hasDry)
            return rule->second.dryFoliage;
        const auto cl = climate.find(biomeName);
        if (cl != climate.end() && map != mapRGB.end())
            return SampleMap(map->second, cl->second[0], cl->second[1]);
        return TintRgb(0x5c3c32);
    }

    const BiomeColorRule* BiomeTints::WaterRule(const std::string& biomeName) const {
        auto it = rules.find(biomeName);
        if (it == rules.end() && !biomeName.contains(':'))
            it = rules.find(WaterBiomeKey(biomeName));
        return it == rules.end() ? nullptr : &it->second;
    }

    std::array<float, 3> BiomeTints::Water(const std::string& biomeName) const {
        if (const auto* rule = WaterRule(biomeName); rule && rule->hasWater)
            return rule->water;
        return defaultWater;
    }

    float BiomeTints::WaterOpacity(const std::string& biomeName) const {
        if (const auto* rule = WaterRule(biomeName); rule && rule->waterOpacity)
            return *rule->waterOpacity;
        if (const auto* rule = WaterRule("default"); rule && rule->waterOpacity)
            return *rule->waterOpacity;
        return kDefaultWaterOpacity;
    }

    std::string BiomeTints::NameForId(int id) const {
        auto it = idToName.find(id);
        if (it != idToName.end())
            return it->second;
        if (const auto plains = idToName.find(1); plains != idToName.end())
            return plains->second;
        return "minecraft:plains";
    }

    int BiomeTints::IdForName(const std::string& name) const {
        auto it = nameToId.find(name);
        if (it != nameToId.end())
            return it->second;
        return 1;
    }

    std::array<float, 3> ResolveDefaultWater(const std::string& vanillaRpRoot) {
        auto water = TintRgb(0x44aff5);
        if (const auto document =
                json::Document::Parse(file::Read(vanillaRpRoot + "/biomes_client.json"), true)) {
            const json::View biomes = document->root()["biomes"];
            const json::View pick =
                biomes.contains("default") ? biomes["default"] : biomes["minecraft:plains"];
            std::array<float, 3> parsed;
            if (ParseHex(pick["water_surface_color"].str(), parsed))
                water = parsed;
        }
        if (TexturePack::Instance().Active())
            for (const char* file : {"biomes_client.json", "biome_client.json"})
                for (const std::string& text : TexturePack::Instance().ReadTextLayers(file))
                    if (const auto document = json::Document::Parse(text, true)) {
                        const json::View biomes = document->root()["biomes"];
                        if (biomes.contains("default")) {
                            std::array<float, 3> parsed;
                            if (ParseHex(biomes["default"]["water_surface_color"].str(), parsed))
                                water = parsed;
                        }
                    }
        return water;
    }
}
