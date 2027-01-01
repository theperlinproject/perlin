#include "world/level/storage/WorldStorage.hpp"

#include "protocol/Version.hpp"
#include "util/Json.hpp"
#include "util/LevelDat.hpp"
#include "util/Log.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "world/level/levelgen/GeneratorBiomes.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <unordered_map>

namespace perlin::server {
    namespace {
        constexpr int kStorageVersion = 10;

        std::vector<std::string> SplitLayers(const std::string& text) {
            std::vector<std::string> out;
            size_t start = 0;
            while (start <= text.size()) {
                const size_t comma = text.find(',', start);
                std::string item =
                    text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                if (!item.empty())
                    out.push_back(std::move(item));
                if (comma == std::string::npos)
                    break;
                start = comma + 1;
            }
            return out;
        }

        // "block*count,..." from the game's FlatWorldLayers JSON.
        std::string FlatLayersText(const std::string& jsonText) {
            const auto document = json::Document::Parse(jsonText);
            const json::View doc = json::Root(document);
            if (jsonText.empty() || !document)
                return {};
            std::string out;
            for (json::View l : doc["block_layers"].items()) {
                const std::string block = l["block_name"].str();
                if (block.empty())
                    continue;
                out += (out.empty() ? "" : ",") + block + "*" +
                       std::to_string(std::max<int64_t>(1, l["count"].int64(1)));
            }
            return out;
        }
    }

    namespace fs = std::filesystem;

    namespace {
        constexpr uint8_t kTagData3D = 43;
        constexpr uint8_t kTagVersion = 44;
        constexpr uint8_t kTagSubChunk = 47;
        constexpr uint8_t kTagFinalized = 54;
        constexpr uint8_t kTagLegacyVersion = 118;
        constexpr int kSubChunkFormat = 9;
        constexpr std::string_view kPlayerKey = "player_server_";
        constexpr std::string_view kGameOwnerKey = "~local_player";

        void PutLe32(std::string& out, uint32_t v) {
            for (int i = 0; i < 4; i++)
                out.push_back(static_cast<char>(v >> (8 * i)));
        }

        uint32_t GetLe32(std::string_view d, size_t at) {
            uint32_t v = 0;
            for (int i = 0; i < 4; i++)
                v |= static_cast<uint32_t>(static_cast<uint8_t>(d[at + static_cast<size_t>(i)])) << (8 * i);
            return v;
        }

        void Append(std::string& out, const std::vector<uint8_t>& bytes) {
            out.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }

        void WriteIndices(std::string& out, const ChunkCodec::WireCells& cells) {
            const unsigned bits = ChunkCodec::BitsFor(cells.palette.size());
            std::vector<uint8_t> packed{static_cast<uint8_t>(bits << 1)};
            ChunkCodec::PackIndices(packed, cells.indices, bits);
            Append(out, packed);
        }

        // The header and the packed indices of a storage; its palette follows.
        bool ReadIndices(std::string_view d, size_t& at, PaletteStorage& storage) {
            if (at >= d.size())
                return false;
            storage.bitsPerBlock = static_cast<uint8_t>(d[at++]) >> 1;
            storage.words.clear();
            if (storage.bitsPerBlock == 0)
                return true;
            const int perWord = 32 / std::min(storage.bitsPerBlock, 32);
            const size_t words = static_cast<size_t>((kCells + perWord - 1) / perWord);
            if (at + words * 4 > d.size())
                return false;
            storage.words.resize(words);
            for (size_t w = 0; w < words; w++, at += 4)
                storage.words[w] = GetLe32(d, at);
            return true;
        }

        void WritePaletteEntry(nbt::Writer& out, uint16_t id) {
            const BlockRegistry& registry = BlockRegistry::Instance();
            const StateList& states = registry.States(id);
            out.BeginRoot();
            out.PutString("name", registry.Name(id));
            out.BeginCompound("states");
            for (size_t i = 0; i < states.size(); i++) {
                const auto& [key, value] = states[i];
                // The states are sorted, and the last value of a key counts.
                if (i + 1 < states.size() && states[i + 1].first == key)
                    continue;
                if (const bool* b = std::get_if<bool>(&value))
                    out.PutByte(key, *b ? 1 : 0);
                else if (const int32_t* n = std::get_if<int32_t>(&value))
                    out.PutInt(key, *n);
                else
                    out.PutString(key, std::get<std::string>(value));
            }
            out.EndCompound();
            out.PutInt("version", WorldStorage::kBlockStateVersion);
            out.EndCompound();
        }

