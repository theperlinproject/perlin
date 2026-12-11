#include "network/Java1201.hpp"
#include "network/JavaWire.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaPlayState.hpp"

namespace perlin::java::v763 {
    struct BlockRange {
        uint16_t end;
        std::string_view name;
    };
#include "network/Java1201Registry.inc"

    std::string_view BlockName(uint32_t state) {
        auto it = std::ranges::upper_bound(blocks, state, {}, &BlockRange::end);
        return it == std::end(blocks) ? std::string_view{} : it->name;
    }

    uint64_t Position(int x, int y, int z) {
        return ((uint64_t(x) & 0x3ffffff) << 38) | ((uint64_t(z) & 0x3ffffff) << 12) | (uint64_t(y) & 4095);
    }

    int Signed(uint64_t n, int bits) {
        return int(int64_t(n << (64 - bits)) >> (64 - bits));
    }

    uint64_t VarLong(Reader& in) {
        uint64_t result = 0;
        for (int i = 0; i < 10; i++) {
            auto b = in.U8();
            if (i == 9 && b > 1)
                in.ok = false;
            result |= uint64_t(b & 127) << (7 * i);
            if (!(b & 128))
                break;
        }

        return result;
    }

    // Entries never straddle longs. Biomes switch to global IDs above three bits.
    template <size_t N> bool Palette(Reader& in, std::array<uint16_t, N>& out) {
        constexpr bool biome = N == 64;
        unsigned bits = in.U8();
        if (bits > 16)
            return false;
        if (!bits) {
            auto value = in.Var();
            out.fill(uint16_t(value));
            return value <= 65535 && in.Var() == 0 && in.ok;
        }

        if (!biome)
            bits = std::max(bits, 4u);
        std::array<uint16_t, 256> entries{};
        uint32_t count = 0;
        if (bits <= (biome ? 3 : 8)) {
            count = in.Var();
            if (!count || count > (1u << bits))
                return false;
            for (uint32_t i = 0; i < count; i++) {
                auto value = in.Var();
                if (value > 65535)
                    return false;
                entries[i] = uint16_t(value);
            }
        }

        auto per = 64 / bits;
        if (in.Var() != (N + per - 1) / per)
            return false;
        uint64_t word = 0;
        for (size_t i = 0; i < N; i++) {
            if (i % per == 0)
                word = in.U64();
            auto index = word & ((1u << bits) - 1);
            if (count && index >= count)
                return false;
            out[i] = count ? entries[index] : uint16_t(index);
            word >>= bits;
        }

        return in.ok;
    }

    static const json::Value* RegistryEntries(const json::Value& root, std::string_view key) {
        const auto* registry = root.Find(key);
        return registry ? registry->Find("value") : nullptr;
    }

    bool Registry(Reader& in, Dimensions& dimensions, Biomes& biomes) {
        if (in.U8() != 10)
            return false;

        NbtString(in);
        json::Value root;
        size_t budget = 100000;
        if (!ReadNbtValue(in, 10, root, 0, budget))
            return false;

        const auto* types = RegistryEntries(root, "minecraft:dimension_type");
        if (!types || !types->IsArray())
            return false;

        for (const auto& entry : types->array) {
            const auto* name = entry.Find("name");
            const auto* element = entry.Find("element");
            if (!name || !name->IsString() || !element)
                return false;

            const auto* minY = element->Find("min_y");
            const auto* height = element->Find("height");
            const auto* sky = element->Find("has_skylight");
            if (!minY || !height || !sky)
                return false;

            const auto bottom = minY->NumberOr(-1);
            const auto size = height->NumberOr(0);

            if (bottom < -2032 || bottom > 2032 || std::fmod(bottom, 16) != 0)
                return false;

            if (size <= 0 || size > 4064 || std::fmod(size, 16) != 0)
                return false;

            Dimension dim;
            dim.bottom = int(bottom) / 16;
            dim.sections = int(size) / 16;
            dim.sky = sky->NumberOr(0) != 0;

            if (!dimensions.emplace(name->string, dim).second)
                return false;
        }

        const auto* entries = RegistryEntries(root, "minecraft:worldgen/biome");
        if (!entries || !entries->IsArray())
            return false;

        for (const auto& entry : entries->array) {
            const auto* name = entry.Find("name");
            const auto* id = entry.Find("id");
            if (!name || !name->IsString() || !id)
                return false;

            auto value = id->NumberOr(-1);
            if (value < 0 || value > UINT16_MAX || std::trunc(value) != value)
                return false;

            biomes.emplace(uint16_t(value), name->string);
        }

        return !dimensions.empty() && !biomes.empty();
    }

