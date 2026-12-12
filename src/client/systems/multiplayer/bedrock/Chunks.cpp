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

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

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
        thread_local const Level* chunkDispatchLevel = nullptr;
        thread_local uint64_t chunkDispatchGeneration = 0;

        class ChunkDispatchScope {
        public:
            ChunkDispatchScope(const Level& level, uint64_t generation)
                : previousLevel(chunkDispatchLevel), previousGeneration(chunkDispatchGeneration) {
                chunkDispatchLevel = &level;
                chunkDispatchGeneration = generation;
            }
            ~ChunkDispatchScope() {
                chunkDispatchLevel = previousLevel;
                chunkDispatchGeneration = previousGeneration;
            }
        private:
            const Level* previousLevel;
            uint64_t previousGeneration;
        };

        uint64_t ReceivedChunkGeneration(const Level& level) {
            return chunkDispatchLevel == &level ? chunkDispatchGeneration : level.IngestGeneration();
        }
    }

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

    void GameSession::StartChunkWorker() {
        if (chunkThread.joinable()) return;
        {
            std::lock_guard lock(chunkMutex);
            chunkStop = false;
        }
        if (!decodePool)
            decodePool = std::make_unique<ThreadPool>(WorkerOverride(std::getenv("PERLIN_DECODE_THREADS"), DefaultRenderWorkers().decode, 0, 32), true, "perlin-decode");
        chunkThread = std::thread([this] {
            NameThisThread("perlin-chunknet");
            ChunkWorkerMain();
        });
    }

    void GameSession::StopChunkWorker() {
        {
            std::lock_guard<std::mutex> lk(chunkMutex);
            chunkStop = true;
            ++chunkCancellation;
            chunkCompleted = chunkSubmitted;
            chunkIn.clear();
            chunkQueuedBytes = 0;
        }
        chunkCv.notify_all();
        chunkCompletionCv.notify_all();
        if (chunkThread.joinable())
            chunkThread.join();
        // A subsequent start must get live workers, not a stopped pool.
        if (decodePool) decodePool->Stop();
        decodePool.reset();
    }

    void GameSession::QueueChunkPacket(uint32_t id, const std::vector<uint8_t>& body,
                                           const net::context::Settings& codec) {
        {
            std::lock_guard lock(chunkMutex);
            if (chunkStop) return;
            chunkIn.push_back({id, body, codec, ReceivedChunkGeneration(netLevel), ++chunkSubmitted, chunkCancellation});
            chunkQueuedBytes += body.size();
        }
        chunkCv.notify_one();
    }

    bool GameSession::ChunkReceiveBackpressured() {
        std::lock_guard lock(chunkMutex);
#ifdef PERLIN_MOBILE
        constexpr size_t maxBytes = (sizeof(void*) == 4 ? 4u : 8u) << 20;
#else
        constexpr size_t maxBytes = 16u << 20;
#endif
        return chunkQueuedBytes + chunkActiveBytes >= maxBytes ||
               chunkIn.size() + chunkActiveCount >= 512;
    }

    void GameSession::CancelQueuedChunkWork() {
        {
            std::lock_guard lock(chunkMutex);
            chunkIn.clear();
            chunkQueuedBytes = 0;
            ++chunkCancellation;
            chunkCompleted = chunkSubmitted;
        }
        chunkCompletionCv.notify_all();
    }

    GameSession::ChunkBarrierResult GameSession::WaitForEarlierChunkWork(uint64_t generation) {
        std::unique_lock lock(chunkMutex);
        if (chunkStop)
            return ChunkBarrierResult::Cancelled;
        // A sent-packet observer cannot synchronously read the unfinished world
        // dispatch that is calling it, or reorder an entire UI lifecycle safely.
        if (chunkWorkerId == std::this_thread::get_id())
            return ChunkBarrierResult::Reentrant;
        const uint64_t watermark = chunkSubmitted;
        const uint64_t cancellation = chunkCancellation;
        ++chunkBarrierWaiters;
        chunkCompletionCv.notify_all();
        chunkCompletionCv.wait(lock, [&] {
            return chunkCompleted >= watermark || chunkCancellation != cancellation || chunkStop;
        });
        --chunkBarrierWaiters;
        if (chunkCancellation != cancellation || chunkStop || generation != netLevel.IngestGeneration())
            return ChunkBarrierResult::Cancelled;
        return ChunkBarrierResult::Ready;
    }

    void GameSession::ChunkWorkerMain() {
        std::deque<ChunkPacket> batch;
        {
            std::lock_guard lock(chunkMutex);
            chunkWorkerId = std::this_thread::get_id();
        }
        for (;;) {
            {
                std::unique_lock lock(chunkMutex);
                chunkBusy = false;
                chunkCompletionCv.notify_all();
                chunkCv.wait(lock, [&] { return chunkStop || !chunkIn.empty(); });
                if (chunkStop) {
                    chunkWorkerId = {};
                    chunkCompletionCv.notify_all();
                    return;
                }
                batch.swap(chunkIn);
                chunkActiveBytes = std::exchange(chunkQueuedBytes, 0);
                chunkActiveCount = batch.size();
                chunkBusy = true;
            }
            for (auto& packet : batch) {
                bool current;
                {
                    std::lock_guard lock(chunkMutex);
                    current = !chunkStop && packet.cancellation == chunkCancellation;
                }
                if (current && !Cancelled() && packet.generation == netLevel.IngestGeneration()) {
                    const ChunkDispatchScope chunkScope(netLevel, packet.generation);
                    const net::context::ScopedSettings codecScope(packet.codec);
                    dispatcher.Dispatch(packet.id, packet.body.data(), packet.body.size());
                }
                {
                    std::lock_guard lock(chunkMutex);
                    chunkActiveBytes -= packet.body.size();
                    std::vector<uint8_t>().swap(packet.body);
                    --chunkActiveCount;
                    chunkCompleted = std::max(chunkCompleted, packet.sequence);
                }
                chunkCompletionCv.notify_all();
            }
            batch.clear();
        }
    }

    void GameSession::PruneChunks(int centerX, int centerZ, int radius) {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        auto outside = [&](const ChunkPos& p) {
            return ChunkBounds::Outside(p.x, p.z, centerX, centerZ, radius);
        };
        std::vector<ChunkPos> loaded;
        netLevel.CollectOutsideChunks(centerX, centerZ, radius, loaded);
        for (const ChunkPos& p : loaded) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        std::lock_guard<std::mutex> lk(reqMutex);
        // A publisher radius reduction can remove tens of thousands of
        // columns. Sweep each request container once, not once per column.
        std::erase_if(columns, [&](const auto& entry) { return outside(entry.first); });
        seenColumns.EraseOutside(centerX, centerZ, radius);
        chunkLoadOrder.ForgetOutside(centerX, centerZ, radius);
        ForgetColumnRequestsIf(outside, false);
    }

    // Caller holds both chunkCommitMutex and reqMutex. Keep load tickets and
    // actual queued requests in sync; erased requestedSlots alone did not stop
    // the nearest queues from sending stale subchunk requests.
    void GameSession::ForgetColumnRequestsIf(const std::function<bool(const ChunkPos&)>& discard,
                                                bool forgetLoadOrder) {
        if (forgetLoadOrder) chunkLoadOrder.ForgetColumnsIf(discard);
        std::erase_if(chunkChanges, [&](const auto& entry) { return discard(entry.first); });
        const auto inColumn = [&](const std::tuple<int, int, int, int>& key) {
            return discard({std::get<1>(key), std::get<3>(key)});
        };
        std::erase_if(inflight, [&](const auto& entry) { return inColumn(entry.first); });
        std::erase_if(retries, [&](const auto& entry) { return inColumn(entry.first); });
        std::erase_if(requestedSlots, inColumn);
        reqQueue.EraseIf(inColumn);
        reqQueueFar.EraseIf(inColumn);
        std::erase_if(colPending, [&](const auto& entry) {
            return discard({entry.first.first, entry.first.second});
        });
    }

    void GameSession::OnGamePacket(uint32_t id, const std::vector<uint8_t>& body, bool injected) {
        if (Cancelled()) return;
        const net::context::Settings codec = PacketCodecSettings();
        const net::context::ScopedSettings codecScope(codec);
        diagPackets++;
        rxBytes += body.size();
        diagLastId = id;
        lastPacketMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
        {
            std::lock_guard<std::mutex> lk(idCountMutex);
            idCounts[id]++;
        }
        if (onPacket)
            onPacket(id, body);
        if (tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (recordTap)
                recordTap(injected ? 2 : 0, id, body);
        }
        if (dropActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(dropMutex);
            if (std::ranges::find(dropped, id) != dropped.end())
                return;
        }
        {
            static std::atomic<unsigned> dumped{0};
            const unsigned number = dumped.load(std::memory_order_relaxed);
            if (number < 12 && dumped.fetch_add(1, std::memory_order_relaxed) < 12) {
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (size_t i = 0; i < body.size() && i < 64; i++) {
                    h += hx[body[i] >> 4];
                    h += hx[body[i] & 15];
                }
                Log("net", "packet #{} id {} len {} hex {}", number + 1, id, body.size(), h);
            }
        }
        {
            static std::set<uint32_t> seen;
            static std::mutex seenMutex;
            std::lock_guard lock(seenMutex);
            if (seen.insert(id).second)
                Log("net", "first {} (id {}, {} bytes)", PacketName(id), id, body.size());
        }

        packetlog::Record(false, id, body.data(), body.size());
        if (id == LevelChunkPacket::kId || id == SubchunkPacket::kId ||
            id == ClientCacheMissResponsePacket::kId || id == proto::UpdateBlockPacket::kId ||
            id == proto::UpdateBlockSyncedPacket::kId || id == proto::UpdateSubchunkBlocksPacket::kId ||
            id == proto::BlockEntityDataPacket::kId) {
            QueueChunkPacket(id, body, codec);
            return;
        }
        bool worldRead = id == proto::ContainerOpenPacket::kId || id == proto::OpenSignPacket::kId;
        if (id == proto::LevelEventPacket::kId) {
            proto::LevelEventPacket event;
            net::ReadStream stream(body.data(), body.size());
            if (proto::Read(stream, event))
                worldRead = event.event == proto::LevelEventPacketEvent::BlockStartBreak ||
                            event.event == proto::LevelEventPacketEvent::BlockBreakSpeed ||
                            event.event == proto::LevelEventPacketEvent::BlockStopBreak;
        }
        if (worldRead) {
            const uint64_t generation = ReceivedChunkGeneration(netLevel);
            const auto barrier = WaitForEarlierChunkWork(generation);
            if (barrier == ChunkBarrierResult::Cancelled)
                return;
            if (barrier == ChunkBarrierResult::Reentrant) {
                Log("chunk", "cancelled reentrant world-reading packet {} from the chunk worker", PacketName(id));
                return;
            }
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            dispatcher.Dispatch(id, body.data(), body.size());
            return;
        }
        dispatcher.Dispatch(id, body.data(), body.size());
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
        w.write(abi::EventChunk{x, z, static_cast<abi::Dimension>(dimensionId.load())});
        mm.Queue(event, std::move(w));
    }

    void GameSession::HandleLevelChunk(const LevelChunkPacket& pkt,
                                           std::optional<ChunkLoadContext> resumed) {
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        const bool requestMode = IsRequestMode(pkt);
        const bool distant = requestMode && std::max(std::abs(pkt.x - viewCenterChunk[0]),
                                                 std::abs(pkt.z - viewCenterChunk[1])) > nearRadius;
        ChunkLoadContext context;
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != dimensionId)
                return;
            chunkLoadOrder.Synchronize(generation);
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
                context.order = chunkLoadOrder.BeginColumn(pkt.x, pkt.z);
                chunkChanges.erase({pkt.x, pkt.z});
                context.target = netLevel.CaptureChunkWriteTarget(pkt.x, pkt.z);
                {
                    std::lock_guard lock(reqMutex);
                    seenColumns.insert({pkt.x, pkt.z});
                }
                chunksReceived++;
                statLevelChunks++;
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
                std::lock_guard commitLock(chunkCommitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                {
                    std::lock_guard lock(reqMutex);
                    ColumnInfo& c = columns[ChunkPos{pkt.x, pkt.z}];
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
                std::lock_guard commitLock(chunkCommitMutex);
                if (!ChunkContextCurrent(context, false))
                    return;
                if (blockPalette.Sequential() && !parsed.empty()) {
                    const auto top = std::ranges::max_element(
                        parsed, [](const auto& a, const auto& b) { return a.first < b.first; });
                    if (!top->second.storages.empty() && !top->second.storages[0].persistent &&
                        top->second.storages[0].palette.size() == 1) {
                        const int32_t seen = top->second.storages[0].palette[0];
                        if (!blockPalette.SequenceVerified() && blockPalette.SequenceLoaded()) {
                            if (!blockPalette.CalibrateSequence(seen) && blockPalette.SequentialAir() != seen) {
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
                prepared[i].valid = PrepareSubChunk(pkt.x, pkt.z, parsed[i].first, parsed[i].second,
                                                    prepared[i].chunk);
            };
            if (parsed.size() >= 4 && decodePool)
                decodePool->ParallelFor(parsed.size(), prepare);
            else
                for (size_t i = 0; i < parsed.size(); ++i)
                    prepare(i);
            std::lock_guard commitLock(chunkCommitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            for (auto& result : prepared) {
                if (!result.valid || !chunkLoadOrder.MayWriteSection(context.order, result.chunk.absY))
                    continue;
                ApplyPendingChunkChanges(context, result.chunk);
                if (netLevel.SetPreparedSubChunk(pkt.x, pkt.z, result.chunk.absY,
                                                std::move(result.chunk.storage), context.target)) {
                    chunkLoadOrder.RecordSectionWrite(context.order, result.chunk.absY);
                    statSubChunksApplied++;
                }
            }
            if (left > 0)
                ParseBlockEntities(p, left, true, &context);
            netLevel.MarkComplete(pkt.x, pkt.z);
        } else {
            std::lock_guard commitLock(chunkCommitMutex);
            if (!ChunkContextCurrent(context, false))
                return;
            ApplyBiomeColumn(pkt.x, pkt.z, pkt.payload);
            const int slots = RequestSlots(pkt, dim.slots);
            {
                std::lock_guard lock(reqMutex);
                ColumnInfo& c = columns[ChunkPos{pkt.x, pkt.z}];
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
                                 chunkLoadOrder.MayWriteSection(context->order, by >> 4) &&
                                 !HasNewerChunkBlockEntity(*context, bx, by, bz)))
                    blockEntities.Set(bx, by, bz, nbt);
            }
            at += used;
        }
    }

    void GameSession::ApplyBiomeColumn(int cx, int cz, const std::vector<uint8_t>& payload) {
        const DimensionInfo& dim = ChunkCodec::Dimension(dimensionId);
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
                storage.words[word] = static_cast<uint32_t>(bytes[0]) |
                                      (static_cast<uint32_t>(bytes[1]) << 8) |
                                      (static_cast<uint32_t>(bytes[2]) << 16) |
                                      (static_cast<uint32_t>(bytes[3]) << 24);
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
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration() || pkt.dimension != dimensionId)
                return;
            chunkLoadOrder.Synchronize(generation);
        }
        statSubChunkReplies++;
        std::vector<SubChunkBody> bodies;
        bodies.reserve(pkt.entries.size());
        std::vector<uint64_t> missing, have;
        for (const SubChunkEntryEntry& e : pkt.entries) {
            const int cx = pkt.origin.x + e.dx, absY = pkt.origin.y + e.dy, cz = pkt.origin.z + e.dz;
            SubChunkBody body;
            body.key = std::make_tuple(pkt.dimension, cx, absY, cz);
            {
                std::lock_guard commitLock(chunkCommitMutex);
                if (generation != netLevel.IngestGeneration())
                    return;
                body.context.target = netLevel.CaptureChunkWriteTarget(cx, cz);
                if (!body.context.target.incarnation && !pkt.cacheEnabled)
                    continue;
                body.context.order = chunkLoadOrder.BeginSlot(cx, absY, cz);
            }
            // Only packet-owned payloads are borrowed. A missing payload uses
            // this job's empty owned vector and never refers to a loop temporary.
            body.borrowed = e.payload ? &*e.payload : nullptr;
            const unsigned resultId = static_cast<unsigned>(e.result);
            statResult[resultId < 7 ? resultId : 7]++;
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
        if (bodies.size() >= 4 && decodePool)
            decodePool->ParallelFor(bodies.size(), decode);
        else
            for (size_t i = 0; i < bodies.size(); ++i)
                decode(i);

        // Preparation can finish in any order. Publication follows the original
        // entry order, including all-air and failure entries, under one reset guard.
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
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
            if (body.requireLatest && !chunkLoadOrder.MayWriteSection(body.context.order, result.chunk.absY)) {
                CompleteRequest(body.key, false);
                continue;
            }
            ApplyPendingChunkChanges(body.context, result.chunk);
            const bool installed = netLevel.SetPreparedSubChunk(std::get<1>(body.key), std::get<3>(body.key),
                                                               result.chunk.absY, std::move(result.chunk.storage),
                                                               body.context.target);
            if (!installed)
                continue;
            chunkLoadOrder.RecordSectionWrite(body.context.order, result.chunk.absY);
            if (!body.allAir)
                statSubChunksApplied++;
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
        statBlobHit += wait.hashes.size() - wait.missing;
        statBlobMiss += wait.missing;
        if (wait.missing == 0)
            return true;
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        if (!ChunkContextCurrent(wait.context, !wait.column.has_value()))
            return false;
        auto& weakChanges = chunkChanges[{wait.context.order.x, wait.context.order.z}];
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

    void GameSession::SendBlobStatus(const std::vector<uint64_t>& missing, const std::vector<uint64_t>& have) {
        constexpr size_t kMaxPerList = 0xFFF;
        size_t m = 0, h = 0;
        while (m < missing.size() || h < have.size()) {
            ClientCacheBlobStatusPacket status;
            const size_t mn = std::min(kMaxPerList, missing.size() - m), hn = std::min(kMaxPerList, have.size() - h);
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
        const uint64_t generation = ReceivedChunkGeneration(netLevel);
        if (generation != netLevel.IngestGeneration())
            return;
        std::vector<BlobWait> ready;
        for (const Blob& blob : pkt.blobs)
            BlobCache::Instance().Put(blob.hash, blob.payload.data(), blob.payload.size());
        BlobCache::Instance().Flush();
        {
            std::lock_guard commitLock(chunkCommitMutex);
            if (generation != netLevel.IngestGeneration())
                return;
            chunkLoadOrder.Synchronize(generation);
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

    void GameSession::RetryBlobWaits() {
        constexpr auto kAskAgain = std::chrono::seconds(3);
        constexpr int kMaxAsks = 3;
        const auto now = std::chrono::steady_clock::now();
        std::vector<uint64_t> missing;
        {
            std::lock_guard commitLock(chunkCommitMutex);
            chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
            std::vector<std::tuple<int, int, int, int>> dropped;
            std::vector<std::pair<ChunkLoadContext, int>> droppedColumns;
            {
                std::lock_guard lock(blobMutex);
                for (auto it = blobWaits.begin(); it != blobWaits.end();) {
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
                        const auto waiters = blobWaiters.find(wait.hashes[i]);
                        if (waiters == blobWaiters.end())
                            continue;
                        std::erase(waiters->second, it->first);
                        if (waiters->second.empty())
                            blobWaiters.erase(waiters);
                    }
                    if (current) {
                        if (wait.column)
                            droppedColumns.emplace_back(wait.context, wait.column->dimension);
                        else
                            dropped.push_back(wait.slot);
                    }
                    it = blobWaits.erase(it);
                }
            }
            std::erase_if(chunkChanges, [](const auto& entry) { return entry.second.expired(); });
            for (const auto& key : dropped)
                CompleteRequest(key, true);
            // A lost full-column cache response must not leave its reserved column
            // empty forever. Request only sections that no newer reply has filled.
            for (const auto& [context, dimension] : droppedColumns) {
                const DimensionInfo info = ChunkCodec::Dimension(dimension);
                {
                    std::lock_guard lock(reqMutex);
                    ColumnInfo& column = columns[{context.order.x, context.order.z}];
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
            current.generation != context.order.generation || current.incarnation != context.target.incarnation)
            return false;
        return requireSlot ? chunkLoadOrder.CurrentSlot(context.order)
                           : chunkLoadOrder.CurrentColumn(context.order);
    }

    bool GameSession::ChunkInputCurrent() const {
        return ReceivedChunkGeneration(netLevel) == netLevel.IngestGeneration();
    }

    std::shared_ptr<GameSession::DeferredChunkChanges> GameSession::ActiveChunkChanges(int x, int y, int z) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return {};
        const auto found = chunkChanges.find({x >> 4, z >> 4});
        if (found == chunkChanges.end())
            return {};
        auto changes = found->second.lock();
        const auto target = netLevel.CaptureChunkWriteTarget(x >> 4, z >> 4);
        if (!changes || changes->target.generation != target.generation ||
            changes->target.incarnation != target.incarnation || !target.incarnation) {
            chunkChanges.erase(found);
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
            changes->sections[y >> 4].cells[key] = {chunkLoadOrder.NextEditRevision(), value};
        }
    }

    void GameSession::RecordChunkBlockEntityUpdate(int x, int y, int z) {
        if (auto changes = ActiveChunkChanges(x, y, z)) {
            const uint16_t cell = static_cast<uint16_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15));
            changes->sections[y >> 4].blockEntities[cell] = chunkLoadOrder.NextEditRevision();
        }
    }

    void GameSession::ApplyPendingChunkChanges(const ChunkLoadContext& context, PreparedSubChunk& prepared) const {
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

    void GameSession::QueueSubChunkRequests(int dim, int cx, int cz, int firstSubY, int count, bool distant) {
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (int i = 0; i < count; i++) {
                auto key = std::make_tuple(dim, cx, firstSubY + i, cz);
                if (!requestedSlots.insert(key).second)
                    continue;
                colPending[{cx, cz}]++;
                retries.erase(key);
                (distant ? reqQueueFar : reqQueue).push(key);
            }
            idle = colPending.find({cx, cz}) == colPending.end();
        }
        if (idle)
            netLevel.MarkComplete(cx, cz);
    }

    void GameSession::ReloadChunks() {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        std::vector<std::pair<ChunkPos, ColumnInfo>> cols;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (const auto& [pos, info] : columns)
                cols.emplace_back(pos, ColumnInfo{info.dim, info.firstSubY, info.slots, {}});
            requestedSlots.clear();
            colPending.clear();
            retries.clear();
            inflight.clear();
            reqQueue = {};
            reqQueueFar = {};
        }
        for (const auto& [pos, info] : cols) {
            if (info.dim != dimensionId)
                continue;
            const bool distant = std::max(std::abs(pos.x - viewCenterChunk[0]),
                                      std::abs(pos.z - viewCenterChunk[1])) > nearRadius;
            if (distant) {
                const int take = std::min(info.slots, 3);
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY + info.slots - take, take, true);
            } else {
                QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots);
            }
        }
        netLevel.MarkAllDirty();
        Log("chunk", "reload requested for {} columns", cols.size());
    }

    void GameSession::DropSlot(const std::tuple<int, int, int, int>& key,
                                  std::vector<std::pair<int, int>>& completed) {
        if (requestedSlots.erase(key) == 0)
            return;
        const std::pair<int, int> column{std::get<1>(key), std::get<3>(key)};
        const auto it = colPending.find(column);
        if (it != colPending.end() && --it->second <= 0) {
            colPending.erase(it);
            completed.push_back(column);
        }
    }

    void GameSession::FinishColumns(const std::vector<std::pair<int, int>>& columns) {
        for (const auto& column : columns)
            netLevel.MarkComplete(column.first, column.second);
    }

    bool GameSession::ColumnSettled(int cx, int cz) const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(reqMutex));
        if (IsJava()) return netLevel.ColumnReady(cx,cz);
        if (!seenColumns.contains({cx, cz}))
            return false;
        return colPending.find({cx, cz}) == colPending.end();
    }

    void GameSession::CompleteRequest(const std::tuple<int, int, int, int>& key, bool retry) {
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            inflight.erase(key);
            if (retry && requestedSlots.contains(key) && ++retries[key] <= kMaxSubChunkRetries) {
                reqQueue.push(key);
                return;
            }
            retries.erase(key);
            DropSlot(key, completed);
        }
        FinishColumns(completed);
    }

    int GameSession::PendingSubChunkRequests() const {
        std::lock_guard<std::mutex> lk(const_cast<std::mutex&>(reqMutex));
        return static_cast<int>(reqQueue.size());
    }

    void GameSession::FillUnstreamedColumns() {
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        const auto now = std::chrono::steady_clock::now();
        if (now - lastFill < std::chrono::milliseconds(750))
            return;
        if (static_cast<int64_t>(Level::NowMs()) - lastColumnMs.load() < 1500 || lastColumnMs.load() == 0)
            return;
        lastFill = now;
        const int cx = viewCenterChunk[0], cz = viewCenterChunk[1];
        int radius = chunkRadius;
        if (const int granted = grantedRadius.load(); granted > 0)
            radius = std::min(radius, granted);
        if (viewRadiusChunks > 0)
            radius = std::min(radius, viewRadiusChunks);
        const DimensionInfo& dim = ChunkCodec::Dimension(dimensionId);
        constexpr size_t kPerScan = 48;
        std::vector<ChunkPos> missing;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (int ring = 0; ring <= radius && missing.size() < kPerScan; ring++) {
                for (int dx = -ring; dx <= ring && missing.size() < kPerScan; dx++) {
                    for (int dz = -ring; dz <= ring && missing.size() < kPerScan; dz++) {
                        if (std::max(std::abs(dx), std::abs(dz)) != ring ||
                            dx * dx + dz * dz > radius * radius)
                            continue;
                        if (!seenColumns.contains({cx + dx, cz + dz}))
                            missing.push_back({cx + dx, cz + dz});
                    }
                }
            }
        }
        if (missing.empty())
            return;
        for (const ChunkPos& p : missing) {
            const bool distant = std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius;
            netLevel.EnsureChunk(p.x, p.z, true, distant);
            {
                std::lock_guard<std::mutex> lk(reqMutex);
                seenColumns.insert({p.x, p.z});
                ColumnInfo& c = columns[p];
                c.dim = dimensionId;
                c.firstSubY = dim.MinSubChunk();
                c.slots = dim.slots;
            }
            if (distant) {
                QueueSubChunkRequests(dimensionId, p.x, p.z, dim.MinSubChunk() + 6, 8, true);
            } else {
                QueueSubChunkRequests(dimensionId, p.x, p.z, dim.MinSubChunk(), dim.slots, false);
            }
        }
        statFilled += missing.size();
        static int logged = 0;
        if (logged++ < 8)
            Log("chunk",
                "client-side generation: requesting {} columns the server did not stream ({} so far, radius "
                "{})",
                missing.size(), statFilled, radius);
    }

    void GameSession::UpdateColumnLod() {
        const int cx = viewCenterChunk[0], cz = viewCenterChunk[1];
        if (cx == lodScanCentre[0] && cz == lodScanCentre[1] && nearRadius == lodScanRadius)
            return;
        std::lock_guard commitLock(chunkCommitMutex);
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        lodScanRadius = nearRadius;
        lodScanCentre[0] = cx;
        lodScanCentre[1] = cz;
        std::vector<ChunkPos> candidates, demote;
        std::unordered_set<ChunkPos, ChunkPosHash> recoverable;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            // Inline (server-supplied) columns are not recoverable LOD work.
            // When there are none, the full level walk below cannot demote
            // anything and there are no promotion candidates.
            if (columns.empty()) return;
            recoverable.reserve(columns.size());
            for (const auto& entry : columns) {
                recoverable.insert(entry.first);
                if (std::max(std::abs(entry.first.x - cx), std::abs(entry.first.z - cz)) <= nearRadius)
                    candidates.push_back(entry.first);
            }
        }
        {
            std::lock_guard<std::mutex> lk(netLevel.mutex);
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                            [&](const ChunkPos& p) {
                                                const auto found = netLevel.chunks.find(p);
                                                return found != netLevel.chunks.end() &&
                                                       !found->second.lodOnly;
                                            }),
                             candidates.end());
            for (const auto& entry : netLevel.chunks) {
                const ChunkPos& p = entry.first;
                if (!entry.second.lodOnly && recoverable.contains(p) &&
                    std::max(std::abs(p.x - cx), std::abs(p.z - cz)) > nearRadius + 3)
                    demote.push_back(p);
            }
        }
        std::vector<std::pair<ChunkPos, ColumnInfo>> promote;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (const ChunkPos& p : candidates)
                if (const auto found = columns.find(p); found != columns.end())
                    promote.emplace_back(p, found->second);
        }
        for (const ChunkPos& p : demote) {
            netLevel.RemoveChunk(p.x, p.z);
            blockEntities.RemoveChunk(p.x, p.z);
            NoteModChunk(false, p.x, p.z);
        }
        if (!demote.empty()) {
            std::lock_guard<std::mutex> lk(reqMutex);
            const std::unordered_set<ChunkPos, ChunkPosHash> discarded(demote.begin(), demote.end());
            ForgetColumnRequestsIf([&](const ChunkPos& p) { return discarded.contains(p); });
        }
        for (const auto& [pos, info] : promote) {
            if (info.slots <= 0)
                continue;
            if (!netLevel.PromoteLodOnly(pos.x, pos.z)) {
                netLevel.EnsureChunk(pos.x, pos.z, true, false);
                std::lock_guard<std::mutex> lk(reqMutex);
                seenColumns.insert({pos.x, pos.z});
            }
            ApplyBiomeColumn(pos.x, pos.z, info.biomes);
            QueueSubChunkRequests(info.dim, pos.x, pos.z, info.firstSubY, info.slots, false);
        }
    }

    void GameSession::PumpRequests(int budget) {
        constexpr size_t kMaxBatch = 32;
        RetryBlobWaits();
        auto now = std::chrono::steady_clock::now();
        std::vector<std::pair<int, int>> completed;
        {
            std::lock_guard<std::mutex> lk(reqMutex);
            for (auto it = inflight.begin(); it != inflight.end();) {
                if (now - it->second < std::chrono::seconds(5)) {
                    ++it;
                    continue;
                }
                auto key = it->first;
                it = inflight.erase(it);
                if (requestedSlots.contains(key) && ++retries[key] <= kMaxSubChunkRetries) {
                    reqQueue.push(key);
                } else {
                    retries.erase(key);
                    DropSlot(key, completed);
                }
            }
        }
        FinishColumns(completed);
        const auto deadline = now + std::chrono::milliseconds(Initialized() ? 2 : 6);
        for (int i = 0; i < budget && (i == 0 || std::chrono::steady_clock::now() < deadline); i++) {
            int dimension = 0, cx = 0, cz = 0, firstY = 0, count = 0;
            {
                std::lock_guard<std::mutex> lk(reqMutex);
                const bool farOk = netLevel.lodOnlyCount.load() < 1500 && inflight.size() < 3000;
                reqQueue.SetCenter(viewCenterChunk[0], viewCenterChunk[1]);
                reqQueueFar.SetCenter(viewCenterChunk[0], viewCenterChunk[1]);
                const auto discardStale = [&](NearestQueue& q) {
                    while (!q.empty() && !requestedSlots.contains(q.front())) q.pop();
                };
                discardStale(reqQueue);
                discardStale(reqQueueFar);
                NearestQueue& queue = !reqQueue.empty() ? reqQueue : reqQueueFar;
                if (queue.empty() || (&queue == &reqQueueFar && !farOk))
                    break;
                auto key = queue.front();
                dimension = std::get<0>(key);
                cx = std::get<1>(key);
                firstY = std::get<2>(key);
                cz = std::get<3>(key);
                std::array<int, kMaxBatch> ys{};
                size_t used = 0;
                while (!queue.empty() && used < kMaxBatch) {
                    auto k = queue.front();
                    if (std::get<0>(k) != dimension || std::get<1>(k) != cx || std::get<3>(k) != cz)
                        break;
                    queue.pop();
                    if (!requestedSlots.contains(k)) continue;
                    ys[used++] = std::get<2>(k);
                    inflight[k] = now;
                }
                count = static_cast<int>(used);
                for (size_t j = 1; j < used; j++) {
                    if (ys[j] != ys[j - 1] + 1) {
                        for (size_t k = j; k < used; k++) {
                            auto rk = std::make_tuple(dimension, cx, ys[k], cz);
                            inflight.erase(rk);
                            queue.push(rk);
                        }
                        count = static_cast<int>(j);
                        break;
                    }
                }
            }
            if (count == 0) continue;
            SubchunkRequestPacket req;
            req.requests.reserve(static_cast<size_t>(count));
            req.dimension = dimension;
            req.origin = {cx, 0, cz};
            for (int i = 0; i < count; i++)
                req.requests.push_back({0, static_cast<int8_t>(firstY + i), 0});
            Send(req);
            statRequestsSent += count;
        }
        LogChunkStats();
    }

    void GameSession::LogChunkStats() {
        auto now = std::chrono::steady_clock::now();
        if (now - lastStatLog < std::chrono::seconds(3))
            return;
        lastStatLog = now;
        if (statLevelChunks == 0 && statRequestsSent == 0)
            return;
        Log("chunk",
            "stats: levelChunks={} requestsSent={} replies={} subChunksApplied={} failed={} "
            "results[0..6,other]={},{},{},{},{},{},{},{} queued={}+{} lodOnly={} inflight={} blocksKnown={} blobs hit={} miss={} wire={}KB",
            statLevelChunks, statRequestsSent, statSubChunkReplies, statSubChunksApplied.load(),
            statSubChunksFailed, statResult[0], statResult[1], statResult[2], statResult[3], statResult[4],
            statResult[5], statResult[6], statResult[7], reqQueue.size(), reqQueueFar.size(),
            netLevel.lodOnlyCount.load(), inflight.size(), blockPalette.Count(),
            statBlobHit.load(), statBlobMiss.load(), rxWireBytes.load() / 1024);
    }

}