        uint16_t BlockFromPalette(const nbt::Value& entry) {
            std::string name = entry.String("name");
            if (name.empty())
                return BlockRegistry::kAir;
            if (!name.contains(':'))
                name = "minecraft:" + name;
            StateList states;
            if (const nbt::Value* s = entry.Find("states"))
                for (const auto& [key, v] : s->compound) {
                    if (v.type == nbt::Byte)
                        states.emplace_back(key, v.integer != 0);
                    else if (v.type == nbt::Int || v.type == nbt::Short || v.type == nbt::Long)
                        states.emplace_back(key, static_cast<int32_t>(v.integer));
                    else if (v.type == nbt::String)
                        states.emplace_back(key, v.text);
                }
            std::sort(states.begin(), states.end(), [](const auto& a, const auto& b) {
                return a.first < b.first;
            });
            return BlockRegistry::Instance().Intern(name, std::move(states));
        }

        // The block of the palette entry at `at`. Sections repeat a few blocks, so a thread knows its last ones.
        std::optional<uint16_t> ReadPaletteEntry(std::string_view d, size_t& at) {
            struct Known {
                std::string bytes;
                uint16_t block = BlockRegistry::kAir;
            };
            static thread_local std::array<Known, 64> known;
            static thread_local size_t oldest = 0;
            const std::string_view rest = d.substr(at);
            for (const Known& entry : known) {
                if (entry.bytes.empty())
                    break;
                if (rest.starts_with(entry.bytes)) {
                    at += entry.bytes.size();
                    return entry.block;
                }
            }
            nbt::Value entry;
            size_t used = 0;
            if (!nbt::Read(std::span(reinterpret_cast<const uint8_t*>(rest.data()), rest.size()),
                           nbt::Encoding::LittleEndian, entry, nullptr, &used) ||
                entry.String("name").empty())
                return std::nullopt;
            Known& slot = known[oldest++ % known.size()];
            slot = {std::string(rest.substr(0, used)), BlockFromPalette(entry)};
            at += used;
            return slot.block;
        }

        // Above the highest block of every column, from the bottom of the dimension; x first, then z.
        std::array<uint16_t, 256> Heights(int dimension, const ChunkColumn& column) {
            const DimensionRange range = RangeOf(dimension);
            std::array<uint16_t, 256> heights{};
            int open = 256;
            for (int s = range.SectionCount() - 1; s >= 0 && open > 0; s--) {
                const ChunkSection& section = column.SectionAt(range.FirstSection() + s);
                if (section.Uniform() && section.uniform == BlockRegistry::kAir)
                    continue;
                for (int y = 15; y >= 0 && open > 0; y--) {
                    if (!section.Uniform() && section.blocks.AllZero(y << 8, 256))
                        continue;
                    for (int cell = y << 8; cell < (y + 1) << 8; cell++) {
                        uint16_t& height = heights[static_cast<size_t>(SwapOrder(cell) >> 4)];
                        if (height == 0 && section.Block(cell) != BlockRegistry::kAir) {
                            height = static_cast<uint16_t>(s * 16 + y + 1);
                            open--;
                        }
                    }
                }
            }
            return heights;
        }

        std::string Bytes(const std::vector<uint8_t>& v) {
            return std::string(reinterpret_cast<const char*>(v.data()), v.size());
        }
    }

    std::string WorldStorage::ChunkKey(int dimension, ChunkPos pos, uint8_t tag) {
        std::string key;
        PutLe32(key, static_cast<uint32_t>(pos.x));
        PutLe32(key, static_cast<uint32_t>(pos.z));
        if (dimension != kOverworld)
            PutLe32(key, static_cast<uint32_t>(dimension));
        key.push_back(static_cast<char>(tag));
        return key;
    }

