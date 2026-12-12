#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"
#include "util/java/1.20.1/Java1201Traits.hpp"
#include "network/java/JavaWire.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaPlayState.hpp"

#include <cmath>

namespace perlin::java::v763 {
    struct BlockRange {
        uint16_t end;
        std::string_view name;
    };

    struct ShapeRange {
        uint16_t end;
        uint8_t variant;
    };

#include "network/java/1.20.1/Java1201Registry.inc"

    void WritePaddles(Writer& out, const std::array<bool, 2>& paddles) {
        out.U8(paddles[0]);
        out.U8(paddles[1]);
    }

    void WriteVehicle(Writer& out, const PositionLook& vehicle) {
        for (const double coordinate : vehicle.position)
            out.F64(coordinate);

        out.F32(vehicle.yaw);
        out.F32(vehicle.pitch);
    }

    void WritePlayerPose(Writer& out, const PositionLook& pose, bool ground) {
        for (const double coordinate : pose.position)
            out.F64(coordinate);

        WriteLook(out, pose.yaw, pose.pitch, ground);
    }

    void BlockPredictions::Predict(const BlockLocation& position, uint32_t sequence, VerifiedBlock original,
                                   const std::array<double, 3>& playerPosition) {
        // Repeated actions advance the sequence but keep the first rollback position.
        auto [entry, inserted] = pending.try_emplace(position, Pending{sequence, original, playerPosition});
        if (!inserted)
            entry->second.sequence = sequence;
    }

    bool BlockPredictions::Update(const BlockLocation& position, VerifiedBlock block) {
        const auto entry = pending.find(position);
        if (entry == pending.end())
            return false;

        entry->second.block = block;
        return true;
    }

    std::vector<BlockCorrection> BlockPredictions::Acknowledge(uint32_t sequence) {
        std::vector<BlockCorrection> changes;
        for (auto entry = pending.begin(); entry != pending.end();) {
            if (entry->second.sequence > sequence) {
                ++entry;
                continue;
            }

            changes.push_back({entry->first, entry->second.block, entry->second.playerPosition});
            entry = pending.erase(entry);
        }

        return changes;
    }

    void BlockPredictions::Forget(int chunkX, int chunkZ) {
        for (auto entry = pending.begin(); entry != pending.end();) {
            const auto& position = entry->first;
            if ((position[0] >> 4) == chunkX && (position[2] >> 4) == chunkZ)
                entry = pending.erase(entry);
            else
                ++entry;
        }
    }

    bool ChatHistory::Track(std::span<const uint8_t> signature, bool visible) {
        if (signature.size() != 256 || std::ranges::equal(previous, signature))
            return false;

        previous.assign(signature.begin(), signature.end());
        acknowledged >>= 1;
        std::rotate(window.begin(), window.begin() + 1, window.end());
        window.back().clear();

        if (visible) {
            acknowledged |= 1u << 19;
            window.back() = previous;
        }

        pending = std::min(pending + 1, window.size());
        return ++offset > 64;
    }

    std::vector<Bytes> ChatHistory::Seen() const {
        std::vector<Bytes> result;
        for (const auto& entry : window) {
            if (!entry.empty())
                result.push_back(entry);
        }

        return result;
    }

    Bytes ChatHistory::Unpack(Reader& in) const {
        const auto id = in.Var();
        if (!id) {
            const auto signature = in.Raw(256);
            return Bytes(signature.begin(), signature.end());
        }

        if (id > cache.size())
            return {};

        return cache[id - 1];
    }

    void ChatHistory::Remember(const std::vector<Bytes>& seen, const Bytes& signature) {
        auto recent = seen;
        if (!signature.empty())
            recent.push_back(signature);

        // A new entry displaces the prior occupant to the back of the insertion queue.
        auto queue = recent;
        for (auto& entry : cache) {
            if (queue.empty())
                break;

            auto next = std::move(queue.back());
            queue.pop_back();

            if (!entry.empty() && std::ranges::find(recent, entry) == recent.end())
                queue.insert(queue.begin(), std::move(entry));

            entry = std::move(next);
        }
    }