    bool Sections(Reader& in, int count, std::vector<Section>& result) {
        if (count < 1 || count > 24 || !ReadNbtRoot(in))
            return false;
        Reader data{in.Array(2097152)};
        result.resize(count);
        for (auto& section : result) {
            if (data.U16() > 4096 || !Palette(data, section.cells) || !Palette(data, section.biomes))
                return false;
            if (std::ranges::any_of(section.cells, [](auto id) { return id >= std::end(blocks)[-1].end; }))
                return false;
        }

        if (!data.ok || data.Remaining())
            return false;
        auto n = in.Var();
        if (n > in.Remaining() / 5)
            return false;
        for (uint32_t i = 0; i < n; i++) {
            in.Raw(3);
            in.Var();
            if (!ReadNbtRoot(in))
                return false;
        }

        return in.ok;
    }

    bool Light::Read(Reader& in, int count) {
        if (count < 1 || count > 24)
            return false;
        for (auto& m : mask) {
            auto words = in.Var();
            if (words > 1)
                return false;
            m = words ? in.U64() : 0;
            if (m >> (count + 2))
                return false;
        }

        for (int channel = 0; channel < 2; channel++) {
            if (mask[channel] & mask[channel + 2] || in.Var() != unsigned(std::popcount(mask[channel])))
                return false;
            for (int i = 0; i < count + 2; i++)
                if (mask[channel] & (1ull << i)) {
                    data[channel][i] = in.Array(2048);
                    if (data[channel][i].size() != 2048)
                        return false;
                }
        }

        return in.ok && !in.Remaining();
    }

    std::string_view EntityName(uint32_t id) {
        return id < std::size(entity_typeNames) ? entity_typeNames[id] : std::string_view{};
    }

    std::string_view MenuName(uint32_t id) {
        return id < std::size(menuNames) ? menuNames[id] : std::string_view{};
    }

    std::string_view ItemName(int id) {
        return unsigned(id) < std::size(itemNames) ? itemNames[id] : std::string_view{};
    }

    static auto LegacyItems() {
        std::unordered_map<std::string, std::pair<int, int>> items;
        for (int id = 1; id <= 431; id++) {
            for (int variant = 0; variant < 16; variant++) {
                auto name = java::ItemName(id, variant);
                if (!name.empty())
                    items.try_emplace(name, id, variant);
            }
        }

        return items;
    }