    bool WorldStorage::Open(const std::string& worldDir, std::string& error) {
        dir = worldDir;
        std::error_code ec;
        firstSession = !fs::exists(fs::path(worldDir) / "db" / "CURRENT", ec) && !ec;
        for (auto& chunks : written)
            chunks.clear();
        fs::create_directories(fs::path(worldDir) / "db", ec);
        if (ec) {
            error = "cannot create " + worldDir + ": " + ec.message();
            return false;
        }
        return db.Open((fs::path(worldDir) / "db").string(), error);
    }

    WorldStorage::~WorldStorage() {
        Close();
    }

    void WorldStorage::Close() {
        {
            std::lock_guard lock(saveMutex);
            saverStopping = true;
        }
        saveWake.notify_all();
        if (saver.joinable()) {
            saver.join();
        }
        saverStopping = false;
        db.Close();
    }

    void WorldStorage::QueueChunk(int dimension, ChunkPos pos, std::shared_ptr<const ChunkColumn> column) {
        if (!db.IsOpen() || !column) {
            return;
        }
        std::lock_guard lock(saveMutex);
        queued[{dimension, pos.x, pos.z}] = std::move(column);
        WakeSaver();
    }

    void WorldStorage::FlushSoon() {
        std::lock_guard lock(saveMutex);
        flushWanted = true;
        WakeSaver();
    }

    // Called with the mutex held.
    void WorldStorage::WakeSaver() {
        if (!saver.joinable()) {
            saver = std::thread([this] {
                SaverLoop();
            });
        }
        saveWake.notify_one();
    }

    void WorldStorage::SaverLoop() {
        constexpr size_t kChunksPerCommit = 64;
        std::unique_lock lock(saveMutex);
        for (;;) {
            saveWake.wait(lock, [&] {
                return saverStopping || flushWanted || !queued.empty();
            });
            if (queued.empty() && !flushWanted) {
                return;
            }
            flushWanted = false;
            writing.swap(queued);
            lock.unlock();
            std::string error;
            size_t count = 0;
            for (const auto& [key, column] : writing) {
                const auto [dimension, x, z] = key;
                SaveChunk(dimension, {x, z}, *column);
                if (++count % kChunksPerCommit == 0) {
                    db.Commit(&error);
                }
            }
            if (!db.Commit(&error)) {
                LogError("perlite", "Saving the world failed: {}", error);
            }
            lock.lock();
            writing.clear();
            saveIdle.notify_all();
        }
    }

    bool WorldStorage::Flush(std::string* error) {
        {
            std::unique_lock lock(saveMutex);
            saveIdle.wait(lock, [&] {
                return queued.empty() && writing.empty();
            });
        }
        return db.Commit(error);
    }

    void WorldStorage::EncodeSubChunk(const ChunkColumn& column, int section, int yIndex, std::string& out) {
        out.clear();
        const ChunkSection& s = column.SectionAt(section);
        out.push_back(static_cast<char>(kSubChunkFormat));
        out.push_back(s.liquid.Empty() ? 1 : 2);
        out.push_back(static_cast<char>(static_cast<int8_t>(yIndex)));
        const auto layer = [&](const Cells16& cells, uint16_t uniform) {
            const ChunkCodec::WireCells wire = ChunkCodec::ToWire(cells, uniform);
            WriteIndices(out, wire);
            PutLe32(out, static_cast<uint32_t>(wire.palette.size()));
            nbt::Writer palette(nbt::Encoding::LittleEndian);
            for (const uint16_t id : wire.palette)
                WritePaletteEntry(palette, id);
            Append(out, palette.Bytes());
        };
        layer(s.blocks, s.uniform);
        if (!s.liquid.Empty())
            layer(s.liquid, BlockRegistry::kAir);
    }