    void ChatHistory::Ignore(const Bytes& signature) {
        for (size_t i = window.size() - pending; i < window.size(); ++i) {
            if (window[i] == signature) {
                window[i].clear();
                acknowledged &= ~(1u << i);
                break;
            }
        }
    }

    void ChatHistory::WriteOffset(Writer& out) const {
        out.Var(offset);
    }

    void ChatHistory::CommitOffset() {
        offset = 0;
    }

    void ChatHistory::CommitUpdate() {
        CommitOffset();
        pending = 0;
    }

    void ChatHistory::WriteUpdate(Writer& out) const {
        WriteOffset(out);

        // Java BitSet stores the oldest entry at bit zero in little-endian order.
        for (int shift = 0; shift < 20; shift += 8)
            out.U8(static_cast<uint8_t>(acknowledged >> shift));
    }

    void WriteUseItem(Writer& out, bool offhand, uint32_t sequence) {
        out.Var(offhand ? 1 : 0);
        out.Var(sequence);
    }

    void WriteAction(Writer& out, uint8_t action, int x, int y, int z, uint8_t face, uint32_t sequence) {
        out.Var(action);
        out.U64(Position(x, y, z));
        out.U8(face);
        out.Var(sequence);
    }

    std::string_view BlockType(uint32_t id) {
        return id < std::size(blocks) ? blocks[id].name : std::string_view{};
    }

    std::string_view ArgumentName(uint32_t id) {
        return id < std::size(command_argument_typeNames) ? command_argument_typeNames[id]
                                                          : std::string_view{};
    }

    std::string_view ParticleName(uint32_t id) {
        return id < std::size(particle_typeNames) ? particle_typeNames[id] : std::string_view{};
    }

    bool ReadStatistics(Reader& in, std::map<std::string, int32_t>& stats) {
        const auto count = in.Var();
        if (count > in.Remaining() / 3)
            return false;

        for (uint32_t i = 0; i < count; ++i) {
            const auto group = in.Var();
            const auto id = in.Var();
            const auto value = int32_t(in.Var());
            if (!in.ok || group >= std::size(stat_typeNames))
                return false;

            const auto type = stat_typeNames[group];
            std::string_view name;
            if (type == "minecraft:custom") {
                if (id < std::size(custom_statNames))
                    name = custom_statNames[id];
            } else if (type == "minecraft:mined") {
                name = BlockType(id);
            } else if (type == "minecraft:killed" || type == "minecraft:killed_by") {
                name = EntityName(id);
            } else {
                name = ItemName(id);
            }

            if (!name.empty())
                stats[std::string(type.substr(10)) + "." + std::string(name.substr(10))] = value;
        }

        return in.ok && !in.Remaining();
    }

    uint32_t BlockIdForState(uint32_t state) {
        const auto it = std::ranges::upper_bound(blocks, state, {}, &BlockRange::end);
        return it == std::end(blocks) ? UINT32_MAX : static_cast<uint32_t>(it - std::begin(blocks));
    }

    std::string_view BlockName(uint32_t state) {
        auto it = std::ranges::upper_bound(blocks, state, {}, &BlockRange::end);
        return it == std::end(blocks) ? std::string_view{} : it->name;
    }

