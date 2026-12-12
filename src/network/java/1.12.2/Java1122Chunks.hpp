#pragma once

#include "network/java/JavaChunks.hpp"
#include "network/java/JavaSlot.hpp"
#include <optional>

namespace perlin::java::v1122 {
    struct Section {
        int y = 0;
        std::array<uint16_t, 4096> states{};
        std::array<uint8_t, 4096> lighting{};
    };
    struct Column {
        int32_t x = 0, z = 0;
        bool full = false;
        uint16_t mask = 0;
        std::vector<Section> sections;
        std::array<uint8_t, 256> biomes{};
        std::vector<Bytes> blockEntities;
    };
    // 1.12.2 BlockStateContainer uses a continuous little-bit-order stream
    // inside network-big-endian longs. Values may straddle two longs.
    // Vanilla uses 13 global bits. A future negotiated Forge registry may
    // explicitly supply 14-16 bits; never guess this from untrusted data.
    inline bool ReadSection(Reader& in, bool sky, unsigned globalBits, Section& section) {
        const unsigned wireBits = in.U8();
        if (!in.ok || globalBits < 13 || globalBits > 16 || wireBits > 16)
            return false;
        const unsigned bits = std::max(4u, wireBits);
        const bool local = bits <= 8;
        if (!local && bits != globalBits)
            return false;
        const auto count = in.Var();
        if (!in.ok || (local ? (count == 0 || count > (1u << bits)) : count != 0))
            return false;
        std::array<uint16_t, 256> palette{};
        for (uint32_t i = 0; i < count; ++i) {
            const auto state = in.Var();
            if (!in.ok || state >= (1u << globalBits))
                return false;
            palette[i] = static_cast<uint16_t>(state);
        }
        const auto longCount = in.Var();
        if (!in.ok || longCount != 64u * bits || longCount > in.Remaining() / 8)
            return false;
        std::array<uint64_t, 1024> words{};
        for (uint32_t i = 0; i < longCount; ++i)
            words[i] = in.U64();
        const uint64_t mask = (uint64_t{1} << bits) - 1;
        Section next;
        next.y = section.y;
        for (unsigned i = 0; i < 4096; ++i) {
            const unsigned start = i * bits, word = start / 64, shift = start % 64;
            auto value = words[word] >> shift;
            if (shift + bits > 64)
                value |= words[word + 1] << (64 - shift);
            value &= mask;
            if (local && value >= count)
                return false;
            next.states[i] = local ? palette[value] : static_cast<uint16_t>(value);
        }
        const auto block = in.Raw(2048);
        const auto skylight = sky ? in.Raw(2048) : std::span<const uint8_t>{};
        if (!in.ok)
            return false;
        for (size_t i = 0; i < next.lighting.size(); ++i)
            next.lighting[i] = Nibble(block, i) | (sky ? Nibble(skylight, i) << 4 : 0);
        section = std::move(next);
        return true;
    }
    // Parse all data before committing anything to the world. Unlike 1.8.9,
    // section lights are interleaved and block entities follow the data blob.
    inline std::optional<Column> ReadColumn(Reader& in, bool sky, unsigned globalBits = 13) {
        Column column;
        column.x = std::bit_cast<int32_t>(in.U32());
        column.z = std::bit_cast<int32_t>(in.U32());
        const auto full = in.U8();
        const auto mask = in.Var();
        if (!in.ok || full > 1 || mask > 0xffff)
            return std::nullopt;
        column.full = full != 0;
        column.mask = static_cast<uint16_t>(mask);
        Reader data{in.Array(2u << 20)};
        if (!in.ok)
            return std::nullopt;
        column.sections.reserve(std::popcount(column.mask));
        for (int y = 0; y < 16; ++y) {
            if (!(mask & (1u << y)))
                continue;
            auto& section = column.sections.emplace_back();
            section.y = y;
            if (!ReadSection(data, sky, globalBits, section))
                return std::nullopt;
        }
        if (column.full) {
            const auto biome = data.Raw(column.biomes.size());
            if (!data.ok)
                return std::nullopt;
            std::copy(biome.begin(), biome.end(), column.biomes.begin());
        }
        if (!data.ok || data.Remaining())
            return std::nullopt;
        const auto count = in.Var();
        if (!in.ok || count > 65536 || count > in.Remaining() / 4)
            return std::nullopt;
        size_t budget = 100000;
        column.blockEntities.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const size_t start = in.at;
            if (in.U8() != 10)
                return std::nullopt;
            in.Raw(in.U16());
            if (!SkipNbtPayload(in, 10, 0, budget))
                return std::nullopt;
            const auto bytes = in.data.subspan(start, in.at - start);
            column.blockEntities.emplace_back(bytes.begin(), bytes.end());
        }
        if (!in.ok || in.Remaining())
            return std::nullopt;
        return column;
    }
}
