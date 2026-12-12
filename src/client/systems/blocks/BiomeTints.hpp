#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "client/systems/blocks/JavaFoliage.hpp"
#include <vector>

namespace perlin {

    struct BiomeColorRule {
        std::array<float, 3> grass = {0, 0, 0};
        std::array<float, 3> foliage = {0, 0, 0};
        std::array<float, 3> dryFoliage = {0, 0, 0};
        std::array<float, 3> water = {0, 0, 0};
        std::optional<float> waterOpacity;
        bool hasGrass = false;
        bool packGrass = false;
        bool swampGrass = false, shadedGrass = false;
        bool hasFoliage = false;
        bool hasDry = false;
        bool packFoliage = false, packDry = false;
        bool hasWater = false;
    };

    class BiomeTints {
        friend struct MesherTestAccess;

    public:
        bool EnsureLoaded(const std::string& vanillaRpRoot, bool hasServerPacks = false);
        void Reset() {
            ready.store(false, std::memory_order_release);
            attempts = 0;
        }
        bool Ready() const {
            return ready.load(std::memory_order_acquire);
        }
        bool UsesVanillaGrassBlend() const {
            return vanillaGrassBlend;
        }

        std::array<float, 3> MapAverage(const std::string& mapName) const;

        std::array<float, 3> Grass(const std::string& biomeName, int x = 0, int z = 0) const;
        bool GrassVariesWithPosition(const std::string& biomeName) const;
        static constexpr auto kDefaultGrass = TintRgb(0x91bd59);
        std::array<float, 3> Foliage(const std::string& biomeName) const;
        std::array<float, 3> DryFoliage(const std::string& biomeName) const;
        std::array<float, 3> FoliageFor(FoliageTintKind kind, const std::string& biomeName) const {
            switch (kind) {
            case FoliageTintKind::Evergreen:
                return TintRgb(kJavaEvergreen);
            case FoliageTintKind::Birch:
                return TintRgb(kJavaBirch);
            case FoliageTintKind::Biome:
                return Foliage(biomeName);
            case FoliageTintKind::Dry:
                return DryFoliage(biomeName);
            default:
                return {1, 1, 1};
            }
        }
        std::array<float, 3> Water(const std::string& biomeName) const;
        float WaterOpacity(const std::string& biomeName) const;
        static constexpr float kDefaultWaterOpacity = 0.65f;

        bool Climate(const std::string& biomeName, float& temperature, float& downfall) const {
            const auto it = climate.find(biomeName);
            if (it == climate.end())
                return false;
            temperature = it->second[0];
            downfall = it->second[1];
            return true;
        }

        std::string NameForId(int id) const;
        int IdForName(const std::string& name) const;

    private:
        const BiomeColorRule* WaterRule(const std::string& biomeName) const;
        std::array<float, 3> SampleMap(const std::vector<uint8_t>& rgb, float temperature,
                                       float downfall) const;
        static float Clamp01(float v) {
            return v < 0 ? 0 : (v > 1 ? 1 : v);
        }

        std::atomic<bool> ready{false};
        bool vanillaGrassBlend = false;
        int attempts = 0;
        std::unordered_map<std::string, std::array<float, 3>> mapAvg;
        std::unordered_map<std::string, std::vector<uint8_t>> mapRGB;
        std::unordered_set<std::string> packMaps;
        std::unordered_map<std::string, BiomeColorRule> rules;
        std::unordered_map<std::string, std::array<float, 2>> climate;
        std::unordered_map<int, std::string> idToName;
        std::unordered_map<std::string, int> nameToId;
        std::array<float, 3> defaultWater = TintRgb(0x44aff5);
    };

    std::array<float, 3> ResolveDefaultWater(const std::string& vanillaRpRoot);
}