    std::optional<SlabPlacement> PlaceSlab(std::string_view item, uint16_t clicked, uint16_t adjacent,
                                           int face, double height, bool replaceClicked) {
        if (!item.ends_with("_slab") || face < 0 || face > 5 || !std::isfinite(height))
            return std::nullopt;

        const auto block = std::ranges::find(blocks, item, &BlockRange::name);
        if (block == std::end(blocks) || !Properties(clicked))
            return std::nullopt;

        // The registry generator checks the order of the wet and dry pairs.
        const uint16_t top = block->end - 6;
        const uint16_t bottom = top + 2;
        const uint16_t doubled = bottom + 2;
        const bool upperHalf = height > 0.5;
        const bool side = face >= 2;

        if (clicked >= top && clicked < block->end) {
            const bool mergeBottom =
                clicked >= bottom && clicked < doubled && (face == 1 || (side && upperHalf));
            const bool mergeTop = clicked < bottom && (face == 0 || (side && !upperHalf));
            replaceClicked = mergeBottom || mergeTop;
        }

        const auto target = replaceClicked ? clicked : adjacent;
        const auto* traits = Properties(target);
        if (!traits)
            return std::nullopt;

        if (target >= top && target < doubled)
            return SlabPlacement{static_cast<uint16_t>(doubled + 1), replaceClicked};

        const auto name = BlockName(target);
        if (!replaceClicked && traits->contact != Contact::Air && name != "minecraft:water" &&
            name != "minecraft:lava")
            return std::nullopt;

        const bool placeTop = face == 0 || (side && upperHalf);
        const bool waterlogged = name == "minecraft:water" && traits->depth == 0;
        const auto first = placeTop ? top : bottom;
        return SlabPlacement{static_cast<uint16_t>(first + (waterlogged ? 0 : 1)), replaceClicked};
    }

