#pragma once
#include "client/systems/blocks/JavaFoliage.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace perlin {
    constexpr bool JavaGrassPlant(std::string_view name) {
        return name == "minecraft:short_grass" || name == "minecraft:tall_grass" ||
               name == "minecraft:tallgrass" || name == "minecraft:fern" || name == "minecraft:large_fern" ||
               name == "minecraft:bush" || name == "minecraft:sugar_cane" || name == "minecraft:reeds";
    }
    constexpr bool JavaGrassBlock(std::string_view name) {
        return name == "minecraft:grass_block" || name == "minecraft:grass";
    }
    constexpr bool JavaSwampGrass(std::string_view biome) {
        return biome == "swamp" || biome == "mangrove_swamp";
    }
    constexpr bool JavaFixedGrass(std::string_view biome) {
        return biome == "badlands" || biome == "eroded_badlands" || biome == "wooded_badlands" ||
               biome == "cherry_grove" || biome == "pale_garden" || biome == "dappled_forest" ||
               biome == "sulfur_caves";
    }
    // Vanilla Java biome colors, using the same biome/climate mapping as foliage.
    constexpr uint32_t JavaGrassRgb(const JavaFoliageEntry& biome) {
        const auto name = biome.biome;
        if (name == "badlands" || name == "eroded_badlands" || name == "wooded_badlands")
            return 0x90814d;
        if (name == "cherry_grove")
            return 0xb6db61;
        if (name == "pale_garden")
            return 0x778272;
        if (name == "dappled_forest")
            return 0xdf6827;
        if (name == "sulfur_caves")
            return 0xaba64f;
        if (name == "dark_forest")
            return 0x507a32;
        if (JavaSwampGrass(name))
            return 0x6a7039;
        const auto t = biome.temperature, d = biome.downfall;
        if (t >= 1.0f)
            return d > 0.0f ? 0x9abe4b : 0xbfb755;
        if (t > 0.94f)
            return d > 0.85f ? 0x59c93c : 0x64c73f;
        if (t > 0.89f)
            return 0x55c93f;
        if (t > 0.79f)
            return 0x91bd59;
        if (t > 0.69f)
            return 0x79c05a;
        if (t > 0.59f)
            return 0x88bb67;
        if (t > 0.49f)
            return d > 0.7f ? 0x83bb6d : 0x8eb971;
        if (t > 0.29f)
            return 0x86b87f;
        if (t > 0.24f)
            return 0x86b783;
        if (t > 0.19f)
            return 0x8ab689;
        if (t > 0.01f)
            return 0x83b593;
        return 0x80b497;
    }
    constexpr uint32_t JavaDarkForestGrass(uint32_t rgb) {
        return ((rgb & 0xfefefeu) + 0x28340au) >> 1;
    }
    // The Java biome-info sampler uses legacy Java Random with seed 2345,
    // three double draws for offsets, then a Fisher-Yates permutation.
    inline double JavaSwampNoise(int x, int z) {
        static const auto p = [] {
            std::array<int, 512> result{};
            uint64_t seed = (2345ULL ^ 0x5deece66dULL) & ((1ULL << 48) - 1);
            const auto next = [&](int bits) {
                seed = (seed * 0x5deece66dULL + 11) & ((1ULL << 48) - 1);
                return static_cast<uint32_t>(seed >> (48 - bits));
            };
            for (int i = 0; i < 6; ++i)
                next(i % 2 ? 27 : 26);
            for (int i = 0; i < 256; ++i)
                result[i] = i;
            for (int i = 0; i < 256; ++i) {
                const uint32_t bound = 256 - i;
                uint32_t n;
                if ((bound & (bound - 1)) == 0)
                    n = static_cast<uint32_t>((bound * uint64_t(next(31))) >> 31);
                else {
                    uint32_t bits;
                    do {
                        bits = next(31);
                        n = bits % bound;
                    } while (bits - n + bound - 1 >= 0x80000000u);
                }
                const auto old = result[i];
                result[i] = result[i + n];
                result[i + n] = old;
            }
            for (int i = 0; i < 256; ++i)
                result[i + 256] = result[i];
            return result;
        }();
        constexpr double f = 0.36602540378443864676, g = 0.21132486540518711775;
        const double sx = x * 0.0225, sz = z * 0.0225;
        const double skew = (sx + sz) * f;
        const int ix = static_cast<int>(std::floor(sx + skew)), iz = static_cast<int>(std::floor(sz + skew));
        const double unskew = (ix + iz) * g, dx = sx - (ix - unskew), dz = sz - (iz - unskew);
        const int mx = dx > dz, mz = 1 - mx;
        constexpr int grad[12][2] = {{1, 1}, {-1, 1}, {1, -1}, {-1, -1}, {1, 0}, {-1, 0},
                                     {1, 0}, {-1, 0}, {0, 1},  {0, -1},  {0, 1}, {0, -1}};
        const auto corner = [&](int ox, int oz, double a, double b) {
            double w = 0.5 - a * a - b * b;
            if (w <= 0)
                return 0.0;
            const auto& v = grad[p[(ix & 255) + ox + p[(iz & 255) + oz]] % 12];
            w *= w;
            return w * w * (v[0] * a + v[1] * b);
        };
        return 70.0 * (corner(0, 0, dx, dz) + corner(mx, mz, dx - mx + g, dz - mz + g) +
                       corner(1, 1, dx - 1 + 2 * g, dz - 1 + 2 * g));
    }
    inline uint32_t JavaSwampGrassRgb(int x, int z) {
        return JavaSwampNoise(x, z) < -0.1 ? 0x4c763c : 0x6a7039;
    }
}
