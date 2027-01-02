#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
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
#include "network/nethernet/NetherNet.hpp"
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

    void bedrock::ChunkPipeline::HandleLevelChunk(const LevelChunkPacket& pkt,
                                                  std::optional<ChunkLoadContext> resumed) {
        auto& loading = game.Loading();
        auto& level = game.NetLevel();
        auto& palette = game.Palette();

        const uint64_t generation = ReceivedGeneration(game.NetLevel());
        const bool requestMode = IsRequestMode(pkt);
        const bool distant =
            requestMode && std::max(std::abs(pkt.x - loading.viewCenterChunk[0]),
                                    std::abs(pkt.z - loading.viewCenterChunk[1])) > nearRadius;
        ChunkLoadContext context;
        {
            std::lock_guard commitLock(commitMutex);
            if (generation != level.IngestGeneration() || pkt.dimension != game.World().dimensionId)
                return;
            loadOrder.Synchronize(generation);
            if (resumed) {
                context = *resumed;
                if (!ChunkContextCurrent(context, false))
                    return;
            } else {
                // A repeated header before the first section arrives carries
                // no block data. Keep the original target and its blob tickets.
                if (requestMode && !pkt.cacheEnabled) {
                    const auto target = level.CaptureChunkWriteTarget(pkt.x, pkt.z);
                    if (target.incarnation) {
                        std::lock_guard lock(requestMutex);
                        const auto it = columns.find({pkt.x, pkt.z});
                        if (it != columns.end() && colPending.contains({pkt.x, pkt.z})) {
                            const auto& c = it->second;
                            if (c.incarnation == target.incarnation && !c.installed &&
                                c.dim == pkt.dimension && c.biomes == pkt.payload &&
                                c.slots == RequestSlots(pkt, ChunkCodec::Dimension(pkt.dimension).SectionCount()))
                                return;
                        }
                    }
                }
                game.World().NoteModChunk(true, pkt.x, pkt.z);
                if (level.HasChunk(pkt.x, pkt.z)) {
                    level.RemoveChunk(pkt.x, pkt.z);
                    game.BlockEntities().RemoveChunk(pkt.x, pkt.z);
                }
                level.EnsureChunk(pkt.x, pkt.z, true, distant);
                context.order = loadOrder.BeginColumn(pkt.x, pkt.z);
                changes.erase({pkt.x, pkt.z});
                context.target = level.CaptureChunkWriteTarget(pkt.x, pkt.z);
                {
                    std::lock_guard lock(requestMutex);
                    seenColumns.insert({pkt.x, pkt.z});
                }
                loading.chunksReceived++;
                ++counters.levelChunks;
                lastColumnMs = static_cast<int64_t>(Level::NowMs());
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
        const DimensionRange dim = ChunkCodec::Dimension(pkt.dimension);
        if (!requestMode) {
            const uint8_t* p = pkt.payload.data();
            size_t left = pkt.payload.size();
            std::vector<std::pair<int, SubChunkData>> parsed;
            size_t used = 0;
            const char* why = nullptr;
            if (!ChunkCodec::ParseColumn(p, left, pkt.subChunkCount, dim.MinSubChunk(), dim.SectionCount(),
                                         parsed, used, &why)) {
                LogHex("inline column", why ? why : "?", pkt.payload);
                std::lock_guard commitLock(commitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                {
                    std::lock_guard lock(requestMutex);
                    ColumnInfo& c = AddColumn({pkt.x, pkt.z});
                    c.dim = pkt.dimension;
                    c.firstSubY = dim.MinSubChunk();
                    c.slots = dim.SectionCount();
                }
                QueueSubChunkRequests(pkt.dimension, pkt.x, pkt.z, dim.MinSubChunk(), dim.SectionCount());
                return;
            }
            p += used;
            left -= used;
            {
                std::lock_guard commitLock(commitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                if (palette.Sequential() && !parsed.empty()) {
                    const auto top = std::ranges::max_element(parsed, [](const auto& a, const auto& b) {
                        return a.first < b.first;
                    });
                    if (!top->second.storages.empty() && !top->second.storages[0].persistent &&
                        top->second.storages[0].palette.size() == 1) {
                        const int32_t seen = top->second.storages[0].palette[0];
                        if (!palette.SequenceVerified() && palette.SequenceLoaded()) {
                            if (!palette.CalibrateSequence(seen) && palette.SequentialAir() != seen) {
                                palette.SetSequentialAir(seen);
                                Log("block",
                                    "server uses sequential block ids but its air id {} does not match our "
                                    "table; treating it as air (table says '{}')",
                                    seen, game.Palette().Registry().Name(palette.InternRuntime(seen)));
                            }
                        } else if (palette.SequentialAir() < 0) {
                            palette.SetSequentialAir(seen);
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
            // Sections of one block are not worth waking a thread for.
            const auto mixed = std::ranges::count_if(parsed, [](const auto& section) {
                const auto& storages = section.second.storages;
                return storages.size() > 1 || (storages.size() == 1 && storages[0].bitsPerBlock != 0);
            });
            if (mixed >= 4 && decodePool)
                decodePool->ParallelFor(parsed.size(), prepare);
            else
                for (size_t i = 0; i < parsed.size(); ++i)
                    prepare(i);
            std::lock_guard commitLock(commitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            for (auto& result : prepared) {
                if (!result.valid || !loadOrder.MayWriteSection(context.order, result.chunk.absY))
                    continue;
                ApplyPendingChunkChanges(context, result.chunk);
                if (level.SetPreparedSubChunk(pkt.x, pkt.z, result.chunk.absY,
                                              std::move(result.chunk.storage), context.target)) {
                    loadOrder.RecordSectionWrite(context.order, result.chunk.absY);
                    subChunksApplied++;
                }
            }
            // Inline and cache-reassembled columns carry the same biome
            // storages immediately after their block subchunks.
            const size_t biomeBytes = ApplyBiomeColumn(pkt.x, pkt.z, p, left, dim);
            if (left > biomeBytes)
                ParseBlockEntities(p + biomeBytes, left - biomeBytes, true, &context);
            level.MarkComplete(pkt.x, pkt.z);
        } else {
            std::lock_guard commitLock(commitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            ApplyBiomeColumn(pkt.x, pkt.z, pkt.payload.data(), pkt.payload.size(), dim);
            const int slots = RequestSlots(pkt, dim.SectionCount());
            {
                std::lock_guard lock(requestMutex);
                ColumnInfo& c = AddColumn({pkt.x, pkt.z});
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

    void bedrock::ChunkPipeline::ParseBlockEntities(const uint8_t* data, size_t size, bool scan,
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
                const int bx = static_cast<int>(x->NumberOr()), by = static_cast<int>(y->NumberOr()),
                          bz = static_cast<int>(z->NumberOr());
                if (!context || ((bx >> 4) == context->order.x && (bz >> 4) == context->order.z &&
                                 loadOrder.MayWriteSection(context->order, by >> 4) &&
                                 !HasNewerChunkBlockEntity(*context, bx, by, bz)))
                    game.BlockEntities().Set(bx, by, bz, nbt, {data + at, used});
            }
            at += used;
        }
    }

    size_t bedrock::ChunkPipeline::ApplyBiomeColumn(int cx, int cz, const uint8_t* data, size_t size,
                                                    const DimensionRange& dim) {
        size_t off = 0;
        int parsed = 0;
        ChunkCodec::BiomeCells cells{};
        for (int i = 0; i < dim.SectionCount() && off < size; ++i) {
            size_t consumed = 0;
            if (!ChunkCodec::ParseBiomeStorage(data + off, size - off, consumed, cells, parsed != 0))
                break;
            off += consumed;
            game.NetLevel().SetBiomeSubChunk(cx, cz, dim.MinSubChunk() + i, cells.data());
            ++parsed;
        }
        static int logged = 0;
        if (logged < 3) {
            logged++;
            Log("chunk", "biome column ({},{}) subchunks={} payload={}B", cx, cz, parsed, size);
        }
        return off;
    }

    void bedrock::ChunkPipeline::HandleSubChunk(const SubchunkPacket& pkt) {
        auto& level = game.NetLevel();

        const uint64_t generation = ReceivedGeneration(game.NetLevel());
        {
            std::lock_guard commitLock(commitMutex);
            if (generation != level.IngestGeneration() || pkt.dimension != game.World().dimensionId)
                return;
            loadOrder.Synchronize(generation);
            ++counters.subChunkReplies;
        }
        std::vector<SubChunkBody> bodies;
        bodies.reserve(pkt.entries.size());
        std::vector<uint64_t> missing, have;
        for (const SubChunkEntryEntry& e : pkt.entries) {
            const int cx = pkt.origin.x + e.dx, absY = pkt.origin.y + e.dy, cz = pkt.origin.z + e.dz;
            SubChunkBody body;
            body.key = bedrock::SubChunkQueue::Key{static_cast<int>(pkt.dimension), cx, absY, cz};
            const unsigned resultId = static_cast<unsigned>(e.result);
            {
                std::lock_guard commitLock(commitMutex);
                if (generation != level.IngestGeneration())
                    return;
                body.context.target = level.CaptureChunkWriteTarget(cx, cz);
                if (!body.context.target.incarnation && !pkt.cacheEnabled)
                    continue;
                body.context.order = loadOrder.BeginSlot(cx, absY, cz);
                ++counters.results[std::min<size_t>(resultId, counters.results.size() - 1)];
            }
            // Only packet-owned payloads are borrowed. A missing payload uses
            // this job's empty owned vector and never refers to a loop temporary.
            body.borrowed = e.payload ? &*e.payload : nullptr;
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
            } else {
                std::lock_guard lock(requestMutex);
                if (const auto pending = inflight.find(body.key); pending != inflight.end())
                    pending->second = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            }
        }
        SendBlobStatus(missing, have);
        DecodeSubChunkBodies(bodies);
    }

    void bedrock::ChunkPipeline::DecodeSubChunkBodies(const std::vector<SubChunkBody>& bodies) {
        struct Preparation {
            PreparedSubChunk chunk;
            size_t consumed = 0;
            bool valid = false;
        };
        std::vector<Preparation> prepared(bodies.size());
        const auto decode = [this, &bodies, &prepared](size_t i) {
            const auto& body = bodies[i];
            auto& result = prepared[i];
            const int cx = body.key.x, absY = body.key.y, cz = body.key.z;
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
        if (bodies.size() >= 4 && decodePool)
            decodePool->ParallelFor(bodies.size(), decode);
        else
            for (size_t i = 0; i < bodies.size(); ++i)
                decode(i);

        // Preparation can finish in any order. Publication follows the original
        // entry order, including all-air and failure entries, under one reset guard.
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.NetLevel().IngestGeneration());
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
            if (body.requireLatest && !loadOrder.MayWriteSection(body.context.order, result.chunk.absY)) {
                CompleteRequest(body.key, false);
                continue;
            }
            ApplyPendingChunkChanges(body.context, result.chunk);
            const bool installed =
                game.NetLevel().SetPreparedSubChunk(body.key.x, body.key.z, result.chunk.absY,
                                                    std::move(result.chunk.storage), body.context.target);
            if (!installed)
                continue;
            loadOrder.RecordSectionWrite(body.context.order, result.chunk.absY);
            if (!body.allAir)
                subChunksApplied++;
            CompleteRequest(body.key, false, body.context.target.incarnation, result.chunk.absY);
            const auto& bytes = body.Bytes();
            if (!body.allAir && result.consumed < bytes.size())
                ParseBlockEntities(bytes.data() + result.consumed, bytes.size() - result.consumed, false,
                                   body.requireLatest ? &body.context : nullptr);
        }
    }

    bool bedrock::ChunkPipeline::FindBlob(uint64_t hash, std::vector<uint8_t>& out) {
        const auto& replayBlobs = game.Observers().replayBlobs;
        return (replayBlobs && replayBlobs->Get(hash, out)) || BlobCache::Instance().Get(hash, out);
    }

    void bedrock::ChunkPipeline::KeepBlob(uint64_t hash, const std::vector<uint8_t>& blob) {
        auto& observers = game.Observers();
        std::lock_guard lock(observers.blobMutex);
        observers.usedBlobs.insert(hash);
        if (observers.recordedBlobs)
            observers.recordedBlobs->Put(hash, blob.data(), blob.size());
    }

    bool bedrock::ChunkPipeline::LoadBlobs(BlobWait& wait, std::vector<uint64_t>& missing,
                                           std::vector<uint64_t>& have) {
        wait.parts.assign(wait.hashes.size(), {});
        wait.filled.assign(wait.hashes.size(), false);
        wait.missing = 0;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (FindBlob(wait.hashes[i], wait.parts[i])) {
                KeepBlob(wait.hashes[i], wait.parts[i]);
                wait.filled[i] = true;
                have.push_back(wait.hashes[i]);
            } else {
                wait.missing++;
            }
        }
        statBlobHit += wait.hashes.size() - wait.missing;
        statBlobMiss += wait.missing;
        if (wait.missing == 0)
            return true;
        std::lock_guard commitLock(commitMutex);
        loadOrder.Synchronize(game.NetLevel().IngestGeneration());
        if (!ChunkContextCurrent(wait.context, !wait.column.has_value()))
            return false;
        auto& weakChanges = changes[{wait.context.order.x, wait.context.order.z}];
        wait.context.changes = weakChanges.lock();
        if (!wait.context.changes ||
            wait.context.changes->target.generation != wait.context.target.generation ||
            wait.context.changes->target.incarnation != wait.context.target.incarnation) {
            wait.context.changes = std::make_shared<DeferredChunkChanges>();
            wait.context.changes->target = wait.context.target;
            weakChanges = wait.context.changes;
        }
        std::lock_guard<std::mutex> lk(blobMutex);
        const uint64_t id = nextBlobWait++;
        for (size_t i = 0; i < wait.hashes.size(); i++) {
            if (wait.filled[i])
                continue;
            auto& waiters = blobWaiters[wait.hashes[i]];
            if (waiters.empty())
                missing.push_back(wait.hashes[i]);
            waiters.push_back(id);
        }
        wait.askedAt = std::chrono::steady_clock::now();
        blobWaits.emplace(id, std::move(wait));
        return false;
    }

    std::vector<uint8_t> bedrock::ChunkPipeline::JoinBlobs(BlobWait& wait) {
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

    void bedrock::ChunkPipeline::SendBlobStatus(const std::vector<uint64_t>& missing,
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
            if (!game.Send(status)) {
                cacheStalled = true;
                return;
            }
        }
    }

    void bedrock::ChunkPipeline::HandleCachedColumn(const LevelChunkPacket& pkt,
                                                    const ChunkLoadContext& context) {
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

    void bedrock::ChunkPipeline::HandleCacheMiss(const ClientCacheMissResponsePacket& pkt) {
        const uint64_t generation = ReceivedGeneration(game.NetLevel());
        if (generation != game.NetLevel().IngestGeneration())
            return;
        std::vector<BlobWait> ready;
        BlobCache& cache = BlobCache::Instance();
        for (const Blob& blob : pkt.blobs) {
            KeepBlob(blob.hash, blob.payload);
            cache.Put(blob.hash, blob.payload.data(), blob.payload.size());
        }
        cache.Flush();
        {
            std::lock_guard commitLock(commitMutex);
            if (generation != game.NetLevel().IngestGeneration())
                return;
            loadOrder.Synchronize(generation);
            std::lock_guard lock(blobMutex);
            for (const Blob& blob : pkt.blobs) {
                const auto waiters = blobWaiters.find(blob.hash);
                if (waiters == blobWaiters.end())
                    continue;
                for (const uint64_t id : waiters->second) {
                    const auto it = blobWaits.find(id);
                    if (it == blobWaits.end())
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
                        blobWaits.erase(it);
                    }
                }
                blobWaiters.erase(waiters);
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

    void bedrock::ChunkPipeline::RetryBlobWaits() {
        constexpr auto kBlobDeadline = std::chrono::seconds(20);
        const auto now = std::chrono::steady_clock::now();
        {
            std::unique_lock commitLock(commitMutex, std::try_to_lock);
            if (!commitLock.owns_lock())
                return;
            nextBlobSweep = now + std::chrono::milliseconds(100);
            loadOrder.Synchronize(game.NetLevel().IngestGeneration());
            std::vector<bedrock::SubChunkQueue::Key> dropped;
            bool inlineCacheExpired = false;
            {
                std::lock_guard lock(blobMutex);
                for (auto it = blobWaits.begin(); it != blobWaits.end();) {
                    BlobWait& wait = it->second;
                    const bool current = ChunkContextCurrent(wait.context, !wait.column.has_value());
                    if (current && now - wait.askedAt < kBlobDeadline) {
                        ++it;
                        continue;
                    }
                    for (size_t i = 0; i < wait.hashes.size(); i++) {
                        const auto waiters = blobWaiters.find(wait.hashes[i]);
                        if (waiters == blobWaiters.end())
                            continue;
                        std::erase(waiters->second, it->first);
                        if (waiters->second.empty())
                            blobWaiters.erase(waiters);
                    }
                    if (current) {
                        if (wait.column)
                            inlineCacheExpired = true;
                        else
                            dropped.push_back(wait.slot);
                    }
                    it = blobWaits.erase(it);
                }
            }
            std::erase_if(changes, [](const auto& entry) {
                return entry.second.expired();
            });
            for (const auto& key : dropped)
                CompleteRequest(key, true);
            // Full-column mode does not authorize SubchunkRequest. Recover
            // with a new cache-disabled login if the peer never supplies blobs.
            if (inlineCacheExpired || !dropped.empty())
                cacheStalled = true;
        }
    }

    bool bedrock::ChunkPipeline::PrepareSubChunk(int cx, int cz, int absSubY, const SubChunkData& sc,
                                                 PreparedSubChunk& prepared) {
        prepared.absY = absSubY;
        if (sc.storages.empty()) {
            prepared.storage = SectionBlocks{};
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
        ChunkCodec::CellIndices cells;
        const bool uniform = st.bitsPerBlock == 0 && !st.palette.empty() && sc.storages.size() == 1;
        if (!uniform && !ChunkCodec::ExpandIndices(st, cells)) {
            static std::atomic<int> logged{0};
            if (logged++ < 8)
                Log("chunk", "sub-chunk ({},{},{}) storage did not expand (bpb={} palette={})", cx, absSubY,
                    cz, st.bitsPerBlock, st.palette.size());
            return false;
        }
        std::array<uint16_t, 16> smallPalette;
        std::vector<uint16_t> largePalette;
        auto* local = smallPalette.data();
        if (st.palette.size() > smallPalette.size()) {
            largePalette.resize(st.palette.size());
            local = largePalette.data();
        }
        for (size_t i = 0; i < st.palette.size(); i++) {
            local[i] = st.persistent ? game.Palette().Registry().Intern(st.palette[i])
                       : (st.palette[i] == 0 && !game.Palette().Sequential())
                           ? uint16_t(0)
                           : game.Palette().InternRuntime(st.palette[i]);
            static std::atomic<int> unknownLogged{0};
            if (local[i] != 0 && unknownLogged < 20 && game.Palette().Registry().Loaded() &&
                game.Palette().Registry().Name(local[i]).empty()) {
                unknownLogged++;
                Log("chunk", "unknown block state hash {} in sub-chunk ({},{},{})", st.palette[i], cx,
                    absSubY, cz);
            }
        }
        if (uniform) {
            prepared.storage = SectionBlocks{};
            prepared.storage.uniform = local[0];
        } else {
            // Palette indices and local IDs are both 16-bit. Translate in place to
            // keep two extra 8 KiB buffers off the decode thread's stack.
            for (auto& cell : cells)
                cell = local[cell];
            ChunkCodec::CellIndices liquid;
            const uint16_t* liquidPtr = nullptr;
            if (sc.storages.size() > 1) {
                const PaletteStorage& ls = sc.storages[1];
                if (ChunkCodec::ExpandIndices(ls, liquid)) {
                    std::vector<uint16_t> llocal(ls.palette.size());
                    for (size_t i = 0; i < llocal.size(); i++)
                        llocal[i] = ls.persistent ? game.Palette().Registry().Intern(ls.palette[i])
                                                  : game.Palette().InternRuntime(ls.palette[i]);
                    for (auto& cell : liquid)
                        cell = llocal[cell];
                    liquidPtr = liquid.data();
                }
            }
            prepared.storage = SectionBlocks::FromWire(cells.data(), liquidPtr);
        }
        {
            static std::atomic<int> shown{0};
            if (shown++ < 12)
                Log("chunk", "decoded ({},{},{}) bpb={} palette={} layers={}", cx, absSubY, cz,
                    st.bitsPerBlock, st.palette.size(), sc.storages.size());
        }
        return true;
    }

    bool bedrock::ChunkPipeline::ChunkContextCurrent(const ChunkLoadContext& context,
                                                     bool requireSlot) const {
        const auto current = game.NetLevel().CaptureChunkWriteTarget(context.order.x, context.order.z);
        if (!context.target.incarnation || current.generation != context.target.generation ||
            current.generation != context.order.generation ||
            current.incarnation != context.target.incarnation)
            return false;
        return requireSlot ? loadOrder.CurrentSlot(context.order) : loadOrder.CurrentColumn(context.order);
    }

    bool bedrock::ChunkPipeline::ChunkInputCurrent() const {
        return ReceivedGeneration(game.NetLevel()) == game.NetLevel().IngestGeneration();
    }

    std::shared_ptr<bedrock::ChunkPipeline::DeferredChunkChanges>
    bedrock::ChunkPipeline::ActiveChunkChanges(int x, int y, int z) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return {};
        const auto found = changes.find({x >> 4, z >> 4});
        if (found == changes.end())
            return {};
        auto pending = found->second.lock();
        const auto target = game.NetLevel().CaptureChunkWriteTarget(x >> 4, z >> 4);
        if (!pending || pending->target.generation != target.generation ||
            pending->target.incarnation != target.incarnation || !target.incarnation) {
            changes.erase(found);
            return {};
        }
        return pending;
    }

    void bedrock::ChunkPipeline::RecordChunkCellUpdate(int x, int y, int z, unsigned layer, uint16_t value) {
        if (layer > 1)
            return;
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const unsigned cell = static_cast<unsigned>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            const uint16_t key = static_cast<uint16_t>(cell * 2 + layer);
            changes->sections[y >> 4].cells[key] = {loadOrder.NextEditRevision(), value};
        }
    }

    void bedrock::ChunkPipeline::RecordChunkBlockEntityUpdate(int x, int y, int z) {
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            changes->sections[y >> 4].blockEntities[cell] = loadOrder.NextEditRevision();
        }
    }

    void bedrock::ChunkPipeline::ApplyPendingChunkChanges(const ChunkLoadContext& context,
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

    bool bedrock::ChunkPipeline::HasNewerChunkBlockEntity(const ChunkLoadContext& context, int x, int y,
                                                          int z) const {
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
