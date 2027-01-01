#include "client/systems/replay/ReplayFormat.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>

#include <miniz.h>

#include "util/Paths.hpp"
#include "client/systems/actor/LocalActor.hpp"
#include "client/systems/replay/PacketRecording.hpp"

namespace perlin::replay {
    namespace fs = std::filesystem;

    namespace {
        enum : uint32_t {
            kLogin = 1,
            kPlayStatus = 2,
            kServerToClientHandshake = 3,
            kClientToServerHandshake = 4,
            kDisconnect = 5,
            kResourcePacksInfo = 6,
            kResourcePackStack = 7,
            kResourcePackClientResponse = 8,
            kSetTime = 10,
            kStartGame = 11,
            kAddPlayer = 12,
            kAddActor = 13,
            kRemoveActor = 14,
            kAddItemActor = 15,
            kMoveActorAbsolute = 18,
            kMovePlayer = 19,
            kUpdateBlock = 21,
            kMobEffect = 28,
            kUpdateAttributes = 29,
            kMobEquipment = 31,
            kMobArmorEquipment = 32,
            kPlayerHotbar = 48,
            kInventoryContent = 49,
            kInventorySlot = 50,
            kSetActorData = 39,
            kSetActorMotion = 40,
            kSetSpawnPosition = 43,
            kChangeDimension = 61,
            kSetDifficulty = 60,
            kSetPlayerGameType = 62,
            kPlayerList = 63,
            kPlayerSkin = 93,
            kLevelChunk = 58,
            kBossEvent = 74,
            kRemoveObjective = 106,
            kSetDisplayObjective = 107,
            kSetScore = 108,
            kGameRulesChanged = 72,
            kResourcePackDataInfo = 82,
            kResourcePackChunkData = 83,
            kUpdateBlockSynced = 110,
            kMoveActorDelta = 111,
            kNetworkChunkPublisher = 121,
            kNetworkSettings = 143,
            kSubChunk = 174,
            kUpdateSubChunkBlocks = 172,
        };

        bool ReadVarU(const std::vector<uint8_t>& b, size_t& pos, uint64_t& out) {
            out = 0;
            for (int shift = 0; shift < 70; shift += 7) {
                if (pos >= b.size())
                    return false;
                const uint8_t c = b[pos++];
                out |= static_cast<uint64_t>(c & 0x7F) << shift;
                if (!(c & 0x80))
                    return true;
            }
            return false;
        }
        bool ReadZigZag(const std::vector<uint8_t>& b, size_t& pos, uint64_t& out) {
            uint64_t v;
            if (!ReadVarU(b, pos, v))
                return false;
            out = (v >> 1) ^ (~(v & 1) + 1);
            return true;
        }
        bool ReadText(const std::vector<uint8_t>& b, size_t& pos, std::string& out) {
            uint64_t length;
            if (!ReadVarU(b, pos, length) || length > b.size() - pos)
                return false;
            out.assign(b.begin() + static_cast<long>(pos), b.begin() + static_cast<long>(pos + length));
            pos += static_cast<size_t>(length);
            return true;
        }
        struct ActorIds {
            uint64_t unique = 0, runtime = 0;
        };
        // Of a packet that adds an actor. That of a player has no unique number.
        std::optional<ActorIds> AddedActor(uint32_t id, const std::vector<uint8_t>& body) {
            ActorIds out;
            size_t pos = 0;
            if (id == kAddActor || id == kAddItemActor) {
                if (ReadZigZag(body, pos, out.unique) && ReadVarU(body, pos, out.runtime))
                    return out;
            } else if (id == kAddPlayer) {
                constexpr size_t kUuidBytes = 16;
                pos = kUuidBytes;
                std::string name;
                if (body.size() > kUuidBytes && ReadText(body, pos, name) &&
                    ReadVarU(body, pos, out.runtime)) {
                    out.unique = out.runtime;
                    return out;
                }
            }
            return std::nullopt;
        }
        void PutU32(std::vector<uint8_t>& o, uint32_t v) {
            for (int i = 0; i < 4; i++)
                o.push_back(static_cast<uint8_t>(v >> (8 * i)));
        }
        uint32_t GetU32(const uint8_t* p) {
            return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
                   static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
        }
        // Recording follows elapsed real time, independently of the virtual
        // clock used to play a recording back.
        int64_t RecordingClockMs() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }
        constexpr size_t kRecordingFlushBytes = 4u << 20;
        constexpr uint32_t kRecordingFlushMs = 15000;
        constexpr size_t kChunkByteCap = 384u << 20;
        constexpr size_t kListByteCap = 24u << 20;
        constexpr size_t kHudByteCap = 1u << 20;
        constexpr size_t kBlockUpdateCap = 120000;
        constexpr uint64_t kActorUpdateStride = 131;
        constexpr uint32_t kActorUpdates[] = {kSetActorData,   kMobEffect,         kUpdateAttributes,
                                              kMobEquipment,   kMobArmorEquipment, kMoveActorAbsolute,
                                              kMoveActorDelta, kMovePlayer,        kSetActorMotion};