    bool WorldStorage::DecodeSubChunk(std::string_view d, SectionBlocks& out) {
        out = {};
        if (d.empty())
            return false;
        size_t at = 0;
        const uint8_t format = static_cast<uint8_t>(d[at++]);
        int layers = 1;
        if (format == 8 || format == 9) {
            if (at >= d.size())
                return false;
            layers = static_cast<uint8_t>(d[at++]);
            if (format == 9) {
                if (at >= d.size())
                    return false;
                ++at;
            }
        } else if (format != 1) {
            return false;
        }
        if (layers == 0)
            return at == d.size();
        if (layers > 2)
            return false;
        const auto layer = [&](std::array<uint16_t, kCells>& cells) {
            PaletteStorage storage;
            if (!ReadIndices(d, at, storage))
                return false;
            // Persistent singleton palettes can omit the length, as BDS does;
            // older Perlite saves wrote a LE32 length of one even at zero bits.
            uint32_t count = 1;
            if (storage.bitsPerBlock != 0 || (at + 4 <= d.size() && GetLe32(d, at) == 1)) {
                if (at + 4 > d.size())
                    return false;
                count = GetLe32(d, at);
                at += 4;
            }
            if (count == 0 || count > kCells || (storage.bitsPerBlock == 0 && count != 1))
                return false;
            for (uint32_t i = 0; i < count; i++) {
                const std::optional<uint16_t> block = ReadPaletteEntry(d, at);
                if (!block)
                    return false;
                storage.palette.push_back(*block);
            }
            ChunkCodec::CellIndices indices;
            if (!ChunkCodec::ExpandIndices(storage, indices))
                return false;
            for (size_t i = 0; i < cells.size(); i++)
                cells[i] = static_cast<uint16_t>(storage.palette[indices[i]]);
            return true;
        };
        std::array<uint16_t, kCells> blocks, liquid;
        if (!layer(blocks) || (layers == 2 && !layer(liquid)) || at != d.size())
            return false;
        out = SectionBlocks::FromWire(blocks.data(), layers == 2 ? liquid.data() : nullptr);
        return true;
    }

    bool WorldStorage::LoadChunk(int dimension, ChunkPos pos, ChunkColumn& out) {
        if (!db.IsOpen())
            return false;
        {
            std::lock_guard lock(saveMutex);
            for (const Chunks* saves : {&queued, &writing}) {
                if (const auto it = saves->find({dimension, pos.x, pos.z}); it != saves->end()) {
                    out = it->second->Clone();
                    return true;
                }
            }
        }
        std::string version;
        const std::string first = ChunkKey(dimension, pos, kTagData3D);
        if (!db.Get(ChunkKey(dimension, pos, kTagVersion), version) &&
            !db.Get(ChunkKey(dimension, pos, kTagLegacyVersion), version))
            return false;
        const DimensionRange range = RangeOf(dimension);
        db.Scan(first, ChunkKey(dimension, pos, kTagSubChunk + 1),
                [&](std::string_view key, std::string_view value) {
                    if (key == first) {
                        if (!DecodeBiomeData(value, dimension, out))
                            LogWarn("perlite", "Invalid Data3D biome storage in chunk {},{}", pos.x, pos.z);
                        return;
                    }
                    if (key.size() != first.size() + 1 || key[first.size() - 1] != kTagSubChunk)
                        return;
                    const int yIndex = static_cast<int8_t>(key.back());
                    if (yIndex * 16 < range.minY || yIndex * 16 > range.MaxY())
                        return;
                    SectionBlocks blocks;
                    if (!DecodeSubChunk(value, blocks)) {
                        LogWarn("perlite", "Invalid subchunk storage in chunk {},{} section {}", pos.x, pos.z,
                                yIndex);
                        blocks = {};
                    }
                    out.SetSection(yIndex - (kMinY >> 4), std::move(blocks));
                });
        out.Pack();
        return true;
    }

