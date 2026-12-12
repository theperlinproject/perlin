#pragma once
#include "network/java/JavaProtocol.hpp"
#include <array>
#include <bit>
namespace perlin::java {
    struct ChunkColumn {
        int x = 0, z = 0;
        uint16_t mask = 0;
    };
    inline size_t ColumnBytes(uint16_t mask, bool sky, bool full) {
        return static_cast<size_t>(std::popcount(mask)) * (8192 + 2048 + (sky ? 2048 : 0)) + (full ? 256 : 0);
    }
    constexpr size_t JavaCell(int x, int y, int z) {
        return (y * 16 + z) * 16 + x;
    }
    constexpr size_t PerlinCell(int x, int y, int z) {
        return (x * 16 + z) * 16 + y;
    }
    template <class T, class Map>
    void ReorderSection(const std::array<T, 4096>& cells, std::array<uint16_t, 4096>& result, Map map) {
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++)
                    result[PerlinCell(x, y, z)] = map(cells[JavaCell(x, y, z)]);
    }
    inline std::array<uint8_t, 4096> ExpandBiomes(std::span<const uint8_t> biomes) {
        std::array<uint8_t, 4096> result{};
        if (biomes.size() != 256)
            return result;
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++)
                    result[PerlinCell(x, y, z)] = biomes[z * 16 + x];
        return result;
    }
    inline uint8_t Nibble(std::span<const uint8_t> a, size_t i) {
        return (a[i >> 1] >> (4 * (i & 1))) & 15;
    }
    template <class Section, class Biomes, class Lighting>
    bool DecodeColumn(Reader& in, uint16_t mask, bool sky, bool full, Section section, Biomes biomes,
                      Lighting lighting) {
        const auto data = in.Raw(ColumnBytes(mask, sky, full));
        if (!in.ok)
            return false;
        const size_t count = std::popcount(mask);
        const size_t blockLightBase = count * 8192, skyLightBase = blockLightBase + count * 2048;
        size_t ordinal = 0;
        std::array<uint16_t, 4096> cells{};
        for (int y = 0; y < 16; y++) {
            if (!(mask & (1u << y))) {
                if (full) {
                    cells.fill(0);
                    section(y, cells);
                }
                continue;
            }
            size_t offset = ordinal * 8192;
            for (auto& cell : cells) {
                cell = uint16_t(data[offset]) | (uint16_t(data[offset + 1]) << 8);
                offset += 2;
            }
            section(y, cells);
            const auto block = data.subspan(blockLightBase + ordinal * 2048, 2048);
            const auto skylight =
                sky ? data.subspan(skyLightBase + ordinal * 2048, 2048) : std::span<const uint8_t>{};
            std::array<uint8_t, 4096> packed{};
            for (size_t i = 0; i < packed.size(); i++)
                packed[i] = Nibble(block, i) | (sky ? Nibble(skylight, i) << 4 : 0);
            lighting(y, packed);
            ++ordinal;
        }
        if (full)
            biomes(data.last(256));
        return true;
    }
    template <class Section, class Biomes>
    bool DecodeColumn(Reader& in, uint16_t mask, bool sky, bool full, Section section, Biomes biomes) {
        return DecodeColumn(in, mask, sky, full, section, biomes, [](int, const auto&) {});
    }
}