    bool MetadataFields(Reader& in, std::vector<Metadata>& fields) {
        while (in.ok) {
            const auto index = in.U8();
            if (index == 255)
                return in.ok;

            const auto type = in.Var();
            Metadata field;
            field.index = index;

            switch (type) {
            case 0:
            case 8:
                field.integer = in.U8();
                if (index == 0 || index == 3)
                    fields.push_back(field);
                break;

            case 1:
                field.integer = int32_t(in.Var());
                field.type = 1;
                if (index == 1)
                    fields.push_back(field);
                break;

            case 2:
                VarLong(in);
                break;

            case 3:
                field.real = in.F32();
                if (index == 9) {
                    field.index = 6;
                    field.type = 3;
                    fields.push_back(field);
                }
                break;

            case 4:
            case 5:
                in.String();
                break;

            case 6:
                if (in.U8())
                    field.text = ChatText(in.String());

                if (index == 2) {
                    field.type = 4;
                    fields.push_back(std::move(field));
                }
                break;

            case 7:
                if (!ReadItem(in, field.item))
                    return false;

                if (index == 8) {
                    field.type = 5;
                    field.index = 10;
                    fields.push_back(std::move(field));
                }
                break;

            case 9:
            case 26:
                in.Raw(12);
                break;

            case 10:
                in.U64();
                break;

            case 11:
                if (in.U8())
                    in.U64();
                break;

            case 13:
                if (in.U8())
                    in.Raw(16);
                break;

            case 16:
                if (!ReadNbtRoot(in))
                    return false;
                break;

            case 18:
                in.Var();
                in.Var();
                in.Var();
                break;

            case 12:
            case 14:
            case 15:
            case 19:
            case 20:
            case 21:
            case 22:
            case 24:
            case 25:
                in.Var();
                break;

            case 23:
                if (in.U8()) {
                    in.String();
                    in.U64();
                }
                break;

            case 27:
                in.Raw(16);
                break;

            default:
                // Variable particle data cannot be skipped without its type-specific codec.
                in.Raw(in.Remaining());
                return in.ok;
            }
        }

        return false;
    }

    bool ReadItem(Reader& in, Slot& item) {
        item = {};
        if (!in.U8())
            return in.ok;
        auto id = in.Var();
        item.count = in.U8();
        if (!id || id >= std::size(itemNames) || item.count > 127)
            return false;

        static const auto mapping = LegacyItems();
        if (auto it = mapping.find(std::string(itemNames[id])); it != mapping.end()) {
            item.id = it->second.first;
            item.damage = it->second.second;
        } else
            item.id = 4096 + int(id);

        auto start = in.at;
        if (!ReadNbtRoot(in))
            return false;
        Writer buffer;
        buffer.U16(item.id);
        buffer.U8(item.count);
        buffer.U16(item.damage);
        buffer.Raw(in.data.subspan(start, in.at - start));
        item.encoded = std::move(buffer.bytes);
        return true;
    }

    bool WriteItem(Writer& out, const Slot& item) {
        if (item.id < 0 || item.count <= 0) {
            out.U8(0);
            return true;
        }

        int id = item.id - 4096;
        if (id < 0) {
            auto name = java::ItemName(item.id, item.damage);
            auto it = std::ranges::find(itemNames, name);
            if (it == std::end(itemNames))
                return false;
            id = int(it - std::begin(itemNames));
        }

        if (id <= 0 || unsigned(id) >= std::size(itemNames))
            return false;
        out.U8(1);
        out.Var(id);
        out.U8(item.count);
        if (item.encoded.size() > 5)
            out.Raw(std::span<const uint8_t>(item.encoded).subspan(5));
        else
            out.U8(0);
        return true;
    }

    std::optional<uint32_t> Movement(MovementEncoder& encoder, const PositionLook& pose, bool ground,
                                     bool previousGround, Writer& out) {
        const double dx = pose.position[0] - encoder.last.position[0];
        const double dy = pose.position[1] - encoder.last.position[1];
        const double dz = pose.position[2] - encoder.last.position[2];

        const bool moved = dx * dx + dy * dy + dz * dz > 0.0002 * 0.0002;
        const bool rotated = pose.yaw != encoder.last.yaw || pose.pitch != encoder.last.pitch;
        const bool position = ++encoder.positionTicks >= 20 || moved;

        if (!position && !rotated && ground == previousGround)
            return std::nullopt;

        if (position) {
            for (double coordinate : pose.position)
                out.F64(coordinate);

            encoder.last.position = pose.position;
            encoder.positionTicks = 0;
        }

        if (rotated) {
            out.F32(pose.yaw);
            out.F32(pose.pitch);
            encoder.last.yaw = pose.yaw;
            encoder.last.pitch = pose.pitch;
        }

        out.U8(ground);
        if (position)
            return rotated ? 0x15 : 0x14;

        return rotated ? 0x16 : 0x17;
    }
}