    bool WorldStorage::DecodeBiomeData(std::string_view value, int dimension, ChunkColumn& out) {
        // The 512-byte heightmap is followed by one paletted biome storage per subchunk.
        // BDS uses 0xFF to repeat the previous section and can mark storage headers as
        // runtime palettes (low bit 1). Preserve every cell; do not coarsen to quarts.
        if (value.size() <= 512)
            return false;
        const DimensionRange range = RangeOf(dimension);
        size_t at = 512;
        PaletteStorage storage;
        ChunkCodec::CellIndices indices;
        std::vector<ChunkSection> sections;
        sections.reserve(range.SectionCount());
        for (int s = 0; s < range.SectionCount(); ++s) {
            if (at >= value.size())
                return false;
            if (static_cast<uint8_t>(value[at]) == 0xFF) {
                if (sections.empty())
                    return false;
                ++at;
                const ChunkSection& below = sections.back();
                ChunkSection same;
                same.ShareBiomes(below);
                sections.push_back(std::move(same));
                continue;
            }
            if (!ReadIndices(value, at, storage) || at + 4 > value.size())
                return false;
            const uint32_t n = storage.bitsPerBlock == 0 ? 1 : GetLe32(value, at);
            if (storage.bitsPerBlock != 0)
                at += 4;
            if (n == 0 || n > 256 || n > (value.size() - at) / 4)
                return false;
            storage.palette.clear();
            for (uint32_t i = 0; i < n; ++i, at += 4) {
                const auto id = GetLe32(value, at);
                if (id > 255)
                    return false;
                storage.palette.push_back(static_cast<int32_t>(id));
            }
            ChunkSection& section = sections.emplace_back();
            if (storage.bitsPerBlock == 0) {
                section.FillBiomes(static_cast<uint8_t>(storage.palette[0]));
                continue;
            }
            if (!ChunkCodec::ExpandIndices(storage, indices))
                return false;
            std::array<uint8_t, kCells> decoded;
            const uint16_t* index = indices.data();
            for (int x = 0; x < 16; ++x)
                for (int z = 0; z < 16; ++z)
                    for (int y = 0; y < 16; ++y)
                        decoded[static_cast<size_t>(CellIndex(x, y, z))] =
                            static_cast<uint8_t>(storage.palette[*index++]);
            section.SetBiomes(decoded.data());
        }
        // Apply only after validating the complete range, so truncated/corrupt records
        // cannot partially replace a valid biome map.
        for (int s = 0; s < range.SectionCount(); ++s)
            out.SetBlockBiomes(range.FirstSection() + s, sections[static_cast<size_t>(s)]);
        for (int x = 0; x < 16; ++x)
            for (int z = 0; z < 16; ++z) {
                const int y = std::clamp(64, range.minY, range.MaxY());
                const auto id = out.BlockNetBiome(x, y, z);
                out.SetBiome(x, z, GeneratorBiomeOf(id), id);
            }
        return true;
    }

    std::string WorldStorage::EncodeBiomeData(int dimension, const ChunkColumn& column) {
        const DimensionRange range = RangeOf(dimension);
        std::string data3d;
        for (const uint16_t height : Heights(dimension, column)) {
            data3d.push_back(static_cast<char>(height));
            data3d.push_back(static_cast<char>(height >> 8));
        }
        // Bedrock stores 4096 biome indices in each section, not a 4^3 quart grid;
        // 0xFF repeats the section below.
        std::string previous;
        for (int s = 0; s < range.SectionCount(); s++) {
            const ChunkSection& section = column.SectionAt(range.FirstSection() + s);
            if (s > 0) {
                const ChunkSection& below = column.SectionAt(range.FirstSection() + s - 1);
                if (section.biomes == below.biomes &&
                    (section.biomes || section.uniformBiome == below.uniformBiome)) {
                    data3d += static_cast<char>(0xFF);
                    continue;
                }
            }
            const ChunkCodec::WireCells wire = ChunkCodec::BiomesToWire(section);
            std::string storage;
            WriteIndices(storage, wire);
            if (wire.palette.size() > 1)
                PutLe32(storage, static_cast<uint32_t>(wire.palette.size()));
            for (const uint16_t id : wire.palette)
                PutLe32(storage, id);
            if (s > 0 && storage == previous) {
                data3d += static_cast<char>(0xFF);
            } else {
                data3d += storage;
                previous = std::move(storage);
            }
        }
        return data3d;
    }

    void WorldStorage::SaveChunk(int dimension, ChunkPos pos, const ChunkColumn& column) {
        if (!db.IsOpen())
            return;
        db.Put(ChunkKey(dimension, pos, kTagVersion), std::string(1, static_cast<char>(kChunkVersion)));
        const DimensionRange range = RangeOf(dimension);
        // Nothing to delete for a chunk that a new database has not seen yet.
        const bool unknown = firstSession && written[static_cast<size_t>(dimension)].insert(pos).second;
        std::string encoded;
        for (int s = 0; s < range.SectionCount(); s++) {
            const int section = range.FirstSection() + s;
            const int yIndex = (range.minY >> 4) + s;
            std::string key = ChunkKey(dimension, pos, kTagSubChunk);
            key.push_back(static_cast<char>(static_cast<int8_t>(yIndex)));
            if (const ChunkSection& blocks = column.SectionAt(section);
                blocks.Uniform() && blocks.uniform == BlockRegistry::kAir && blocks.liquid.Empty()) {
                if (!unknown)
                    db.Delete(key);
                continue;
            }
            EncodeSubChunk(column, section, yIndex, encoded);
            db.Put(key, encoded);
        }
        db.Put(ChunkKey(dimension, pos, kTagData3D), EncodeBiomeData(dimension, column));
        std::string finalized;
        PutLe32(finalized, 2);
        db.Put(ChunkKey(dimension, pos, kTagFinalized), finalized);
    }