    uint16_t CollisionState(uint32_t state, uint16_t base) {
        const auto shape = std::ranges::upper_bound(variants, state, {}, &ShapeRange::end);
        const auto variant = shape == std::end(variants) ? 0 : shape->variant;
        const auto name = BlockName(state);

        if (name == "minecraft:snow")
            return (78 << 4) | variant;

        if (name == "minecraft:dirt_path" || name == "minecraft:farmland")
            return 60 << 4;

        if (name.ends_with("_carpet") && base == 16)
            return 171 << 4;

        if (name.ends_with("_fence") && base == 16)
            return 85 << 4;

        if (name.ends_with("_fence_gate") && base == 16)
            return (107 << 4) | variant;

        if (name.ends_with("_door") && base == 16)
            return (64 << 4) | variant;

        if (name.ends_with("_trapdoor") && base == 16)
            return (96 << 4) | variant;

        if (name.ends_with("_stairs")) {
            if (base == 16)
                base = 67 << 4;

            return base | variant;
        }

        if (name.ends_with("_slab")) {
            if (base == 16)
                base = 44 << 4;

            // Double slabs precede their single slab in the legacy block table.
            if (variant == 16)
                return base - 16;
        }

        return base | variant;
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

    static bool ReadChatTypes(const json::Value& root, ChatTypes& types) {
        const auto* entries = RegistryEntries(root, "minecraft:chat_type");
        if (!entries)
            return true;

        if (!entries->IsArray())
            return false;

        for (const auto& entry : entries->array) {
            const auto* id = entry.Find("id");
            const auto* element = entry.Find("element");
            const auto* chat = element ? element->Find("chat") : nullptr;
            if (!id || !chat)
                return false;

            const auto number = id->NumberOr(-1);
            const auto* key = chat->Find("translation_key");
            const auto* parameters = chat->Find("parameters");
            if (number < 0 || number > INT32_MAX || std::trunc(number) != number || !key ||
                !key->IsString() || !parameters || !parameters->IsArray())
                return false;

            ChatType type;
            type.translation = key->string;
            for (const auto& parameter : parameters->array) {
                if (parameter.string == "sender")
                    type.parameters.push_back(ChatParameter::Sender);
                else if (parameter.string == "target")
                    type.parameters.push_back(ChatParameter::Target);
                else if (parameter.string == "content")
                    type.parameters.push_back(ChatParameter::Content);
                else
                    return false;
            }

            type.style = json::Value::MakeObject();
            if (const auto* style = chat->Find("style")) {
                if (const auto* color = style->Find("color"); color && color->IsString())
                    type.style.Set("color", *color);

                for (const auto name : {"bold", "italic", "underlined", "strikethrough", "obfuscated"}) {
                    if (const auto* flag = style->Find(name))
                        type.style.Set(name, json::Value(flag->NumberOr(0) != 0));
                }
            }

            if (!types.emplace(static_cast<uint32_t>(number), std::move(type)).second)
                return false;
        }

        return true;
    }

    static void ReadTrimEntries(const json::Value& root, const char* registry, const char* field,
                                std::unordered_map<std::string, std::string>& items) {
        const auto* entries = RegistryEntries(root, registry);
        if (!entries || !entries->IsArray())
            return;

        for (const auto& entry : entries->array) {
            const auto* name = entry.Find("name");
            const auto* element = entry.Find("element");
            const auto* item = element ? element->Find(field) : nullptr;
            if (name && name->IsString() && item && item->IsString())
                items.try_emplace(item->string, name->string);
        }
    }

    bool Registry(Reader& in, Dimensions& dimensions, Biomes& biomes, ChatTypes& chatTypes,
                  TrimRegistry* trims) {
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
            if (const auto* warm = element->Find("ultrawarm"))
                dim.ultraWarm = warm->NumberOr(0) != 0;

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

        if (dimensions.empty() || biomes.empty() || !ReadChatTypes(root, chatTypes))
            return false;

        if (trims) {
            *trims = {};
            ReadTrimEntries(root, "minecraft:trim_pattern", "template_item", trims->patterns);
            ReadTrimEntries(root, "minecraft:trim_material", "ingredient", trims->materials);
        }

        return true;
    }

    static json::Value SignFace(const json::Value& face) {
        auto result = json::Value::MakeObject();
        const auto* messages = face.Find("messages");

        if (messages && messages->IsArray()) {
            std::string text;
            for (size_t i = 0; i < std::min<size_t>(4, messages->array.size()); ++i) {
                if (i)
                    text += '\n';

                text += ChatText(messages->array[i].StringOr(""));
            }

            result.Set("Text", json::Value(std::move(text)));
        }

        if (const auto* glow = face.Find("has_glowing_text"))
            result.Set("IgnoreLighting", *glow);

        return result;
    }

    bool ReadBlockEntity(Reader& in, BlockEntityUpdate& update) {
        const auto type = in.Var();
        if (type >= std::size(block_entity_typeNames))
            return ReadNbtRoot(in);

        // A large optional tag can exceed the display decoder's node budget.
        // Consume its frame without discarding the rest of the column.
        Reader tag = in;
        json::Value data;
        if (!ReadJavaNbt(tag, data))
            return ReadNbtRoot(in);

        in = tag;
        if (data.IsNull())
            return true;

        const auto name = block_entity_typeNames[type];
        if (name == "minecraft:sign" || name == "minecraft:hanging_sign") {
            data.Set("id", json::Value("Sign"));
            if (const auto* front = data.Find("front_text"))
                data.Set("FrontText", SignFace(*front));

            if (const auto* back = data.Find("back_text"))
                data.Set("BackText", SignFace(*back));
        } else {
            data.Set("id", json::Value(std::string(name)));
        }

        update.data = std::move(data);
        return in.ok;
    }

    bool BiomeSections(Reader& in, int count, std::vector<std::array<uint16_t, 64>>& result) {
        if (count < 1 || count > 24)
            return false;

        Reader data{in.Array(2097152)};
        result.resize(count);
        for (auto& samples : result) {
            if (!Palette(data, samples))
                return false;
        }

        return in.ok && data.ok && !data.Remaining();
    }

    bool Sections(Reader& in, int count, std::vector<Section>& result,
                  std::vector<BlockEntityUpdate>& updates) {
        if (count < 1 || count > 24 || !ReadNbtRoot(in))
            return false;
        Reader data{in.Array(2097152)};
        result.resize(count);
        for (auto& section : result) {
            // The server can count a block and its fluid separately.
            data.U16();
            if (!Palette(data, section.cells) || !Palette(data, section.biomes))
                return false;
            if (std::ranges::any_of(section.cells, [](auto id) {
                    return id >= std::end(blocks)[-1].end;
                }))
                return false;
        }

        // Vanilla can allocate more bytes than its section writers use. The length
        // prefix already delimits the array, including its unused tail.
        if (!data.ok)
            return false;

        auto n = in.Var();
        if (n > in.Remaining() / 5)
            return false;
        updates.clear();
        for (uint32_t i = 0; i < n; ++i) {
            BlockEntityUpdate update;
            const auto offset = in.U8();
            update.x = offset >> 4;
            update.z = offset & 15;
            update.y = int16_t(in.U16());

            if (!ReadBlockEntity(in, update))
                return false;

            if (!update.data.IsNull())
                updates.push_back(std::move(update));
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

    std::string_view BannerPatternName(uint32_t id) {
        return id < std::size(banner_patternNames) ? banner_patternNames[id] : std::string_view{};
    }

    std::string_view SoundName(uint32_t id) {
        return id < std::size(sound_eventNames) ? sound_eventNames[id] : std::string_view{};
    }

    std::optional<Menu> MenuLayout(uint32_t id) {
        if (id >= std::size(menuNames))
            return std::nullopt;

        const auto name = menuNames[id];
        if (const auto* station = WorkstationFor(name))
            return Menu{name, static_cast<uint8_t>(station->slots)};

        if (name.starts_with("minecraft:generic_9x"))
            return Menu{"minecraft:chest", static_cast<uint8_t>((name.back() - '0') * 9)};

        if (name == "minecraft:shulker_box")
            return Menu{"minecraft:chest", 27};

        if (name == "minecraft:generic_3x3")
            return Menu{"minecraft:dispenser", 9};

        if (name == "minecraft:crafting")
            return Menu{"minecraft:crafting_table", 10};

        if (name == "minecraft:blast_furnace" || name == "minecraft:smoker" || name == "minecraft:furnace")
            return Menu{"minecraft:furnace", 3};

        if (name == "minecraft:enchantment")
            return Menu{"minecraft:enchanting_table", 2};

        if (name == "minecraft:merchant")
            return Menu{"minecraft:villager", 3};

        if (name == "minecraft:brewing_stand")
            return Menu{name, 5};

        if (name == "minecraft:hopper")
            return Menu{name, 5};

        if (name == "minecraft:anvil")
            return Menu{name, 3};

        if (name == "minecraft:beacon")
            return Menu{name, 1};

        return std::nullopt;
    }

    std::string_view ItemName(int id) {
        return unsigned(id) < std::size(itemNames) ? itemNames[id] : std::string_view{};
    }

    int ItemId(std::string_view name) {
        const auto item = std::ranges::find(itemNames, name);
        if (item == std::end(itemNames))
            return -1;

        return static_cast<int>(item - std::begin(itemNames));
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

    bool ReadMap(Reader& in, MapPatch& patch, bool& iconsChanged) {
        const auto id = in.Var();
        const auto scale = in.U8();
        in.U8(); // Locked
        iconsChanged = in.U8() != 0;

        std::vector<MapIcon> icons;
        if (iconsChanged) {
            const auto count = in.Var();
            if (count > in.Remaining() / 5)
                return false;

            for (uint32_t i = 0; i < count && in.ok; ++i) {
                MapIcon icon;
                icon.type = in.Var();
                icon.x = int8_t(in.U8());
                icon.z = int8_t(in.U8());
                icon.rotation = in.U8() & 15;
                if (in.U8())
                    in.String();

                icons.push_back(icon);
            }
        }

        // Rectangular patch data is unchanged from the older protocol.
        Writer common;
        common.Var(id);
        common.U8(scale);
        common.Var(0);
        common.Raw(in.Raw(in.Remaining()));

        Reader body{common.bytes};
        if (!in.ok || !ReadMapPatch(body, patch))
            return false;

        patch.icons = std::move(icons);
        return true;
    }

    static size_t ByteOffset(std::string_view text, uint32_t units) {
        size_t index = 0;
        while (units && index < text.size()) {
            const auto lead = static_cast<uint8_t>(text[index]);
            const unsigned width = lead < 0xf0 ? 1 : 2;
            if (units < width)
                return std::string_view::npos;

            units -= width;
            ++index;
            while (index < text.size() && (text[index] & 0xc0) == 0x80)
                ++index;
        }

        return units ? std::string_view::npos : index;
    }

    bool ReadSuggestions(Reader& in, std::string_view request, std::vector<std::string>& values) {
        const auto start = in.Var();
        const auto length = in.Var();
        const auto count = in.Var();
        if (!in.ok || count > in.Remaining() / 2)
            return false;

        const auto begin = ByteOffset(request, start);
        const auto end = ByteOffset(request, start + length);
        const auto word = request.find_last_of(' ') + 1;
        const bool valid = begin >= word && begin <= end && end <= request.size();

        for (uint32_t i = 0; i < count && in.ok; ++i) {
            auto text = in.String();
            if (in.U8())
                in.String(); // Optional tooltip

            if (valid && values.size() < 300) {
                std::string replacement(request.substr(word, begin - word));
                replacement += text;
                replacement += request.substr(end);
                values.push_back(std::move(replacement));
            }
        }

        return in.ok && !in.Remaining();
    }

    bool ReadOffers(Reader& in, std::vector<Trade>& offers) {
        const auto count = in.Var();
        if (!in.ok || count > in.Remaining() / 28)
            return false;

        std::vector<Trade> trades;
        for (uint32_t i = 0; i < count; ++i) {
            Trade trade;
            if (!ReadItem(in, trade.buy) || !ReadItem(in, trade.sell) || !ReadItem(in, trade.second))
                return false;

            trade.hasSecond = !Empty(trade.second);
            trade.disabled = in.U8() != 0;
            trade.uses = int32_t(in.U32());
            trade.maxUses = int32_t(in.U32());
            in.U32(); // Merchant experience
            const auto adjustment = int32_t(in.U32());
            const float multiplier = in.F32();
            const auto demand = int32_t(in.U32());

            if (!in.ok || !std::isfinite(multiplier))
                return false;

            if (trade.disabled)
                trade.uses = trade.maxUses;

            if (!Empty(trade.buy)) {
                const auto base = trade.buy.count;
                const float demandPrice = static_cast<float>(int64_t(base) * demand) * multiplier;
                const double price = double(base) + std::max(0.f, std::floor(demandPrice)) + adjustment;
                Count(trade.buy, static_cast<int>(std::clamp(price, 1.0, double(StackLimit(trade.buy.id)))));
            }

            trades.push_back(std::move(trade));
        }

        in.Var(); // Merchant level
        in.Var(); // Merchant experience
        in.U8();  // Show progress
        in.U8();  // Can restock
        if (!in.ok || in.Remaining())
            return false;

        offers = std::move(trades);
        return true;
    }

    bool WriteSign(Writer& out, int x, int y, int z, bool front, std::string_view text) {
        out.U64(Position(x, y, z));
        out.U8(front);

        for (int i = 0; i < 4; ++i) {
            const auto end = text.find('\n');
            const auto line = text.substr(0, end);
            if (Utf16Length(line) > 384)
                return false;

            out.String(line);
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        }

        return true;
    }

    bool ReadTeamUpdate(Reader& in, TeamUpdate& update) {
        TeamUpdate team;
        team.id = in.String();
        team.mode = in.U8();

        if (!in.ok || team.mode > 4)
            return false;

        if (team.mode == 0 || team.mode == 2) {
            team.display = ChatText(in.String());
            team.flags = in.U8();
            team.visibility = in.String(40 * 4);
            in.String(40 * 4); // Collision rule
            const auto color = in.Var();
            team.color = color < 16 ? static_cast<int>(color) : -1;
            team.prefix = ChatText(in.String());
            team.suffix = ChatText(in.String());
        }

        if (team.mode == 0 || team.mode == 3 || team.mode == 4) {
            const auto count = in.Var();
            if (!in.ok || count > in.Remaining())
                return false;

            for (uint32_t i = 0; i < count && in.ok; ++i)
                team.members.push_back(in.String());
        }

        if (!in.ok || in.Remaining())
            return false;

        update = std::move(team);
        return true;
    }

    bool MetadataFields(Reader& in, std::vector<Metadata>& fields, std::string_view entity) {
        const bool player = entity == "minecraft:player";
        const bool boat = entity == "minecraft:boat" || entity == "minecraft:chest_boat";
        const bool frame = entity == "minecraft:item_frame" || entity == "minecraft:glow_item_frame";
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
                if (index == 0 || index == 3 || (player && index == 8)) {
                    fields.push_back(field);
                } else if (index == 17 && player) {
                    field.index = 10;
                    fields.push_back(field);
                } else if (index == 15 && entity == "minecraft:armor_stand") {
                    field.index = 10;
                    fields.push_back(field);
                } else if (index == 17 && entity == "minecraft:sheep") {
                    field.index = 16;
                    fields.push_back(field);
                } else if (index == 16 && type == 8) {
                    field.index = 12;
                    field.integer = field.integer ? -1 : 0;
                    fields.push_back(field);
                } else if (boat && type == 8 && (index == 5 || index == 12 || index == 13)) {
                    field.type = 8;
                    fields.push_back(field);
                }
                break;

            case 1:
                field.integer = int32_t(in.Var());
                field.type = 1;
                if (index == 1 || (boat && index == 11)) {
                    fields.push_back(field);
                } else if ((index == 9 && frame) || (index == 16 && (entity == "minecraft:slime" ||
                                                                     entity == "minecraft:magma_cube"))) {
                    field.type = 0;
                    fields.push_back(field);
                }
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
                    field.index = frame ? 8 : 10;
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

            case 17: {
                ParticleBurst particle;
                uint32_t block = 0;
                if (!ReadParticleOptions(in, in.Var(), particle, block))
                    return false;

                break;
            }

            case 18:
                in.Var();
                in.Var();
                in.Var();
                break;

            case 19: {
                const auto encoded = in.Var();
                if (index == 9 && entity == "minecraft:firework_rocket") {
                    field.type = 19;
                    field.integer = encoded ? static_cast<int32_t>(encoded - 1) : -1;
                    fields.push_back(field);
                }

                break;
            }

            case 20:
                field.integer = static_cast<int32_t>(in.Var());
                if (player && index == 6) {
                    field.type = 20;
                    fields.push_back(field);
                }

                break;

            case 12:
            case 14:
            case 15:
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
                return false;
            }
        }

        return false;
    }

    Slot ItemStack(int id, int count) {
        if (id <= 0 || size_t(id) >= std::size(itemNames) || count < 0 || count > 127)
            return {};

        Slot item;
        item.count = count;
        static const auto mapping = LegacyItems();
        if (auto it = mapping.find(std::string(itemNames[id])); it != mapping.end()) {
            item.id = it->second.first;
            item.damage = it->second.second;
        } else
            item.id = 4096 + id;

        return item;
    }

    bool ReadItem(Reader& in, Slot& item) {
        item = {};
        if (!in.U8())
            return in.ok;

        const auto id = in.Var();
        const auto count = in.U8();
        if (!id || id >= std::size(itemNames) || count > 127)
            return false;

        item = ItemStack(int(id), count);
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
        if (id < 0)
            id = ItemId(java::ItemName(item.id, item.damage));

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
