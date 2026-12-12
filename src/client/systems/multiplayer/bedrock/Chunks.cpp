#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "util/SimClock.hpp"
#include "util/GamePerformance.hpp"
#include "util/SystemInfo.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"

#include "network/bedrock/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/bedrock/LoginClaims.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/bedrock/BatchCodec.hpp"

#include <algorithm>
#include <utility>
#include <unordered_set>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <streambuf>
#include <thread>
#include "util/Log.hpp"

namespace perlin {
    using namespace batchcodec;
    using proto::LevelChunkPacket;
    using proto::SubChunkEntryEntry;
    using proto::SubChunkEntryEntryResult;
    using proto::SubchunkPacket;
    using proto::Blob;
    using proto::ClientCacheBlobStatusPacket;
    using proto::ClientCacheMissResponsePacket;
    using proto::SubchunkRequestPacket;

    namespace {
        bool IsRequestMode(const LevelChunkPacket& p) {
            return p.highestSubchunkCount.has_value();
        }
        int RequestSlots(const LevelChunkPacket& p, int dimensionSlots) {
            if (!p.highestSubchunkCount)
                return 0;
            const int32_t limit = *p.highestSubchunkCount;
            if (limit < 0)
                return dimensionSlots;
            return std::min(limit + 1, dimensionSlots);
        }
    }

    namespace {
        void LogHex(const char* what, const std::string& why, const std::vector<uint8_t>& body) {
            static std::atomic<int> budget{12};
            if (budget.fetch_sub(1, std::memory_order_relaxed) <= 0)
                return;
            std::cout << "[chunk] " << what << " parse failed: " << why << " (" << body.size()
                      << " bytes) head:";
            for (size_t i = 0; i < body.size() && i < 40; i++) {
                char b[4];
                snprintf(b, sizeof(b), " %02x", body[i]);
                std::cout << b;
            }
            std::cout << std::endl;
        }
    }

    void GameSession::NoteModChunk(bool loaded, int x, int z) const {
        auto& mm = mods::ModManager::Instance();
        const abi::Event event = loaded ? abi::Event::ChunkLoaded : abi::Event::ChunkUnloaded;
        if (!mm.Wants(event))
            return;
        abi::Writer w;
        w.write(abi::EventChunk{x, z, static_cast<abi::Dimension>(worldState.dimensionId.load())});
        mm.Queue(event, std::move(w));
    }