        struct ZipHolder {
            mz_zip_archive za{};
            bool open = false;
            ~ZipHolder() {
                if (open)
                    mz_zip_reader_end(&za);
            }
        };
        ArchiveFile Extract(mz_zip_archive& za, const std::string& name) {
            const int idx = mz_zip_reader_locate_file(&za, name.c_str(), nullptr, 0);
            if (idx < 0)
                return {};
            size_t size = 0;
            void* mem = mz_zip_reader_extract_to_heap(&za, static_cast<mz_uint>(idx), &size, 0);
            if (!mem)
                return {};
            return {std::shared_ptr<const uint8_t>(static_cast<uint8_t*>(mem), mz_free), size};
        }
        std::string_view Text(const ArchiveFile& file) {
            return {reinterpret_cast<const char*>(file.data.get()), file.size};
        }
        json::Value PoseJson(const Pose& p) {
            json::Value o = json::Value::MakeObject();
            o.Set("x", json::Value(static_cast<double>(p.x)));
            o.Set("y", json::Value(static_cast<double>(p.y)));
            o.Set("z", json::Value(static_cast<double>(p.z)));
            o.Set("yaw", json::Value(static_cast<double>(p.yaw)));
            o.Set("pitch", json::Value(static_cast<double>(p.pitch)));
            o.Set("known", json::Value(p.known));
            return o;
        }
    }

    std::string ReplayDirectory() {
        return paths::DataDir() + "/replays";
    }

    std::string SafeFileName(const std::string& name) {
        std::string out;
        for (unsigned char c : name) {
            if (c < 32 || std::strchr("<>:\"/\\|?*", c))
                out += '_';
            else
                out += static_cast<char>(c);
        }
        while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
            out.pop_back();
        if (out.empty())
            out = "replay";
        if (out.size() > 80)
            out.resize(80);
        return out;
    }

    json::Value Metadata::ToJson() const {
        json::Value j = json::Value::MakeObject();
        j.Set("format", json::Value("perlinreplay"));
        j.Set("version", json::Value(version));
        j.Set("name", json::Value(name));
        j.Set("server", json::Value(server));
        j.Set("gameVersion", json::Value(gameVersion));
        j.Set("playerName", json::Value(playerName));
        if (!playerUuid.empty())
            j.Set("playerUuid", json::Value(playerUuid));
        j.Set("perlinVersion", json::Value(perlinVersion));
        j.Set("protocol", json::Value(protocol));
        j.Set("createdUnix", json::Value(static_cast<double>(createdUnix)));
        j.Set("durationMs", json::Value(static_cast<double>(durationMs)));
        j.Set("localRuntimeId", json::Value(static_cast<double>(localRuntimeId)));
        j.Set("startPose", PoseJson(startPose));
        json::Value cs = json::Value::MakeArray();
        for (const ChunkInfo& c : chunks) {
            json::Value o = json::Value::MakeObject();
            o.Set("file", json::Value(c.file));
            o.Set("start", json::Value(static_cast<double>(c.startMs)));
            o.Set("end", json::Value(static_cast<double>(c.endMs)));
            o.Set("records", json::Value(static_cast<double>(c.records)));
            if (c.snapshot)
                o.Set("snapshot", json::Value(true));
            cs.Push(std::move(o));
        }
        j.Set("chunks", std::move(cs));
        json::Value ms = json::Value::MakeArray();
        for (const Marker& m : markers) {
            json::Value o = json::Value::MakeObject();
            o.Set("time", json::Value(static_cast<double>(m.timeMs)));
            o.Set("name", json::Value(m.name));
            o.Set("color", json::Value(static_cast<double>(m.color)));
            ms.Push(std::move(o));
        }
        j.Set("markers", std::move(ms));
        return j;
    }

    bool Metadata::FromJson(const json::Value& j, Metadata& out, std::string& error) {
        if (!j.IsObject() || !j.Find("format") || j.Find("format")->StringOr("") != "perlinreplay") {
            error = "not a Perlin replay";
            return false;
        }
        Metadata m;
        auto str = [&](const char* k) {
            const json::Value* v = j.Find(k);
            return v ? v->StringOr("") : std::string();
        };
        auto num = [&](const char* k) {
            const json::Value* v = j.Find(k);
            return v ? v->NumberOr(0) : 0.0;
        };
        m.version = static_cast<int>(num("version"));
        if (m.version < 1 || m.version > kFormatVersion) {
            error = "this replay was made by a newer version of Perlin (format " + std::to_string(m.version) +
                    ")";
            return false;
        }
        m.name = str("name");
        m.server = str("server");
        m.gameVersion = str("gameVersion");
        m.playerName = str("playerName");
        m.playerUuid = str("playerUuid");
        m.perlinVersion = str("perlinVersion");
        m.protocol = static_cast<int>(num("protocol"));
        m.createdUnix = static_cast<int64_t>(num("createdUnix"));
        m.durationMs = static_cast<uint32_t>(num("durationMs"));
        m.localRuntimeId = static_cast<uint64_t>(num("localRuntimeId"));
        if (const json::Value* p = j.Find("startPose")) {
            auto pn = [&](const char* k) {
                const json::Value* v = p->Find(k);
                return v ? static_cast<float>(v->NumberOr(0)) : 0.0f;
            };
            m.startPose = {pn("x"),   pn("y"),     pn("z"),
                           pn("yaw"), pn("pitch"), p->Find("known") && p->Find("known")->BoolOr(false)};
        }
        if (const json::Value* cs = j.Find("chunks"); cs && cs->IsArray())
            for (const json::Value& c : cs->ArrayOrEmpty()) {
                ChunkInfo ci;
                ci.file = c.Find("file") ? c.Find("file")->StringOr("") : "";
                ci.startMs = c.Find("start") ? static_cast<uint32_t>(c.Find("start")->NumberOr(0)) : 0;
                ci.endMs = c.Find("end") ? static_cast<uint32_t>(c.Find("end")->NumberOr(0)) : 0;
                ci.records = c.Find("records") ? static_cast<uint32_t>(c.Find("records")->NumberOr(0)) : 0;
                ci.snapshot = c.Find("snapshot") && c.Find("snapshot")->BoolOr(false);
                m.chunks.push_back(std::move(ci));
            }
        if (const json::Value* ms = j.Find("markers"); ms && ms->IsArray())
            for (const json::Value& c : ms->ArrayOrEmpty()) {
                Marker mk;
                mk.timeMs = c.Find("time") ? static_cast<uint32_t>(c.Find("time")->NumberOr(0)) : 0;
                mk.name = c.Find("name") ? c.Find("name")->StringOr("") : "";
                mk.color =
                    c.Find("color") ? static_cast<uint32_t>(c.Find("color")->NumberOr(0xFFFFFF)) : 0xFFFFFF;
                m.markers.push_back(std::move(mk));
            }
        out = std::move(m);
        return true;
    }

    void EncodeRecord(Dir dir, uint32_t timeMs, uint32_t id, std::span<const uint8_t> body,
                      std::vector<uint8_t>& out) {
        out.push_back(static_cast<uint8_t>(dir));
        PutU32(out, timeMs);
        PutU32(out, id);
        PutU32(out, static_cast<uint32_t>(body.size()));
        out.insert(out.end(), body.begin(), body.end());
    }

    size_t DecodeRecord(const uint8_t* data, size_t size, RecordView& out) {
        constexpr size_t kTimeOffset = 1;
        constexpr size_t kIdOffset = kTimeOffset + sizeof(uint32_t);
        constexpr size_t kLengthOffset = kIdOffset + sizeof(uint32_t);
        constexpr size_t kHeaderSize = kLengthOffset + sizeof(uint32_t);
        if (size < kHeaderSize)
            return 0;
        const uint32_t length = GetU32(data + kLengthOffset);
        if (size < kHeaderSize + static_cast<size_t>(length))
            return 0;
        if (data[0] == static_cast<uint8_t>(Dir::Snapshot))
            out.dir = Dir::Snapshot;
        else
            out.dir = data[0] ? Dir::ToServer : Dir::ToClient;
        out.timeMs = GetU32(data + kTimeOffset);
        out.id = GetU32(data + kIdOffset);
        out.body = {data + kHeaderSize, length};
        return kHeaderSize + static_cast<size_t>(length);
    }

    bool IsHandshakePacket(uint32_t id) {
        switch (id) {
        case kLogin:
        case kServerToClientHandshake:
        case kClientToServerHandshake:
        case kDisconnect:
        case kResourcePacksInfo:
        case kResourcePackStack:
        case kResourcePackClientResponse:
        case kResourcePackDataInfo:
        case kResourcePackChunkData:
        case kNetworkSettings:
            return true;
        default:
            return false;
        }
    }

    void StateCache::Reset() {
        std::lock_guard<std::mutex> lk(mutex);
        seq = 0;
        joined = false;
        chunkBytes = joinBytes = listBytes = 0;
        join.clear();
        chunks.clear();
        chunkAges.clear();
        blockUpdates.clear();
        playerLists.clear();
        entities.clear();
        localActors.clear();
        latest.clear();
        singletons.clear();
        hud.clear();
        objectives.clear();
        hudBytes = 0;
    }

    void StateCache::DropJoined(const std::function<bool(const Entry&)>& drop) {
        std::erase_if(join, [&](const Entry& entry) {
            if (!drop(entry))
                return false;
            joinBytes -= entry.body.size();
            return true;
        });
    }

    // Called for the packets of the join as well.
    void StateCache::FollowHud(const Entry& entry) {
        size_t pos = 0;
        std::string slot, objective;
        if (entry.id == kSetDisplayObjective) {
            if (ReadText(entry.body, pos, slot) && ReadText(entry.body, pos, objective))
                objectives.insert(objective);
        } else if (entry.id == kRemoveObjective && ReadText(entry.body, pos, objective)) {
            objectives.erase(objective);
            if (!objectives.empty())
                return;
            const auto scoreboard = [](const Entry& known) {
                return known.id == kSetDisplayObjective || known.id == kSetScore ||
                       known.id == kRemoveObjective;
            };
            DropJoined(scoreboard);
            std::erase_if(hud, [&](const Entry& known) {
                if (!scoreboard(known))
                    return false;
                hudBytes -= known.body.size();
                return true;
            });
        }
    }

    void StateCache::DropEntity(uint64_t id) {
        entities.erase(id);
        const auto drop = [&](uint32_t packet, uint64_t first, uint64_t last) {
            for (auto it = latest.lower_bound({packet, first});
                 it != latest.end() && it->first <= std::pair{packet, last};) {
                if (it->second.runtime == id && it->second.unique == 1)
                    it = latest.erase(it);
                else
                    ++it;
            }
        };
        // The keys of one actor follow each other, and may wrap around.
        const uint64_t first = id * kActorUpdateStride, last = first + 0xFF;
        for (const uint32_t packet : kActorUpdates) {
            if (first <= last) {
                drop(packet, first, last);
            } else {
                drop(packet, first, ~uint64_t{0});
                drop(packet, 0, last);
            }
        }
    }

    size_t StateCache::Bytes() const {
        std::lock_guard<std::mutex> lk(mutex);
        return chunkBytes + joinBytes + listBytes;
    }

    // Where the slot the player selected is kept, apart from the equipment the server announces.
    static constexpr std::pair<uint32_t, uint64_t> kSelectedSlot{kMobEquipment, ~uint64_t{0}};

    // The server never repeats that slot, so a recording would start on another one.
    void StateCache::OnToServer(uint32_t id, const std::vector<uint8_t>& body) {
        if (id != kMobEquipment)
            return;
        std::lock_guard<std::mutex> lk(mutex);
        latest[kSelectedSlot] = {++seq, id, body};
    }

    void StateCache::OnToClient(uint32_t id, const std::vector<uint8_t>& body) {
        constexpr uint64_t kWindowStride = 4096;
        constexpr uint8_t kPlayerSpawn = 3;
        if (IsHandshakePacket(id))
            return;
        // The next server joins the player from the start, and nothing of the last one counts there.
        if (id == recording::kTransferRecord)
            return Reset();
        std::lock_guard<std::mutex> lk(mutex);
        if (joined && id != entity::kLocalActorRecord) {
            switch (id) {
            case kChangeDimension:
            case kLevelChunk:
            case kSubChunk:
            case kUpdateBlock:
            case kUpdateBlockSynced:
            case kUpdateSubChunkBlocks:
            case kPlayerList:
            case kPlayerSkin:
            case kAddActor:
            case kAddItemActor:
            case kAddPlayer:
            case kRemoveActor:
            case kSetActorData:
            case kMobEffect:
            case kUpdateAttributes:
            case kMobEquipment:
            case kMobArmorEquipment:
            case kMoveActorAbsolute:
            case kMoveActorDelta:
            case kMovePlayer:
            case kSetActorMotion:
            case kPlayerHotbar:
            case kInventoryContent:
            case kInventorySlot:
            case kSetTime:
            case kSetSpawnPosition:
            case kSetDifficulty:
            case kSetPlayerGameType:
            case kGameRulesChanged:
            case kNetworkChunkPublisher:
            case kPlayStatus:
            case kBossEvent:
            case kRemoveObjective:
            case kSetDisplayObjective:
            case kSetScore:
                break;
            default:
                return;
            }
        }
        const uint64_t order = ++seq;
        const auto store = [&](Entry& entry, uint64_t unique = 0, uint64_t runtime = 0) {
            entry.seq = order;
            entry.id = id;
            entry.body = body;
            entry.unique = unique;
            entry.runtime = runtime;
        };
        if (id == entity::kLocalActorRecord) {
            uint64_t actorId = 0;
            bool removed = false;
            entity::LocalActor actor;
            if (!entity::DecodeLocalActor(body, actorId, removed, actor))
                return;
            if (removed)
                localActors.erase(actorId);
            else if (localActors.contains(actorId) || localActors.size() < entity::kLocalActorLimit)
                store(localActors[actorId]);
            return;
        }
        if (!joined) {
            joinBytes += body.size();
            store(join.emplace_back());
            FollowHud(Entry(join.back()));
            if (id == kPlayStatus && body.size() >= 4 && body[3] == kPlayerSpawn)
                joined = true;
            else if (id == kLevelChunk || id == kSubChunk || id == kNetworkChunkPublisher)
                joined = true;
            return;
        }
        size_t pos = 0;
        const auto storeChunk = [&](const auto& key) {
            Entry& chunk = chunks[key];
            chunkBytes -= chunk.body.size();
            chunkBytes += body.size();
            chunkAges.erase(chunk.seq);
            chunkAges.emplace(order, key);
            chunk = {order, id, body};
        };
        switch (id) {
        case kChangeDimension:
            chunks.clear();
            chunkAges.clear();
            chunkBytes = 0;
            blockUpdates.clear();
            entities.clear();
            localActors.clear();
            std::erase_if(latest, [](const auto& update) {
                return update.first != kSelectedSlot;
            });
            DropJoined([](const Entry& entry) {
                return entry.id == kLevelChunk || entry.id == kSubChunk;
            });
            store(singletons[id]);
            return;
        case kLevelChunk: {
            uint64_t x = 0, z = 0, dim = 0;
            if (!ReadZigZag(body, pos, x) || !ReadZigZag(body, pos, z) || !ReadZigZag(body, pos, dim))
                return;
            // Keep the dimension and both signed coordinates distinct.
            const auto key = std::tuple{id, dim, x, z};
            storeChunk(key);
            break;
        }
        case kSubChunk: {
            const uint64_t fingerprint = std::hash<std::string_view>{}(
                std::string_view(reinterpret_cast<const char*>(body.data()), body.size()));
            const auto key = std::tuple{id, fingerprint, uint64_t{0}, uint64_t{0}};
            storeChunk(key);
            break;
        }
        case kUpdateBlock:
        case kUpdateBlockSynced:
        case kUpdateSubChunkBlocks:
            store(blockUpdates.emplace_back());
            if (blockUpdates.size() > kBlockUpdateCap)
                blockUpdates.pop_front();
            return;
        case kPlayerSkin: {
            // Both start with the player. Only the last skin of each counts, after the list that names them.
            constexpr size_t kUuidBytes = 16;
            if (body.size() < kUuidBytes)
                return;
            std::erase_if(playerLists, [&](const Entry& known) {
                const bool same =
                    known.id == id && std::equal(body.begin(), body.begin() + kUuidBytes, known.body.begin());
                if (same)
                    listBytes -= known.body.size();
                return same;
            });
            [[fallthrough]];
        }
        case kPlayerList:
            listBytes += body.size();
            store(playerLists.emplace_back());
            while (listBytes > kListByteCap && playerLists.size() > 1) {
                listBytes -= playerLists.front().body.size();
                playerLists.pop_front();
            }
            return;
        case kAddActor:
        case kAddItemActor:
        case kAddPlayer:
            if (const auto ids = AddedActor(id, body))
                store(entities[ids->runtime], ids->unique, ids->runtime);
            return;
        case kRemoveActor: {
            uint64_t unique = 0;
            if (!ReadZigZag(body, pos, unique))
                return;
            std::vector<uint64_t> doomed;
            for (const auto& [runtimeId, actor] : entities)
                if (actor.unique == unique || runtimeId == unique)
                    doomed.push_back(runtimeId);
            for (uint64_t runtimeId : doomed)
                DropEntity(runtimeId);
            DropJoined([&](const Entry& entry) {
                const auto ids = AddedActor(entry.id, entry.body);
                return ids && (ids->unique == unique || ids->runtime == unique);
            });
            return;
        }
        case kBossEvent:
        case kRemoveObjective:
        case kSetDisplayObjective:
        case kSetScore:
            hudBytes += body.size();
            store(hud.emplace_back());
            FollowHud(Entry(hud.back()));
            while (hudBytes > kHudByteCap && hud.size() > 1) {
                hudBytes -= hud.front().body.size();
                hud.pop_front();
            }
            return;
        case kSetActorData:
        case kMobEffect:
        case kUpdateAttributes:
        case kMobEquipment:
        case kMobArmorEquipment:
        case kMoveActorAbsolute:
        case kMoveActorDelta:
        case kMovePlayer:
        case kSetActorMotion: {
            uint64_t runtime = 0;
            if (!ReadVarU(body, pos, runtime))
                return;
            uint64_t effectKey = 0;
            if (id == kMobEffect && pos + 1 < body.size())
                effectKey = body[pos + 1];
            // In latest, unique marks actor updates for removal by DropEntity.
            store(latest[{id, runtime * kActorUpdateStride + effectKey}], 1, runtime);
            return;
        }
        case kPlayerHotbar:
        case kInventoryContent:
        case kInventorySlot: {
            uint64_t window = 0;
            if (!ReadVarU(body, pos, window))
                return;
            uint64_t slot = 0;
            if (id == kInventorySlot)
                ReadVarU(body, pos, slot);
            store(latest[{id, window * kWindowStride + slot}]);
            return;
        }
        case kSetTime:
        case kSetSpawnPosition:
        case kSetDifficulty:
        case kSetPlayerGameType:
        case kGameRulesChanged:
        case kNetworkChunkPublisher:
        case kPlayStatus:
            store(singletons[id]);
            return;
        default:
            return;
        }
        while (chunkBytes > kChunkByteCap && !chunks.empty()) {
            const auto age = chunkAges.begin();
            const auto oldest = chunks.find(age->second);
            chunkBytes -= oldest->second.body.size();
            chunks.erase(oldest);
            chunkAges.erase(age);
        }
    }

    void StateCache::Snapshot(const SnapshotSink& sink) const {
        std::lock_guard<std::mutex> lk(mutex);
        std::vector<const Entry*> ordered;
        const auto add = [&](const Entry& entry) {
            ordered.push_back(&entry);
        };
        for (const Entry& entry : join)
            add(entry);
        if (auto it = singletons.find(kChangeDimension); it != singletons.end())
            add(it->second);
        for (const auto& [id, entry] : singletons)
            if (id != kChangeDimension)
                add(entry);
        for (const Entry& entry : playerLists)
            add(entry);
        for (const Entry& entry : hud)
            add(entry);
        // Preserve packet order within each phase. Block updates follow
        // their chunks, and actor state follows the corresponding spawns.
        const auto earlier = [](const Entry* a, const Entry* b) {
            return a->seq < b->seq;
        };
        const auto appendBySequence = [&](const auto& entries, std::vector<const Entry*>& phase) {
            phase.reserve(entries.size());
            for (const auto& [key, entry] : entries)
                phase.push_back(&entry);
            std::ranges::sort(phase, earlier);
            for (const Entry* entry : phase)
                add(*entry);
        };
        std::vector<const Entry*> chunkOrder;
        appendBySequence(chunks, chunkOrder);
        for (const Entry& entry : blockUpdates)
            add(entry);
        std::vector<const Entry*> entityOrder;
        appendBySequence(entities, entityOrder);
        std::vector<const Entry*> updateOrder;
        appendBySequence(latest, updateOrder);
        for (const auto& [id, entry] : localActors)
            add(entry);
        for (const Entry* entry : ordered)
            sink(entry->id, entry->body);
    }

    Recorder::~Recorder() {
        if (active)
            Abort();
    }

    uint32_t Recorder::ElapsedMs() const {
        std::lock_guard<std::mutex> lk(mutex);
        return active ? static_cast<uint32_t>(RecordingClockMs() - startedAtMs) : meta.durationMs;
    }

    bool Recorder::Start(const std::string& workDir, Metadata metadata, SnapshotProvider snapshotProvider,
                         std::string& error, uint32_t periodMs, size_t snapshotByteLimit) {
        std::lock_guard<std::mutex> lk(mutex);
        if (active)
            return false;
        std::error_code ec;
        fs::remove_all(workDir, ec);
        fs::create_directories(workDir, ec);
        if (ec) {
            error = "cannot create " + workDir + ": " + ec.message();
            return false;
        }
        dir = workDir;
        meta = std::move(metadata);
        meta.chunks.clear();
        meta.markers.clear();
        chunkInfos.clear();
        buffer.clear();
        bufferRecords = 0;
        bufferStartMs = lastMs = 0;
        bytesTotal = 0;
        provider = std::move(snapshotProvider);
        periodicMs = periodMs;
        maxSnapshotBytes = snapshotByteLimit;
        nextSnapshotMs = periodMs;
        nextChunkSnapshot = false;
        startedAtMs = RecordingClockMs();
        {
            std::ofstream pendingMetadata(dir + "/pending.json", std::ios::binary);
            const std::string text = meta.ToJson().Dump(2);
            pendingMetadata.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        if (provider)
            WriteSnapshotLocked(Dir::ToClient, 0);
        FlushLocked();
        active = true;
        return true;
    }

    void Recorder::WriteSnapshotLocked(Dir direction, uint32_t timeMs) {
        provider([&](uint32_t id, std::span<const uint8_t> body) {
            EncodeRecord(direction, timeMs, id, body, buffer);
            bufferRecords++;
            if (buffer.size() > kRecordingFlushBytes)
                WriteBufferLocked();
        });
    }

    void Recorder::WriteBufferLocked() {
        if (!chunkFile)
            chunkFile.reset(
                std::fopen((dir + "/chunk_" + std::to_string(chunkInfos.size()) + ".bin").c_str(), "wb"));
        if (chunkFile)
            std::fwrite(buffer.data(), 1, buffer.size(), chunkFile.get());
        bytesTotal += buffer.size();
        buffer.clear();
    }

    void Recorder::FlushLocked() {
        if (buffer.empty() && bufferRecords == 0)
            return;
        ChunkInfo chunk;
        chunk.file = "chunk_" + std::to_string(chunkInfos.size()) + ".bin";
        chunk.startMs = bufferStartMs;
        chunk.endMs = lastMs;
        chunk.records = bufferRecords;
        chunk.snapshot = nextChunkSnapshot;
        nextChunkSnapshot = false;
        WriteBufferLocked();
        chunkFile.reset();
        chunkInfos.push_back(std::move(chunk));
        bufferRecords = 0;
        bufferStartMs = lastMs;
    }

    void Recorder::Push(Dir direction, uint32_t id, const std::vector<uint8_t>& body, bool preserveInjected) {
        if (!preserveInjected && direction == Dir::ToClient && IsHandshakePacket(id))
            return;
        std::lock_guard<std::mutex> lk(mutex);
        if (!active)
            return;
        const uint32_t timeMs = static_cast<uint32_t>(RecordingClockMs() - startedAtMs);
        lastMs = std::max(lastMs, timeMs);
        if (provider && periodicMs && timeMs >= nextSnapshotMs) {
            nextSnapshotMs = timeMs + periodicMs;
            size_t records = 0, bytes = 0;
            provider([&](uint32_t, std::span<const uint8_t> kept) {
                records++;
                bytes += kept.size();
            });
            if (records && (!maxSnapshotBytes || bytes <= maxSnapshotBytes)) {
                FlushLocked();
                bufferStartMs = timeMs;
                WriteSnapshotLocked(Dir::Snapshot, timeMs);
                nextChunkSnapshot = true;
                FlushLocked();
            }
        }
        if (bufferRecords == 0)
            bufferStartMs = timeMs;
        EncodeRecord(direction, timeMs, id, body, buffer);
        bufferRecords++;
        if (buffer.size() > kRecordingFlushBytes || timeMs - bufferStartMs > kRecordingFlushMs)
            FlushLocked();
    }

    void Recorder::AddMarker(const std::string& name) {
        std::lock_guard<std::mutex> lk(mutex);
        if (!active)
            return;
        Marker marker;
        marker.timeMs = static_cast<uint32_t>(RecordingClockMs() - startedAtMs);
        marker.name = name;
        meta.markers.push_back(std::move(marker));
    }

    void Recorder::Abort() {
        std::lock_guard<std::mutex> lk(mutex);
        active = false;
        buffer.clear();
        std::error_code ec;
        if (!dir.empty())
            fs::remove_all(dir, ec);
    }

    namespace {
        bool AppendFiles(mz_zip_archive& archive, const std::vector<ArchiveAdd>& files) {
            return std::ranges::all_of(files, [&](const ArchiveAdd& file) {
                return file.diskPath.empty()
                           ? mz_zip_writer_add_mem(&archive, file.name.c_str(), file.content.data(),
                                                   file.content.size(), MZ_DEFAULT_LEVEL)
                           : mz_zip_writer_add_file(&archive, file.name.c_str(), file.diskPath.c_str(),
                                                    nullptr, 0, MZ_NO_COMPRESSION);
            });
        }
    }

    bool PackArchive(const std::string& dir, const Metadata& meta, const std::vector<uint8_t>& thumbnail,
                     const std::string& outPath, std::string& error, const std::vector<ArchiveAdd>& files) {
        const std::string tmp = outPath + ".part";
        std::error_code ec;
        fs::create_directories(fs::path(outPath).parent_path(), ec);
        mz_zip_archive za{};
        if (!mz_zip_writer_init_file(&za, tmp.c_str(), 0)) {
            error = "cannot write " + tmp;
            return false;
        }
        bool ok = true;
        const std::string metaText = meta.ToJson().Dump(2);
        ok = ok &&
             mz_zip_writer_add_mem(&za, "metadata.json", metaText.data(), metaText.size(), MZ_BEST_SPEED);
        for (const ChunkInfo& c : meta.chunks)
            ok = ok && mz_zip_writer_add_file(&za, c.file.c_str(), (dir + "/" + c.file).c_str(), nullptr, 0,
                                              MZ_DEFAULT_LEVEL);
        if (const std::string blobs = dir + "/" + kBlobFile; fs::exists(blobs, ec))
            ok = ok && mz_zip_writer_add_file(&za, kBlobFile, blobs.c_str(), nullptr, 0, MZ_BEST_SPEED);
        if (!thumbnail.empty())
            ok = ok && mz_zip_writer_add_mem(&za, "thumbnail.png", thumbnail.data(), thumbnail.size(),
                                             MZ_NO_COMPRESSION);
        ok = ok && AppendFiles(za, files) && mz_zip_writer_finalize_archive(&za);
        mz_zip_writer_end(&za);
        if (!ok) {
            fs::remove(tmp, ec);
            error = "failed to write the replay archive";
            return false;
        }
        fs::remove(outPath, ec);
        fs::rename(tmp, outPath, ec);
        if (ec) {
            error = "cannot move replay into place: " + ec.message();
            return false;
        }
        return true;
    }

    bool Recorder::Finish(Finished& out, std::string& error) {
        std::lock_guard<std::mutex> lk(mutex);
        if (!active) {
            error = "not recording";
            return false;
        }
        active = false;
        lastMs = std::max(lastMs, static_cast<uint32_t>(RecordingClockMs() - startedAtMs));
        FlushLocked();
        meta.chunks = chunkInfos;
        meta.durationMs = lastMs;
        out = {dir, meta};
        return true;
    }

    bool Recorder::Stop(const std::string& outPath, const std::vector<uint8_t>& thumbnail,
                        std::string& error) {
        Finished finished;
        if (!Finish(finished, error) || !PackArchive(finished.dir, finished.meta, thumbnail, outPath, error))
            return false;
        std::error_code ec;
        fs::remove_all(finished.dir, ec);
        return true;
    }

    bool Reader::ReadMetadata(const std::string& path, Metadata& out, std::vector<uint8_t>* thumbnail,
                              std::string& error) {
        ZipHolder zh;
        if (!mz_zip_reader_init_file(&zh.za, path.c_str(), 0)) {
            error = "not a valid replay file";
            return false;
        }
        zh.open = true;
        const ArchiveFile text = Extract(zh.za, "metadata.json");
        if (!text.data) {
            error = "metadata.json missing";
            return false;
        }
        json::Value j;
        if (!json::Value::Parse(Text(text), j, error))
            return false;
        if (!Metadata::FromJson(j, out, error))
            return false;
        if (thumbnail) {
            const ArchiveFile png = Extract(zh.za, "thumbnail.png");
            thumbnail->assign(png.data.get(), png.data.get() + png.size);
        }
        return true;
    }

    bool Reader::Open(const std::string& p, std::string& error) {
        path = p;
        auto holder = std::make_shared<ZipHolder>();
        if (!mz_zip_reader_init_file(&holder->za, p.c_str(), 0)) {
            error = "not a valid replay file";
            return false;
        }
        holder->open = true;
        const ArchiveFile text = Extract(holder->za, "metadata.json");
        if (!text.data) {
            error = "metadata.json missing";
            return false;
        }
        json::Value j;
        if (!json::Value::Parse(Text(text), j, error))
            return false;
        if (!Metadata::FromJson(j, meta, error))
            return false;
        zip = holder;
        return true;
    }

    bool Reader::LoadChunk(size_t index, ArchiveFile& out, std::string& error) {
        out = {};
        if (index >= meta.chunks.size() || !zip) {
            error = "chunk out of range";
            return false;
        }
        auto* holder = static_cast<ZipHolder*>(zip.get());
        ArchiveFile file = Extract(holder->za, meta.chunks[index].file);
        if (!file.data) {
            error = "missing " + meta.chunks[index].file;
            return false;
        }
        size_t pos = 0;
        while (pos < file.size) {
            RecordView record;
            const size_t n = DecodeRecord(file.data.get() + pos, file.size - pos, record);
            if (!n) {
                error = "truncated chunk " + meta.chunks[index].file;
                if (pos == 0)
                    return false;
                file.size = pos;
                break;
            }
            pos += n;
        }
        out = std::move(file);
        return true;
    }

    std::string Reader::ReadFile(const std::string& name) {
        if (!zip)
            return {};
        auto* holder = static_cast<ZipHolder*>(zip.get());
        return std::string(Text(Extract(holder->za, name)));
    }

    bool Reader::ExtractFile(const std::string& name, const std::string& diskPath) {
        if (!zip)
            return false;
        auto* holder = static_cast<ZipHolder*>(zip.get());
        return mz_zip_reader_extract_file_to_file(&holder->za, name.c_str(), diskPath.c_str(), 0);
    }

    namespace {
        template <class Replaced, class Append>
        bool RewriteArchive(const std::string& path, Replaced replaced, Append append, std::string& error) {
            ZipHolder source;
            if (!mz_zip_reader_init_file(&source.za, path.c_str(), 0)) {
                error = "cannot open " + path;
                return false;
            }
            source.open = true;
            const std::string temporary = path + ".tmp";
            mz_zip_archive destination{};
            if (!mz_zip_writer_init_file(&destination, temporary.c_str(), 0)) {
                error = "cannot write " + temporary;
                return false;
            }
            bool ok = true;
            const mz_uint count = mz_zip_reader_get_num_files(&source.za);
            for (mz_uint i = 0; i < count && ok; ++i) {
                mz_zip_archive_file_stat entry;
                if (!mz_zip_reader_file_stat(&source.za, i, &entry) || replaced(entry.m_filename))
                    continue;
                ok = mz_zip_writer_add_from_zip_reader(&destination, &source.za, i);
            }
            ok = ok && append(destination) && mz_zip_writer_finalize_archive(&destination);
            mz_zip_writer_end(&destination);
            std::error_code ec;
            if (!ok) {
                fs::remove(temporary, ec);
                error = "failed to rewrite the archive";
                return false;
            }
            // Release the source handle before replacing its path on Windows.
            source.open = false;
            mz_zip_reader_end(&source.za);
            fs::remove(path, ec);
            fs::rename(temporary, path, ec);
            if (ec) {
                error = ec.message();
                return false;
            }
            return true;
        }
    }

    bool UpdateArchiveFile(const std::string& path, const std::string& name, const std::string& content,
                           std::string& error) {
        const auto replaced = [&](const char* entry) {
            return name == entry;
        };
        const auto append = [&](mz_zip_archive& archive) {
            return content.empty() || mz_zip_writer_add_mem(&archive, name.c_str(), content.data(),
                                                            content.size(), MZ_DEFAULT_LEVEL);
        };
        return RewriteArchive(path, replaced, append, error);
    }

    bool AddArchiveFiles(const std::string& path, const std::vector<ArchiveAdd>& files, std::string& error) {
        const auto replaced = [&](const char* entry) {
            return std::ranges::any_of(files, [&](const ArchiveAdd& file) {
                return file.name == entry;
            });
        };
        const auto append = [&](mz_zip_archive& archive) {
            return AppendFiles(archive, files);
        };
        return RewriteArchive(path, replaced, append, error);
    }
}
