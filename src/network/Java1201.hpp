#pragma once
#include "network/JavaEntityMetadata.hpp"
#include "network/JavaChunks.hpp"
#include "network/JavaMovement.hpp"

#include <optional>
#include <unordered_map>

namespace perlin::java::v763 {
    std::optional<uint32_t> Movement(MovementEncoder& encoder, const PositionLook& pose, bool ground,
                                     bool previousGround, Writer& out);

    std::string_view BlockName(uint32_t state);
    std::string_view EntityName(uint32_t id);
    std::string_view MenuName(uint32_t id);
    std::string_view ItemName(int id);
    bool MetadataFields(Reader& in, std::vector<Metadata>& fields);
    bool ReadItem(Reader& in, Slot& item);
    bool WriteItem(Writer& out, const Slot& item);
    uint64_t Position(int x, int y, int z);
    int Signed(uint64_t n, int bits);
    uint64_t VarLong(Reader& in);

    struct Dimension {
        int bottom = 0, sections = 0;
        bool sky = false;
    };
    using Dimensions = std::unordered_map<std::string, Dimension>;
    using Biomes = std::unordered_map<uint16_t, std::string>;

    bool Registry(Reader& in, Dimensions& dimensions, Biomes& biomes);

    struct Section {
        std::array<uint16_t, 4096> cells;
        std::array<uint16_t, 64> biomes;
    };
    bool Sections(Reader& in, int count, std::vector<Section>& result);

    struct Light {
        uint64_t mask[4]{};
        std::span<const uint8_t> data[2][26]{};
        bool Read(Reader& in, int count);
    };
}