    void GameSession::HandleLevelChunk(const LevelChunkPacket& pkt, std::optional<ChunkLoadContext> resumed) {
        const uint64_t generation = chunkPipeline.ReceivedGeneration(netLevel);
        const bool requestMode = IsRequestMode(pkt);
        const bool distant = requestMode && std::max(std::abs(pkt.x - loadProgress.viewCenterChunk[0]),
                                                     std::abs(pkt.z - loadProgress.viewCenterChunk[1])) >
                                                chunkPipeline.nearRadius;
        ChunkLoadContext context;
        {
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != worldState.dimensionId)
                return;
            chunkPipeline.loadOrder.Synchronize(generation);
            if (resumed) {
                context = *resumed;
                if (!ChunkContextCurrent(context, false))
                    return;
            } else {
                NoteModChunk(true, pkt.x, pkt.z);
                if (netLevel.HasChunk(pkt.x, pkt.z)) {
                    netLevel.RemoveChunk(pkt.x, pkt.z);
                    blockEntities.RemoveChunk(pkt.x, pkt.z);
                }
                netLevel.EnsureChunk(pkt.x, pkt.z, true, distant);
                context.order = chunkPipeline.loadOrder.BeginColumn(pkt.x, pkt.z);
                chunkPipeline.changes.erase({pkt.x, pkt.z});
                context.target = netLevel.CaptureChunkWriteTarget(pkt.x, pkt.z);
                {
                    std::lock_guard lock(loadProgress.reqMutex);
                    loadProgress.seenColumns.insert({pkt.x, pkt.z});
                }
                loadProgress.chunksReceived++;
                loadProgress.statLevelChunks++;
                loadProgress.lastColumnMs = static_cast<int64_t>(Level::NowMs());
            }
        }
        static int logged = 0;
        static int loggedFull = 0;
        const bool interesting = !pkt.payload.empty() || static_cast<int32_t>(pkt.subChunkCount) != 0;
        if (logged < 4 || (interesting && loggedFull < 40)) {
            logged++;
            if (interesting)
                loggedFull++;
            Log("chunk",
                "LevelChunk ({},{}) dim={} subChunkCount={} requestMode={} limit={} cache={} payload={}B",
                pkt.x, pkt.z, pkt.dimension, static_cast<int32_t>(pkt.subChunkCount), requestMode,
                pkt.highestSubchunkCount.value_or(-1), pkt.cacheEnabled, pkt.payload.size());
        }
        if (pkt.cacheEnabled) {
            HandleCachedColumn(pkt, context);
            return;
        }
        const DimensionInfo dim = ChunkCodec::Dimension(pkt.dimension);
        if (!requestMode) {
            const uint8_t* p = pkt.payload.data();
            size_t left = pkt.payload.size();
            std::vector<std::pair<int, SubChunkData>> parsed;
            size_t used = 0;
            const char* why = nullptr;
            if (!ChunkCodec::ParseColumn(p, left, pkt.subChunkCount, dim.MinSubChunk(), dim.slots, parsed,
                                         used, &why)) {
                LogHex("inline column", why ? why : "?", pkt.payload);
                std::lock_guard commitLock(chunkPipeline.commitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                {
                    std::lock_guard lock(loadProgress.reqMutex);
                    ColumnInfo& c = chunkPipeline.columns[ChunkPos{pkt.x, pkt.z}];
                    c.dim = pkt.dimension;
                    c.firstSubY = dim.MinSubChunk();
                    c.slots = dim.slots;
                }
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk(), dim.slots);
                return;
            }
            p += used;
            left -= used;
            {
                std::lock_guard commitLock(chunkPipeline.commitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                if (blockPalette.Sequential() && !parsed.empty()) {
                    const auto top = std::ranges::max_element(parsed, [](const auto& a, const auto& b) {
                        return a.first < b.first;
                    });
                    if (!top->second.storages.empty() && !top->second.storages[0].persistent &&
                        top->second.storages[0].palette.size() == 1) {
                        const int32_t seen = top->second.storages[0].palette[0];
                        if (!blockPalette.SequenceVerified() && blockPalette.SequenceLoaded()) {
                            if (!blockPalette.CalibrateSequence(seen) &&
                                blockPalette.SequentialAir() != seen) {
                                blockPalette.SetSequentialAir(seen);
                                Log("block",
                                    "server uses sequential block ids but its air id {} does not match our "
                                    "table; treating it as air (table says '{}')",
                                    seen, blockPalette.Name(blockPalette.InternRuntime(seen)));
                            }
                        } else if (blockPalette.SequentialAir() < 0) {
                            blockPalette.SetSequentialAir(seen);
                        }
                    }
                }
            }
            struct Preparation {
                PreparedSubChunk chunk;
                bool valid = false;
            };
            std::vector<Preparation> prepared(parsed.size());
            const auto prepare = [this, &parsed, &prepared, &pkt](size_t i) {
                prepared[i].valid =
                    PrepareSubChunk(pkt.x, pkt.z, parsed[i].first, parsed[i].second, prepared[i].chunk);
            };
            if (parsed.size() >= 4 && chunkPipeline.decodePool)
                chunkPipeline.decodePool->ParallelFor(parsed.size(), prepare);
            else
                for (size_t i = 0; i < parsed.size(); ++i)
                    prepare(i);
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            for (auto& result : prepared) {
                if (!result.valid ||
                    !chunkPipeline.loadOrder.MayWriteSection(context.order, result.chunk.absY))
                    continue;
                ApplyPendingChunkChanges(context, result.chunk);
                if (netLevel.SetPreparedSubChunk(pkt.x, pkt.z, result.chunk.absY,
                                                 std::move(result.chunk.storage), context.target)) {
                    chunkPipeline.loadOrder.RecordSectionWrite(context.order, result.chunk.absY);
                    loadProgress.statSubChunksApplied++;
                }
            }
            if (left > 0)
                ParseBlockEntities(p, left, true, &context);
            netLevel.MarkComplete(pkt.x, pkt.z);
        } else {
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            ApplyBiomeColumn(pkt.x, pkt.z, pkt.payload);
            const int slots = RequestSlots(pkt, dim.slots);
            {
                std::lock_guard lock(loadProgress.reqMutex);
                ColumnInfo& c = chunkPipeline.columns[ChunkPos{pkt.x, pkt.z}];
                c.dim = pkt.dimension;
                c.firstSubY = dim.MinSubChunk();
                c.slots = slots;
                c.biomes = pkt.payload;
            }
            if (distant) {
                constexpr int kFarSlots = 3;
                const int take = std::min(slots, kFarSlots);
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk() + slots - take, take,
                                      true);
            } else {
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk(), slots);
            }
        }
    }

    void GameSession::ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
                                         const ChunkLoadContext* context) {
        size_t at = 0;
        while (at + 3 <= size) {
            if (scan && !(data[at] == 0x0A && data[at + 1] == 0x00)) {
                at++;
                continue;
            }
            json::Value nbt;
            const size_t used = NetworkNbtPrefix(data + at, size - at, nbt);
            if (!used) {
                if (!scan)
                    return;
                at++;
                continue;
            }
            const json::Value* x = nbt.Find("x");
            const json::Value* y = nbt.Find("y");
            const json::Value* z = nbt.Find("z");
            if (x && y && z && x->IsNumber() && y->IsNumber() && z->IsNumber()) {
                const int bx = static_cast<int>(x->number), by = static_cast<int>(y->number),
                          bz = static_cast<int>(z->number);
                if (!context || ((bx >> 4) == context->order.x && (bz >> 4) == context->order.z &&
                                 chunkPipeline.loadOrder.MayWriteSection(context->order, by >> 4) &&
                                 !HasNewerChunkBlockEntity(*context, bx, by, bz)))
                    blockEntities.Set(bx, by, bz, nbt);
            }
            at += used;
        }
    }

    void GameSession::ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload) {
        const DimensionInfo& dim = ChunkCodec::Dimension(worldState.dimensionId);
        size_t off = 0;
        int parsed = 0;
        for (int i = 0; i < dim.slots; i++) {
            if (off >= payload.size())
                break;
            if (payload[off] == 0xFF) {
                off += 1;
                continue;
            }
            uint8_t hdr = payload[off++];
            if (!(hdr & 1)) {
                break;
            }
            unsigned bpb = hdr >> 1;
            if (bpb != 0 && bpb != 1 && bpb != 2 && bpb != 3 && bpb != 4 && bpb != 5 && bpb != 6 &&
                bpb != 8 && bpb != 16) {
                break;
            }
            size_t nwords = 0;
            if (bpb != 0) {
                unsigned perWord = 32 / bpb;
                nwords = (4096 + perWord - 1) / perWord;
                if (off + nwords * 4 > payload.size())
                    break;
            }
            PaletteStorage storage;
            storage.bitsPerBlock = static_cast<int>(bpb);
            storage.words.resize(nwords);
            for (size_t word = 0; word < nwords; ++word) {
                const uint8_t* bytes = payload.data() + off + word * 4;
                storage.words[word] =
                    static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
                    (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
            }
            off += nwords * 4;
            auto& pal = storage.palette;
            if (bpb == 0) {
                wire::Reader pr(payload.data() + off, payload.size() - off);
                int32_t v = 0;
                if (!pr.ReadZigzag32(v))
                    break;
                off = static_cast<size_t>(pr.Cursor() - payload.data());
                pal.push_back(v);
            } else {
                wire::Reader pr(payload.data() + off, payload.size() - off);
                int32_t cnt = 0;
                if (!pr.ReadZigzag32(cnt) || cnt <= 0 || cnt > 4096)
                    break;
                pal.resize(static_cast<size_t>(cnt));
                bool ok = true;
                for (int32_t k = 0; k < cnt; k++) {
                    if (!pr.ReadZigzag32(pal[static_cast<size_t>(k)])) {
                        ok = false;
                        break;
                    }
                }
                if (!ok)
                    break;
                off = static_cast<size_t>(pr.Cursor() - payload.data());
            }
            ChunkCodec::CellIndices idx;
            if (!ChunkCodec::ExpandIndices(storage, idx))
                continue;
            std::array<uint8_t, ChunkCodec::kCells> cells;
            for (int c = 0; c < ChunkCodec::kCells; c++) {
                int32_t b = pal[idx[static_cast<size_t>(c)]];
                if (b < 0)
                    b = 0;
                if (b > 255)
                    b = 1;
                cells[static_cast<size_t>(c)] = static_cast<uint8_t>(b);
            }
            netLevel.SetBiomeSubChunk(cx, cz, dim.MinSubChunk() + i, cells.data());
            parsed++;
        }
        static int logged = 0;
        if (logged < 3) {
            logged++;
            Log("chunk", "biome column ({},{}) subchunks={} payload={}B", cx, cz, parsed, payload.size());
        }
    }

    void GameSession::HandleSubChunk(const SubchunkPacket& pkt) {
        const uint64_t generation = chunkPipeline.ReceivedGeneration(netLevel);
        {
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != worldState.dimensionId)
                return;
            chunkPipeline.loadOrder.Synchronize(generation);
        }
        loadProgress.statSubChunkReplies++;
        std::vector<SubChunkBody> bodies;
        bodies.reserve(pkt.entries.size());
        std::vector<uint64_t> missing, have;
        for (const SubChunkEntryEntry& e : pkt.entries) {
            const int cx = pkt.origin.x + e.dx, absY = pkt.origin.y + e.dy, cz = pkt.origin.z + e.dz;
            SubChunkBody body;
            body.key = std::make_tuple(pkt.dimension, cx, absY, cz);
            {
                std::lock_guard commitLock(chunkPipeline.commitMutex);
                if (generation != netLevel.IngestGeneration())
                    return;
                body.context.target = netLevel.CaptureChunkWriteTarget(cx, cz);
                if (!body.context.target.incarnation && !pkt.cacheEnabled)
                    continue;
                body.context.order = chunkPipeline.loadOrder.BeginSlot(cx, absY, cz);
            }
            // Only packet-owned payloads are borrowed. A missing payload uses
            // this job's empty owned vector and never refers to a loop temporary.
            body.borrowed = e.payload ? &*e.payload : nullptr;
            const unsigned resultId = static_cast<unsigned>(e.result);
            loadProgress.statResult[resultId < 7 ? resultId : 7]++;
            {
                static int shown = 0;
                if (shown++ < 12)
                    Log("chunk", "reply ({},{},{}) result={} payload={}B blob={}", cx, absY, cz, resultId,
                        body.Bytes().size(), e.blobId.value_or(0));
            }
            if (e.result == SubChunkEntryEntryResult::SuccessAllAir) {
                body.allAir = true;
                bodies.push_back(std::move(body));
                continue;
            }
            if (e.result != SubChunkEntryEntryResult::Success) {
                body.hasData = false;
                body.retry = e.result != SubChunkEntryEntryResult::YIndexOutOfBounds &&
                             e.result != SubChunkEntryEntryResult::InvalidDimension;
                bodies.push_back(std::move(body));
                continue;
            }
            if (!pkt.cacheEnabled || !e.blobId) {
                bodies.push_back(std::move(body));
                continue;
            }
            BlobWait wait;
            wait.hashes = {*e.blobId};
            wait.slot = body.key;
            wait.context = body.context;
            wait.tail = body.Bytes();
            if (LoadBlobs(wait, missing, have)) {
                body.owned = JoinBlobs(wait);
                body.borrowed = nullptr;
                bodies.push_back(std::move(body));
            }
        }
        SendBlobStatus(missing, have);
        DecodeSubChunkBodies(bodies);
    }

    void GameSession::DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies) {
        struct Preparation {
            PreparedSubChunk chunk;
            size_t consumed = 0;
            bool valid = false;
        };
        std::vector<Preparation> prepared(bodies.size());
        const auto decode = [this, &bodies, &prepared](size_t i) {
            const auto& body = bodies[i];
            auto& result = prepared[i];
            const int cx = std::get<1>(body.key), absY = std::get<2>(body.key), cz = std::get<3>(body.key);
            result.chunk.absY = absY;
            if (!body.hasData)
                return;
            if (body.allAir) {
                result.valid = true;
                return;
            }
            const auto& bytes = body.Bytes();
            SubChunkData sc;
            const char* why = nullptr;
            if (!ChunkCodec::ParseSubChunk(bytes.data(), bytes.size(), sc, result.consumed, &why)) {
                LogHex("SubChunk payload", why ? why : "?", bytes);
                return;
            }
            result.valid = PrepareSubChunk(cx, cz, absY, sc, result.chunk);
        };
        if (bodies.size() >= 4 && chunkPipeline.decodePool)
            chunkPipeline.decodePool->ParallelFor(bodies.size(), decode);
        else
            for (size_t i = 0; i < bodies.size(); ++i)
                decode(i);

        // Preparation can finish in any order. Publication follows the original
        // entry order, including all-air and failure entries, under one reset guard.
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        for (size_t i = 0; i < bodies.size(); ++i) {
            const auto& body = bodies[i];
            auto& result = prepared[i];
            if (!ChunkContextCurrent(body.context, body.requireLatest))
                continue;
            if (!body.hasData) {
                CompleteRequest(body.key, body.retry);
                continue;
            }
            if (!result.valid) {
                CompleteRequest(body.key, true);
                continue;
            }
            if (body.requireLatest &&
                !chunkPipeline.loadOrder.MayWriteSection(body.context.order, result.chunk.absY)) {
                CompleteRequest(body.key, false);
                continue;
            }
            ApplyPendingChunkChanges(body.context, result.chunk);
            const bool installed =
                netLevel.SetPreparedSubChunk(std::get<1>(body.key), std::get<3>(body.key), result.chunk.absY,
                                             std::move(result.chunk.storage), body.context.target);
            if (!installed)
                continue;
            chunkPipeline.loadOrder.RecordSectionWrite(body.context.order, result.chunk.absY);
            if (!body.allAir)
                loadProgress.statSubChunksApplied++;
            CompleteRequest(body.key, false);
            const auto& bytes = body.Bytes();
            if (!body.allAir && result.consumed < bytes.size())
                ParseBlockEntities(bytes.data() + result.consumed, bytes.size() - result.consumed, false,
                                   body.requireLatest ? &body.context : nullptr);
        }
    }

    bool GameSession::LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing, std::vector<uint64_t>& have) {
        wait.parts.assign(wait.hashes.size(), {});
        wait.filled.assign(wait.hashes.size(), false);
        wait.missing = 0;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (BlobCache::Instance().Get(wait.hashes[i], wait.parts[i])) {
                wait.filled[i] = true;
                have.push_back(wait.hashes[i]);
            } else {
                wait.missing++;
            }
        }
        chunkPipeline.statBlobHit += wait.hashes.size() - wait.missing;
        chunkPipeline.statBlobMiss += wait.missing;
        if (wait.missing == 0)
            return true;
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        if (!ChunkContextCurrent(wait.context, !wait.column.has_value()))
            return false;
        auto& weakChanges = chunkPipeline.changes[{wait.context.order.x, wait.context.order.z}];
        wait.context.changes = weakChanges.lock();
        if (!wait.context.changes ||
            wait.context.changes->target.generation != wait.context.target.generation ||
            wait.context.changes->target.incarnation != wait.context.target.incarnation) {
            wait.context.changes = std::make_shared<DeferredChunkChanges>();
            wait.context.changes->target = wait.context.target;
            weakChanges = wait.context.changes;
        }
        std::lock_guard<std::mutex> lk(chunkPipeline.blobMutex);
        const uint64_t id = chunkPipeline.nextBlobWait++;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (wait.filled[i])
                continue;
            auto& waiters = chunkPipeline.blobWaiters[wait.hashes[i]];
            if (waiters.empty())
                missing.push_back(wait.hashes[i]);
            waiters.push_back(id);
        }
        wait.askedAt = std::chrono::steady_clock::now();
        chunkPipeline.blobWaits.emplace(id, std::move(wait));
        return false;
    }

    std::vector<uint8_t> GameSession::JoinBlobs(BlobWait& wait) {
        size_t total = wait.tail.size();
        for (const auto& part : wait.parts)
            total += part.size();
        std::vector<uint8_t> out;
        out.reserve(total);
        for (const auto& part : wait.parts)
            out.insert(out.end(), part.begin(), part.end());
        out.insert(out.end(), wait.tail.begin(), wait.tail.end());
        return out;
    }

    void GameSession::SendBlobStatus(const std::vector<uint64_t>& missing,
                                     const std::vector<uint64_t>& have) {
        constexpr size_t kMaxPerList = 0xFFF;
        size_t m = 0, h = 0;
        while (m < missing.size() || h < have.size()) {
            ClientCacheBlobStatusPacket status;
            const size_t mn = std::min(kMaxPerList, missing.size() - m),
                         hn = std::min(kMaxPerList, have.size() - h);
            status.missing.assign(missing.begin() + static_cast<std::ptrdiff_t>(m),
                                  missing.begin() + static_cast<std::ptrdiff_t>(m + mn));
            status.have.assign(have.begin() + static_cast<std::ptrdiff_t>(h),
                               have.begin() + static_cast<std::ptrdiff_t>(h + hn));
            m += mn;
            h += hn;
            Send(status);
        }
    }

    void GameSession::HandleCachedColumn(const LevelChunkPacket& pkt, const ChunkLoadContext& context) {
        BlobWait wait;
        wait.hashes = pkt.blobs;
        wait.tail = pkt.payload;
        wait.context = context;
        wait.column = pkt;
        wait.column->cacheEnabled = false;
        wait.column->blobs.clear();
        wait.column->payload.clear();
        std::vector<uint64_t> missing, have;
        const bool ready = LoadBlobs(wait, missing, have);
        SendBlobStatus(missing, have);
        if (!ready)
            return;
        LevelChunkPacket full = std::move(*wait.column);
        full.payload = JoinBlobs(wait);
        HandleLevelChunk(full, context);
    }

    void GameSession::HandleCacheMiss(const ClientCacheMissResponsePacket& pkt) {
        const uint64_t generation = chunkPipeline.ReceivedGeneration(netLevel);
        if (generation != netLevel.IngestGeneration())
            return;
        std::vector<BlobWait> ready;
        for (const Blob& blob : pkt.blobs)
            BlobCache::Instance().Put(blob.hash, blob.payload.data(), blob.payload.size());
        BlobCache::Instance().Flush();
        {
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            chunkPipeline.loadOrder.Synchronize(generation);
            std::lock_guard lock(chunkPipeline.blobMutex);
            for (const Blob& blob : pkt.blobs) {
                const auto waiters = chunkPipeline.blobWaiters.find(blob.hash);
                if (waiters == chunkPipeline.blobWaiters.end())
                    continue;
                for (const uint64_t id : waiters->second) {
                    const auto it = chunkPipeline.blobWaits.find(id);
                    if (it == chunkPipeline.blobWaits.end())
                        continue;
                    BlobWait& wait = it->second;
                    for (size_t i = 0; i < wait.hashes.size(); i++) {
                        if (wait.filled[i] || wait.hashes[i] != blob.hash)
                            continue;
                        wait.parts[i] = blob.payload;
                        wait.filled[i] = true;
                        wait.missing--;
                    }
                    if (wait.missing == 0) {
                        if (ChunkContextCurrent(wait.context, !wait.column.has_value()))
                            ready.push_back(std::move(wait));
                        chunkPipeline.blobWaits.erase(it);
                    }
                }
                chunkPipeline.blobWaiters.erase(waiters);
            }
        }
        std::vector<SubChunkBody> bodies;
        for (BlobWait& wait : ready) {
            if (!wait.column) {
                SubChunkBody body;
                body.key = wait.slot;
                body.context = wait.context;
                body.owned = JoinBlobs(wait);
                body.requireLatest = true;
                bodies.push_back(std::move(body));
                continue;
            }
            LevelChunkPacket full = std::move(*wait.column);
            full.payload = JoinBlobs(wait);
            HandleLevelChunk(full, wait.context);
        }
        DecodeSubChunkBodies(bodies);
    }

    void GameSession::RetryBlobWaits() {
        constexpr auto kAskAgain = std::chrono::seconds(3);
        constexpr int kMaxAsks = 3;
        const auto now = std::chrono::steady_clock::now();
        std::vector<uint64_t> missing;
        {
            std::lock_guard commitLock(chunkPipeline.commitMutex);
            chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
            std::vector<std::tuple<int, int, int, int>> dropped;
            std::vector<std::pair<ChunkLoadContext, int>> droppedColumns;
            {
                std::lock_guard lock(chunkPipeline.blobMutex);
                for (auto it = chunkPipeline.blobWaits.begin(); it != chunkPipeline.blobWaits.end();) {
                    BlobWait& wait = it->second;
                    const bool current = ChunkContextCurrent(wait.context, !wait.column.has_value());
                    if (current && now - wait.askedAt < kAskAgain) {
                        ++it;
                        continue;
                    }
                    if (current && ++wait.asks < kMaxAsks) {
                        wait.askedAt = now;
                        for (size_t i = 0; i < wait.hashes.size(); i++)
                            if (!wait.filled[i])
                                missing.push_back(wait.hashes[i]);
                        ++it;
                        continue;
                    }
                    for (size_t i = 0; i < wait.hashes.size(); i++) {
                        const auto waiters = chunkPipeline.blobWaiters.find(wait.hashes[i]);
                        if (waiters == chunkPipeline.blobWaiters.end())
                            continue;
                        std::erase(waiters->second, it->first);
                        if (waiters->second.empty())
                            chunkPipeline.blobWaiters.erase(waiters);
                    }
                    if (current) {
                        if (wait.column)
                            droppedColumns.emplace_back(wait.context, wait.column->dimension);
                        else
                            dropped.push_back(wait.slot);
                    }
                    it = chunkPipeline.blobWaits.erase(it);
                }
            }
            std::erase_if(chunkPipeline.changes, [](const auto& entry) {
                return entry.second.expired();
            });
            for (const auto& key : dropped)
                CompleteRequest(key, true);
            // A lost full-column cache response must not leave its reserved column
            // empty forever. Request only sections that no newer reply has filled.
            for (const auto& [context, dimension] : droppedColumns) {
                const DimensionInfo info = ChunkCodec::Dimension(dimension);
                {
                    std::lock_guard lock(loadProgress.reqMutex);
                    ColumnInfo& column = chunkPipeline.columns[{context.order.x, context.order.z}];
                    column.dim = dimension;
                    column.firstSubY = info.MinSubChunk();
                    column.slots = info.slots;
                }
                for (int i = 0; i < info.slots; ++i) {
                    const int y = info.MinSubChunk() + i;
                    if (!netLevel.HasSectionAt(context.order.x * 16, y * 16, context.order.z * 16))
                        QueueSubChunkRequests(dimension, context.order.x, context.order.z, y, 1);
                }
            }
        }
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
        SendBlobStatus(missing, {});
    }

    bool GameSession::PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc,
                                      PreparedSubChunk& prepared) {
        prepared.absY = absSubY;
        if (sc.storages.empty()) {
            prepared.storage = Chunk::PreparedSection{};
            return true;
        }
        if (sc.hasYIndex && sc.yIndex != absSubY) {
            static std::atomic<int> mismatches{0};
            if (mismatches++ < 16)
                Log("chunk", "sub-chunk ({},{}) y mismatch: placed at {} but payload says {}", cx, cz,
                    absSubY, static_cast<int>(sc.yIndex));
            absSubY = sc.yIndex;
            prepared.absY = absSubY;
        }
        const PaletteStorage& st = sc.storages[0];
        ChunkCodec::CellIndices idx;
        if (!ChunkCodec::ExpandIndices(st, idx)) {
            static std::atomic<int> logged{0};
            if (logged++ < 8)
                Log("chunk", "sub-chunk ({},{},{}) storage did not expand (bpb={} palette={})", cx, absSubY,
                    cz, st.bitsPerBlock, st.palette.size());
            return false;
        }
        std::vector<uint16_t> local(st.palette.size());
        for (size_t i = 0; i < local.size(); i++) {
            local[i] = st.persistent ? blockPalette.Intern(st.palette[i])
                       : (st.palette[i] == 0 && !blockPalette.Sequential())
                           ? uint16_t(0)
                           : blockPalette.InternRuntime(st.palette[i]);
            static std::atomic<int> unknownLogged{0};
            if (local[i] != 0 && unknownLogged < 20 && blockPalette.NamesLoaded() &&
                blockPalette.Name(local[i]).empty()) {
                unknownLogged++;
                Log("chunk", "unknown block state hash {} in sub-chunk ({},{},{})", st.palette[i], cx,
                    absSubY, cz);
            }
        }
        std::array<uint16_t, ChunkCodec::kCells> cells;
        for (int i = 0; i < ChunkCodec::kCells; i++)
            cells[static_cast<size_t>(i)] = local[idx[static_cast<size_t>(i)]];
        std::array<uint16_t, ChunkCodec::kCells> liquid{};
        const uint16_t* liquidPtr = nullptr;
        if (sc.storages.size() > 1) {
            const PaletteStorage& ls = sc.storages[1];
            ChunkCodec::CellIndices lidx;
            if (ChunkCodec::ExpandIndices(ls, lidx)) {
                std::vector<uint16_t> llocal(ls.palette.size());
                for (size_t i = 0; i < llocal.size(); i++)
                    llocal[i] = ls.persistent ? blockPalette.Intern(ls.palette[i])
                                              : blockPalette.InternRuntime(ls.palette[i]);
                bool any = false;
                for (int i = 0; i < ChunkCodec::kCells; i++) {
                    liquid[static_cast<size_t>(i)] = llocal[lidx[static_cast<size_t>(i)]];
                    any = any || liquid[static_cast<size_t>(i)] != 0;
                }
                if (any)
                    liquidPtr = liquid.data();
            }
        }
        prepared.storage = Chunk::PrepareSection(cells.data(), liquidPtr);
        {
            static std::atomic<int> shown{0};
            if (shown++ < 12)
                Log("chunk", "decoded ({},{},{}) bpb={} palette={} layers={}", cx, absSubY, cz,
                    st.bitsPerBlock, st.palette.size(), sc.storages.size());
        }
        return true;
    }

    bool GameSession::ChunkContextCurrent(const ChunkLoadContext& context, bool requireSlot) const {
        const auto current = netLevel.CaptureChunkWriteTarget(context.order.x, context.order.z);
        if (!context.target.incarnation || current.generation != context.target.generation ||
            current.generation != context.order.generation ||
            current.incarnation != context.target.incarnation)
            return false;
        return requireSlot ? chunkPipeline.loadOrder.CurrentSlot(context.order)
                           : chunkPipeline.loadOrder.CurrentColumn(context.order);
    }

    bool GameSession::ChunkInputCurrent() const {
        return chunkPipeline.ReceivedGeneration(netLevel) == netLevel.IngestGeneration();
    }

    std::shared_ptr<GameSession::DeferredChunkChanges> GameSession::ActiveChunkChanges(int x, int y, int z) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return {};
        const auto found = chunkPipeline.changes.find({x >> 4, z >> 4});
        if (found == chunkPipeline.changes.end())
            return {};
        auto changes = found->second.lock();
        const auto target = netLevel.CaptureChunkWriteTarget(x >> 4, z >> 4);
        if (!changes || changes->target.generation != target.generation ||
            changes->target.incarnation != target.incarnation || !target.incarnation) {
            chunkPipeline.changes.erase(found);
            return {};
        }
        return changes;
    }

    void GameSession::RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value) {
        if (layer > 1)
            return;
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const unsigned cell = static_cast<unsigned>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            const uint16_t key = static_cast<uint16_t>(cell * 2 + layer);
            changes->sections[y >> 4].cells[key] = {chunkPipeline.loadOrder.NextEditRevision(), value};
        }
    }

    void GameSession::RecordChunkBlockEntityUpdate(int x, int y, int z) {
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            changes->sections[y >> 4].blockEntities[cell] = chunkPipeline.loadOrder.NextEditRevision();
        }
    }

    void GameSession::ApplyPendingChunkChanges(const ChunkLoadContext& context,
                                               PreparedSubChunk& prepared) const {
        if (!context.changes)
            return;
        const auto section = context.changes->sections.find(prepared.absY);
        if (section == context.changes->sections.end())
            return;
        for (const auto& [key, edit] : section->second.cells) {
            if (edit.revision <= context.order.revision)
                continue;
            const int cell = key >> 1;
            if ((key & 1) == 0)
                prepared.storage.SetBlock(cell, edit.value);
            else
                prepared.storage.SetLiquid(cell, edit.value);
        }
    }

    bool GameSession::HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y, int z) const {
        if (!context.changes)
            return false;
        const auto section = context.changes->sections.find(y >> 4);
        if (section == context.changes->sections.end())
            return false;
        const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
        const auto change = section->second.blockEntities.find(cell);
        return change != section->second.blockEntities.end() && change->second > context.order.revision;
    }

}