    nbt::Value WorldStorage::LevelTags(const LevelInfo& info) {
        nbt::Value root = nbt::Value::Make(nbt::Compound);
        root.SetString("LevelName", info.name);
        root.SetLong("RandomSeed", static_cast<int64_t>(info.seed));
        root.SetInt("SpawnX", info.spawnX);
        root.SetInt("SpawnY", info.spawnY);
        root.SetInt("SpawnZ", info.spawnZ);
        root.SetLong("Time", info.time);
        root.SetLong("currentTick", info.currentTick);
        root.SetInt("GameType", info.gameType);
        root.SetInt("Difficulty", info.difficulty);
        root.SetInt("Generator", info.generator);
        if (!info.perliteGenerator.empty())
            root.SetString("PerliteGenerator", info.perliteGenerator);
        root.SetInt("StorageVersion", kStorageVersion);
        root.SetInt("NetworkVersion", kBedrockProtocol);
        root.SetInt("Platform", 2);
        root.SetLong("LastPlayed",
                     static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count()));
        root.SetFloat("rainLevel", info.raining ? 1.0f : 0.0f);
        root.SetInt("rainTime", info.raining ? 6000 : 0);
        root.SetFloat("lightningLevel", info.thundering ? 1.0f : 0.0f);
        root.SetInt("lightningTime", info.thundering ? 6000 : 0);
        root.SetByte("commandsEnabled", info.commandsEnabled ? 1 : 0);
        root.SetByte("IsHardcore", info.hardcore ? 1 : 0);
        if (!info.flatLayers.empty()) {
            // The game's own form: a JSON text of the layers, bottom up.
            std::string text = "{\"biome_id\":1,\"block_layers\":[";
            bool first = true;
            for (const std::string& item : SplitLayers(info.flatLayers)) {
                const size_t star = item.find('*');
                const std::string block = item.substr(0, star);
                const std::string count = star == std::string::npos ? "1" : item.substr(star + 1);
                text += std::string(first ? "" : ",") + "{\"block_name\":\"" + block +
                        "\",\"count\":" + count + "}";
                first = false;
            }
            text +=
                "],\"encoding_version\":6,\"structure_options\":null,\"world_version\":\"version.post_1_18\"}\n";
            root.SetString("FlatWorldLayers", text);
        }
        root.SetByte("GenerateStructures", info.generateStructures ? 1 : 0);
        root.SetString("BiomeOverride", "");
        root.SetByte("hasBeenLoadedInCreative", info.gameType == 1 ? 1 : 0);
        for (const char* key : {"lastOpenedWithVersion", "MinimumCompatibleClientVersion"}) {
            nbt::Value list = nbt::Value::Make(nbt::List);
            list.listType = nbt::Int;
            std::istringstream version(kBedrockVersion);
            for (std::string part; std::getline(version, part, '.');) {
                nbt::Value n = nbt::Value::Make(nbt::Int);
                n.integer = std::stoi(part);
                list.list.push_back(n);
            }
            list.list.resize(5, nbt::Value::Make(nbt::Int));
            root.Set(key, std::move(list));
        }
        for (const auto& [name, value] : info.boolRules)
            root.SetByte(name, value ? 1 : 0);
        for (const auto& [name, value] : info.intRules)
            root.SetInt(name, value);
        return root;
    }

    void WorldStorage::ReadLevelTags(const nbt::Value& root, LevelInfo& info) {
        info.name = root.String("LevelName", info.name);
        info.seed = static_cast<uint64_t>(root.Int("RandomSeed", static_cast<int64_t>(info.seed)));
        info.spawnX = static_cast<int>(root.Int("SpawnX", info.spawnX));
        info.spawnY = static_cast<int>(root.Int("SpawnY", info.spawnY));
        info.spawnZ = static_cast<int>(root.Int("SpawnZ", info.spawnZ));
        info.time = root.Int("Time", info.time);
        info.currentTick = root.Int("currentTick", info.currentTick);
        info.gameType = static_cast<int>(root.Int("GameType", info.gameType));
        info.difficulty = static_cast<int>(root.Int("Difficulty", info.difficulty));
        info.generator = static_cast<int>(root.Int("Generator", info.generator));
        info.perliteGenerator = root.String("PerliteGenerator", "");
        info.commandsEnabled = root.Int("commandsEnabled", 1) != 0;
        info.hardcore = root.Int("IsHardcore", 0) != 0;
        info.flatLayers = FlatLayersText(root.String("FlatWorldLayers", ""));
        info.generateStructures = root.Int("GenerateStructures", 1) != 0;
        info.raining = root.Real("rainLevel", 0) > 0.0;
        info.thundering = root.Real("lightningLevel", 0) > 0.0;
        for (const auto& [key, v] : root.compound) {
            if (key.empty() || !std::islower(static_cast<unsigned char>(key[0])))
                continue;
            if (key == "currentTick" || key == "commandsEnabled" || key == "IsHardcore" ||
                key == "lastOpenedWithVersion" || key == "rainLevel" || key == "rainTime" ||
                key == "lightningLevel" || key == "lightningTime" || key == "hasBeenLoadedInCreative")
                continue;
            if (v.type == nbt::Byte)
                info.boolRules.emplace_back(key, v.integer != 0);
            else if (v.type == nbt::Int)
                info.intRules.emplace_back(key, static_cast<int>(v.integer));
        }
    }

    bool WorldStorage::LoadLevel(LevelInfo& info) const {
        nbt::Value root;
        uint32_t version = 0;
        const fs::path level = fs::path(dir) / "level.dat", previous = fs::path(dir) / "level.dat_old";
        if (!ReadLevelDat(level, root, version)) {
            if (!ReadLevelDat(previous, root, version))
                return false;
            LogWarn("perlite", "level.dat of {} is damaged; using the one of the save before", dir);
        }
        ReadLevelTags(root, info);
        return true;
    }

    bool WorldStorage::SaveLevel(const LevelInfo& info) const {
        if (dir.empty())
            return false;
        const fs::path target = fs::path(dir) / "level.dat";
        std::error_code ec;
        if (fs::exists(target, ec))
            fs::copy_file(target, fs::path(dir) / "level.dat_old", fs::copy_options::overwrite_existing, ec);
        if (!WriteLevelDat(target, LevelTags(info), kStorageVersion))
            return false;
        std::ofstream(fs::path(dir) / "levelname.txt", std::ios::trunc) << info.name;
        return true;
    }

    bool WorldStorage::LoadPlayer(const std::string& id, nbt::Value& data) const {
        std::string value;
        if (!db.Get(std::string(kPlayerKey) + id, value))
            return false;
        return nbt::Read(
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(value.data()), value.size()),
            nbt::Encoding::LittleEndian, data);
    }

    bool WorldStorage::LoadGameOwner(nbt::Value& data) const {
        std::string value;
        if (!db.Get(std::string(kGameOwnerKey), value) ||
            !nbt::Read(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(value.data()), value.size()),
                       nbt::Encoding::LittleEndian, data))
            return false;
        ConvertGameOwner(data);
        return true;
    }

    void WorldStorage::ConvertGameOwner(nbt::Value& data) {
        // The game saves the height of the eyes.
        constexpr double kEyes = 1.62;
        if (nbt::Value* pos = data.Find("Pos"); pos && pos->list.size() == 3)
            pos->list[1].real -= kEyes;
        // No spawn point of their own.
        if (data.Int("SpawnY", INT32_MIN) == INT32_MIN)
            std::erase_if(data.compound, [](const nbt::Value::Entry& entry) {
                return entry.first == "SpawnX" || entry.first == "SpawnY" || entry.first == "SpawnZ";
            });
        // These lists hold every slot in order and do not number them.
        for (const char* name : {"Armor", "Offhand"})
            if (nbt::Value* worn = data.Find(name))
                for (size_t i = 0; i < worn->list.size(); ++i)
                    worn->list[i].SetByte("Slot", static_cast<int8_t>(i));
        const nbt::Value* attributes = data.Find("Attributes");
        if (!attributes)
            return;
        std::vector<std::pair<const char*, float>> found;
        for (const nbt::Value& attribute : attributes->list) {
            const std::string name = attribute.String("Name");
            const auto current = static_cast<float>(attribute.Real("Current"));
            if (name == "minecraft:health")
                found.emplace_back("Health", current);
            else if (name == "minecraft:player.saturation")
                found.emplace_back("Saturation", current);
            else if (name == "minecraft:player.exhaustion")
                found.emplace_back("Exhaustion", current);
            else if (name == "minecraft:player.hunger")
                found.emplace_back("Food", current);
        }
        for (const auto& [name, value] : found) {
            if (std::string_view(name) == "Food")
                data.SetInt(name, static_cast<int32_t>(value));
            else
                data.SetFloat(name, value);
        }
    }

    void WorldStorage::SavePlayer(const std::string& id, const nbt::Value& data) {
        std::vector<uint8_t> bytes;
        nbt::Write(data, nbt::Encoding::LittleEndian, bytes);
        db.Put(std::string(kPlayerKey) + id, Bytes(bytes));
    }

    std::vector<std::string> WorldStorage::PlayerIds() const {
        std::vector<std::string> ids;
        std::string end(kPlayerKey);
        ++end.back();
        db.Scan(kPlayerKey, end, [&](std::string_view key, std::string_view) {
            ids.emplace_back(key.substr(kPlayerKey.size()));
        });
        return ids;
    }

    bool WorldStorage::LoadActors(int dimension, nbt::Value& data) const {
        std::string value;
        bool missing = false;
        if (!db.Get("perlite:actors:v1:" + std::to_string(dimension), value, missing)) {
            if (!missing)
                return false;
            data = nbt::Value::Make(nbt::Compound);
            data.SetInt("Version", 1);
            auto list = nbt::Value::Make(nbt::List);
            list.listType = nbt::Compound;
            data.Set("Actors", std::move(list));
            return true;
        }
        if (value.size() > 64 * 1024 * 1024)
            return false;
        size_t used = 0;
        return nbt::Read(
                   std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(value.data()), value.size()),
                   nbt::Encoding::LittleEndian, data, nullptr, &used) &&
               used == value.size();
    }
    void WorldStorage::SaveActors(int dimension, const nbt::Value& data) {
        std::vector<uint8_t> bytes;
        nbt::Write(data, nbt::Encoding::LittleEndian, bytes);
        if (bytes.size() > 64 * 1024 * 1024) {
            LogError("perlite", "Actor snapshot exceeds 64 MiB; preserving the previous saved snapshot");
            return;
        }
        db.Put("perlite:actors:v1:" + std::to_string(dimension), Bytes(bytes));
    }

    std::vector<nbt::Value> WorldStorage::LoadBlockEntities(int dimension, ChunkPos pos) const {
        std::vector<nbt::Value> out;
        std::string value;
        if (!db.Get(ChunkKey(dimension, pos, 49), value))
            return out;
        size_t at = 0;
        while (at < value.size()) {
            nbt::Value entity;
            size_t used = 0;
            const std::span<const uint8_t> rest(reinterpret_cast<const uint8_t*>(value.data()) + at,
                                                value.size() - at);
            if (!nbt::Read(rest, nbt::Encoding::LittleEndian, entity, nullptr, &used) || used == 0)
                break;
            at += used;
            out.push_back(std::move(entity));
        }
        return out;
    }

    void WorldStorage::SaveBlockEntities(int dimension, ChunkPos pos,
                                         const std::vector<nbt::Value>& entities) {
        const std::string key = ChunkKey(dimension, pos, 49);
        if (entities.empty()) {
            db.Delete(key);
            return;
        }
        std::vector<uint8_t> bytes;
        for (const nbt::Value& e : entities)
            nbt::Write(e, nbt::Encoding::LittleEndian, bytes);
        db.Put(key, Bytes(bytes));
    }
}
