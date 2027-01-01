#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"
#include "MovementProtocolFixtures.hpp"
#include "../support/SavedEnvironment.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/CustomBlocks.hpp"
#include "util/VarInt.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

namespace perlin {
    struct ChunkPipelineTestAccess {
        static void PrepareQueue(bedrock::GameSession& session);
        static void StartWorker(bedrock::GameSession& session, size_t expectedPackets);
        static void StopWorker(bedrock::GameSession& session) {
            session.chunkPipeline.Stop();
        }
        static void Reset(bedrock::GameSession& session) {
            session.ResetWorldForDimension();
        }
        static net::PacketDispatcher::Result Dispatch(bedrock::GameSession& session, uint32_t id,
                                                      const std::vector<uint8_t>& bytes) {
            return session.dispatcher.Dispatch(id, bytes.data(), bytes.size());
        }
        static size_t PendingBlobs(bedrock::GameSession& session) {
            std::lock_guard lock(session.chunkPipeline.blobMutex);
            return session.chunkPipeline.blobWaits.size();
        }
        static std::vector<uint64_t> UsedBlobs(bedrock::GameSession& session) {
            std::lock_guard lock(session.Observers().blobMutex);
            std::vector<uint64_t> used(session.Observers().usedBlobs.begin(),
                                       session.Observers().usedBlobs.end());
            std::ranges::sort(used);
            return used;
        }
        static bool ExpireBlobs(bedrock::GameSession& session) {
            {
                std::lock_guard lock(session.chunkPipeline.blobMutex);
                for (auto& [id, wait] : session.chunkPipeline.blobWaits) {
                    (void)id;
                    wait.askedAt = std::chrono::steady_clock::now() - std::chrono::seconds(21);
                }
            }
            session.chunkPipeline.RetryBlobWaits();
            return session.chunkPipeline.cacheStalled.exchange(false);
        }
        static std::pair<size_t, size_t> Changes(bedrock::GameSession& session, int x, int z) {
            std::lock_guard lock(session.chunkPipeline.commitMutex);
            const auto found = session.chunkPipeline.changes.find({x, z});
            if (found == session.chunkPipeline.changes.end())
                return {};
            const auto changes = found->second.lock();
            if (!changes)
                return {};
            size_t cells = 0, entities = 0;
            for (const auto& [y, section] : changes->sections) {
                (void)y;
                cells += section.cells.size();
                entities += section.blockEntities.size();
            }
            return {cells, entities};
        }
        static size_t ChangeColumns(bedrock::GameSession& session) {
            std::lock_guard lock(session.chunkPipeline.commitMutex);
            return session.chunkPipeline.changes.size();
        }
        static bool WaitForReaderBarrier(bedrock::GameSession& session) {
            std::unique_lock lock(session.chunkPipeline.mutex);
            return session.chunkPipeline.completionCv.wait_for(lock, std::chrono::seconds(5), [&] {
                return session.chunkPipeline.barrierWaiters != 0;
            });
        }
        static size_t SettleBlocksBesidePlayer(bedrock::GameSession& session) {
            return session.chunkPipeline.SettleBlocksBesidePlayer(std::chrono::seconds(5));
        }
        static proto::ContainerSlotType ChestSlotType(bedrock::GameSession& session) {
            return session.inventoryState.chestSlotType;
        }
        static bool InventoryOpen(bedrock::GameSession& session) {
            return session.Carried().window.open;
        }
    };

    void ChunkPipelineTestAccess::PrepareQueue(bedrock::GameSession& session) {
        session.chunkPipeline.Stop();
        auto& pipeline = session.chunkPipeline;
        pipeline.decodePool = std::make_unique<ThreadPool>(2, false, "chunk-test");
        // Accept the entire first batch before the worker can take any of it.
        std::lock_guard lock(pipeline.mutex);
        pipeline.stop = false;
    }

    void ChunkPipelineTestAccess::StartWorker(bedrock::GameSession& session, size_t expectedPackets) {
        {
            std::lock_guard lock(session.chunkPipeline.mutex);
            EXPECT_EQ(session.chunkPipeline.in.size(), expectedPackets)
                << "the receive queue contains the full batch before the worker starts";
        }
        session.chunkPipeline.Start();
    }
}

namespace {
    using namespace perlin;

    std::vector<uint8_t> Subchunk(int y, int32_t block) {
        ChunkCodec::CellIds cells;
        cells.fill(block);
        std::vector<uint8_t> bytes{9, 1, static_cast<uint8_t>(y)};
        ChunkCodec::WriteStorage(bytes, cells);
        return bytes;
    }

    void Sign(std::vector<uint8_t>& bytes, int x, int y, int z, const std::string& text) {
        bytes.push_back(10);
        wire::WriteString(bytes, "");
        for (const auto& [name, value] : {std::pair{"x", x}, std::pair{"y", y}, std::pair{"z", z}}) {
            bytes.push_back(3);
            wire::WriteString(bytes, name);
            wire::WriteZigzag32(bytes, value);
        }
        bytes.push_back(8);
        wire::WriteString(bytes, "id");
        wire::WriteString(bytes, "Sign");
        bytes.push_back(8);
        wire::WriteString(bytes, "Text");
        wire::WriteString(bytes, text);
        bytes.push_back(0);
    }

    proto::LevelChunkPacket Column(int x, int z, const std::vector<uint8_t>& payload = {},
                                   unsigned count = 0) {
        proto::LevelChunkPacket packet;
        packet.x = x;
        packet.z = z;
        packet.subChunkCount = count;
        packet.payload = payload;
        return packet;
    }

    proto::SubChunkEntryEntry Entry(int yOffset, const std::vector<uint8_t>& payload, bool air = false) {
        proto::SubChunkEntryEntry entry;
        entry.dy = static_cast<int8_t>(yOffset);
        entry.result =
            air ? proto::SubChunkEntryEntryResult::SuccessAllAir : proto::SubChunkEntryEntryResult::Success;
        entry.payload = payload;
        return entry;
    }

    proto::SubchunkPacket Reply(int x, int y, int z, const std::vector<uint8_t>& payload) {
        proto::SubchunkPacket packet;
        packet.origin = {x, y, z};
        packet.entries.push_back(Entry(0, payload));
        return packet;
    }

    proto::UpdateBlockPacket BlockUpdate(int x, int y, int z, uint32_t id, uint32_t layer = 0) {
        proto::UpdateBlockPacket packet;
        packet.position = {x, y, z};
        packet.blockRuntimeId = id;
        packet.layer = layer;
        return packet;
    }

    proto::BlockEntityDataPacket SignUpdate(int x, int y, int z, const std::string& text) {
        proto::BlockEntityDataPacket packet;
        packet.position = {x, y, z};
        Sign(packet.nbt.bytes, x, y, z, text);
        return packet;
    }

    struct Rig {
        bedrock::GameSession session;
        int protocol;

        Rig(int protocol) : protocol(protocol) {
            ChunkPipelineTestAccess::PrepareQueue(session);
            session.BeginReplayMode("chunk-pipeline", 7, protocol);
        }

        template <class Packet>
        bool Send(const Packet& packet, bool queued = false, bool recordChecks = true) {
            const net::context::ScopedSettings codec({protocol, -1});
            std::vector<uint8_t> bytes;
            const bool encoded = net::EncodeChecked(packet, bytes);
            if (recordChecks)
                EXPECT_TRUE(encoded) << "chunk fixture encodes for the selected wire profile";
            if (!encoded)
                return false;
            if (queued) {
                session.InjectIncoming(Packet::kId, bytes);
                return true;
            }
            const auto result = ChunkPipelineTestAccess::Dispatch(session, Packet::kId, bytes);
            if (recordChecks)
                EXPECT_EQ(result, net::PacketDispatcher::Result::Handled)
                    << "real chunk packet dispatch accepts the fixture";
            return result == net::PacketDispatcher::Result::Handled;
        }

        void Blob(uint64_t hash, const std::vector<uint8_t>& payload) {
            proto::ClientCacheMissResponsePacket packet;
            packet.blobs.push_back({hash, payload});
            Send(packet);
        }

        uint16_t At(int x, int y, int z) {
            return session.NetLevel().GetBlock(x * 16, y * 16, z * 16);
        }

        bool Text(int x, int y, int z, const std::string& expected) {
            BlockEntity entity;
            return session.BlockEntities().Get(x, y, z, entity) && entity.front.text == expected;
        }

        void PendingSlot(int x, int requestY, int z, uint64_t hash) {
            auto packet = Reply(x, requestY, z, {});
            packet.cacheEnabled = true;
            packet.entries[0].blobId = hash;
            Send(packet);
        }

        void PendingColumn(int x, int z, uint64_t hash, unsigned count) {
            auto packet = Column(x, z, {}, count);
            packet.cacheEnabled = true;
            packet.blobs.push_back(hash);
            Send(packet);
        }
    };

    struct DecodeGate {
        std::mutex mutex;
        std::condition_variable cv;
        unsigned entered = 0;
        unsigned released = 0;
    };
    DecodeGate* decodeGate = nullptr;

    class ChunkPipelineTest : public testing::Test {
    protected:
        void SetUp() override {
            env::Set("PERLIN_NO_BLOB_CACHE", "1");
            palette.SetSequential(false);
            test::G().blockRegistry.LearnName(131, "minecraft:barrel");
        }
        void TearDown() override {
            palette.SetSequential(wasSequential);
        }

        uint16_t Local(int32_t id) const {
            return palette.InternRuntime(id);
        }

        const test::SavedEnvironment environment{"PERLIN_NO_BLOB_CACHE"};
        BlockPalette& palette = test::G().blockPalette;
        const bool wasSequential = palette.Sequential();
        const uint32_t airRuntimeId = static_cast<uint32_t>(BlockNetworkHash("minecraft:air", {}));
    };

    int32_t BlockingResolver(const PersistentBlockState&) {
        auto& gate = *decodeGate;
        std::unique_lock lock(gate.mutex);
        const unsigned entry = ++gate.entered;
        gate.cv.notify_all();
        gate.cv.wait(lock, [&] {
            return gate.released >= entry;
        });
        return 77331;
    }

    // Chunk work that stops the worker until the gate opens.
    std::vector<uint8_t> GatedSubchunk() {
        std::vector<uint8_t> bytes{9, 1, 0, 0, 10, 0, 8};
        wire::WriteString(bytes, "name");
        wire::WriteString(bytes, "minecraft:stone");
        bytes.push_back(0);
        return bytes;
    }

    TEST_F(ChunkPipelineTest, RequestsLeaveWithTheView) {
        Rig rig(kBedrockProtocol);
        const auto announce = [&](int x) {
            auto column = Column(x, 0);
            column.highestSubchunkCount = 3;
            rig.Send(column);
        };
        const auto look = [&](int x) {
            proto::NetworkChunkPublisherUpdatePacket view;
            view.coordinates = {x * 16, 64, 0};
            view.radius = 32;
            rig.Send(view);
            return rig.session.chunkPipeline.PendingSubChunkRequests();
        };
        announce(0);
        announce(3);
        EXPECT_EQ(look(0), 8);
        EXPECT_EQ(look(1), 8) << "a step inside the view keeps every request";
        EXPECT_EQ(look(6), 4) << "the requests of a column behind the view are gone";
        announce(2);
        EXPECT_EQ(look(6), 8);
        announce(0);
        EXPECT_EQ(look(6), 8) << "a column announced outside the view leaves at the next update";
        EXPECT_EQ(look(40), 0);
    }

    TEST_F(ChunkPipelineTest, AReplayThatJumpsBackKeepsItsWorld) {
        Rig rig(kBedrockProtocol);
        constexpr ChunkPos target{20, 0};
        auto& level = rig.session.NetLevel();
        level.EnsureChunk(target.x, target.z, true, false);
        const auto look = [&](int x) {
            proto::NetworkChunkPublisherUpdatePacket view;
            view.coordinates = {x * 16, 64, 0};
            view.radius = 32;
            rig.Send(view);
            std::shared_lock lock(level.mutex);
            return level.chunks.contains(target);
        };
        // The packets since the start of the recording run again, and the player was elsewhere then.
        rig.session.Observers().worldRetained = true;
        EXPECT_TRUE(look(0));
        rig.session.Observers().worldRetained = false;
        EXPECT_TRUE(look(20));
        EXPECT_FALSE(look(0));
    }

    TEST_F(ChunkPipelineTest, QueuedUpdatesOutliveTheirBatchesWithAndWithoutRecording) {
        Rig rig(kBedrockProtocol);
        ASSERT_TRUE(rig.Send(Column(0, 0)));
        const auto send = [&](int x, uint32_t runtimeId) {
            const auto body = net::Encode(BlockUpdate(x, 64, 3, runtimeId));
            PreparedBatch batch;
            BatchCodec::AppendPacket(batch.bytes, proto::UpdateBlockPacket::kId, body);
            MovementProtocolTestAccess::HandleBatch(rig.session, std::move(batch));
            return body;
        };
        send(2, 201);
        std::vector<uint8_t> recorded;
        rig.session.Observers().SetRecordTap([&](int source, uint32_t id, const auto& data) {
            EXPECT_EQ(source, recording::Incoming);
            EXPECT_EQ(id, proto::UpdateBlockPacket::kId);
            recorded = data;
        });
        const auto expected = send(3, 202);
        rig.session.Observers().SetRecordTap({});
        EXPECT_EQ(recorded, expected);

        ChunkPipelineTestAccess::StartWorker(rig.session, 2);
        rig.session.WaitChunkWorkIdle();
        EXPECT_EQ(rig.session.NetLevel().GetBlock(2, 64, 3), Local(201));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(3, 64, 3), Local(202));
    }

    TEST_F(ChunkPipelineTest, BlocksBesideThePlayerSettleBeforeTheTick) {
        Rig rig(2193);
        rig.session.Movement().SetPose(4, 66, 4, 0, 0);
        rig.Send(Column(0, 0));
        rig.Send(Column(12, 0));
        DecodeGate gate;
        decodeGate = &gate;
        SetPersistentResolver(&BlockingResolver);
        rig.Send(Reply(12, 0, 0, GatedSubchunk()), true);
        rig.Send(BlockUpdate(200, 64, 4, 201), true);
        ChunkPipelineTestAccess::StartWorker(rig.session, 2);
        {
            std::unique_lock lock(gate.mutex);
            EXPECT_TRUE(gate.cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return gate.entered >= 1;
            }));
        }
        EXPECT_EQ(ChunkPipelineTestAccess::SettleBlocksBesidePlayer(rig.session), 2);
        EXPECT_EQ(rig.session.NetLevel().GetBlock(200, 64, 4), 0) << "a far change does not hold the tick up";

        rig.Send(BlockUpdate(5, 64, 4, 202), true);
        proto::UpdateSubchunkBlocksPacket flood;
        flood.y = 64;
        flood.blocks.push_back({.position = {6, 64, 4}, .runtimeId = 203});
        rig.Send(flood, true);
        std::thread opener([&] {
            EXPECT_TRUE(ChunkPipelineTestAccess::WaitForReaderBarrier(rig.session));
            {
                std::lock_guard lock(gate.mutex);
                gate.released = ~0u;
            }
            gate.cv.notify_all();
        });
        EXPECT_EQ(ChunkPipelineTestAccess::SettleBlocksBesidePlayer(rig.session), 0);
        EXPECT_EQ(rig.session.NetLevel().GetBlock(5, 64, 4), Local(202));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(6, 64, 4), Local(203));
        opener.join();
        rig.session.WaitChunkWorkIdle();
        ChunkPipelineTestAccess::StopWorker(rig.session);
        InstallPersistentChunkResolver();
        decodeGate = nullptr;
    }

    TEST_F(ChunkPipelineTest, ResetDuringDecode) {
        Rig rig(2193);
        rig.Send(Column(0, 0));
        // A real persistent-palette resolver pauses parsing, before preparation
        // or publication. The second old packet is already in the same queue
        // before the worker swaps that queue into its private batch.
        std::vector<uint8_t> persistent{9, 1, 0xfc, 0, 10, 0, 8};
        wire::WriteString(persistent, "name");
        wire::WriteString(persistent, "minecraft:stone");
        persistent.push_back(0);
        DecodeGate gate;
        decodeGate = &gate;
        SetPersistentResolver(&BlockingResolver);
        rig.Send(Reply(0, -4, 0, persistent), true);
        rig.Send(Column(0, 0, Subchunk(-4, 91), 1), true);
        ChunkPipelineTestAccess::StartWorker(rig.session, 2);
        bool entered = false;
        {
            std::unique_lock lock(gate.mutex);
            entered = gate.cv.wait_for(lock, std::chrono::seconds(5), [&] {
                return gate.entered >= 1;
            });
        }
        EXPECT_TRUE(entered)
            << "the real queued decoder reaches the persistent-palette synchronization point";
        std::promise<void> readerFinished;
        auto read = readerFinished.get_future();
        std::thread reader([&] {
            proto::OpenSignPacket packet;
            packet.position = {0, -64, 0};
            packet.isFront = true;
            rig.Send(packet, true, false);
            readerFinished.set_value();
        });
        EXPECT_TRUE(ChunkPipelineTestAccess::WaitForReaderBarrier(rig.session))
            << "the real dependent reader waits for the captured chunk dispatch prefix";
        std::promise<void> resetFinished;
        auto finished = resetFinished.get_future();
        std::thread reset([&] {
            ChunkPipelineTestAccess::Reset(rig.session);
            rig.session.NetLevel().EnsureChunk(0, 0);
            rig.session.NetLevel().SetBlock(0, -64, 0, 5012);
            resetFinished.set_value();
        });
        EXPECT_EQ(finished.wait_for(std::chrono::seconds(2)), std::future_status::ready)
            << "world reset completes while the old decoder is still paused outside commit locks";
        EXPECT_EQ(read.wait_for(std::chrono::seconds(2)), std::future_status::ready)
            << "reset cancels the dependent reader without waiting for the paused decoder";
        {
            std::lock_guard lock(gate.mutex);
            gate.released = ~0u;
        }
        gate.cv.notify_all();
        reset.join();
        reader.join();
        rig.session.WaitChunkWorkIdle();
        ChunkPipelineTestAccess::StopWorker(rig.session);
        InstallPersistentChunkResolver();
        decodeGate = nullptr;
        EXPECT_EQ(rig.At(0, -4, 0), 5012)
            << "neither the in-progress old decode nor the next old local-batch packet repopulates the reset world";
        EXPECT_EQ(rig.session.BlockEntities().Size(), 0)
            << "discarded old chunk work publishes no block entities after reset";
        session::ServerForm stale;
        EXPECT_FALSE(rig.session.ServerUi().TakeServerForm(stale))
            << "a cancelled old sign reader does not recreate a reset form";
    }

    TEST_F(ChunkPipelineTest, ReadersWaitForTheEarlierPackets) {
        for (const bool stop : {false, true}) {
            Rig rig(2193);
            rig.Send(Column(0, 0));
            std::vector<uint8_t> first{9, 1, 0, 0, 10, 0, 8};
            wire::WriteString(first, "name");
            wire::WriteString(first, "minecraft:stone");
            first.push_back(0);
            auto later = first;
            Sign(first, 0, 0, 0, "prefix-text");
            Sign(later, 0, 0, 0, "later-text");
            DecodeGate gate;
            decodeGate = &gate;
            SetPersistentResolver(&BlockingResolver);
            rig.Send(Reply(0, 0, 0, first), true);
            ChunkPipelineTestAccess::StartWorker(rig.session, 1);
            {
                std::unique_lock lock(gate.mutex);
                EXPECT_TRUE(gate.cv.wait_for(lock, std::chrono::seconds(5), [&] {
                    return gate.entered >= 1;
                })) << "the prefix fixture pauses its first real chunk decode";
            }
            std::promise<void> readerFinished;
            auto read = readerFinished.get_future();
            std::thread::id handledThread;
            rig.session.On<proto::OpenSignPacket>([&](const auto&) {
                handledThread = std::this_thread::get_id();
            });
            std::thread reader([&] {
                proto::OpenSignPacket packet;
                packet.position = {0, 0, 0};
                packet.isFront = true;
                rig.Send(packet, true, false);
                readerFinished.set_value();
            });
            EXPECT_TRUE(ChunkPipelineTestAccess::WaitForReaderBarrier(rig.session))
                << "the reader captures its watermark before later queued work is added";
            const auto receiverThread = reader.get_id();
            std::thread stopper;
            if (stop) {
                stopper = std::thread([&] {
                    ChunkPipelineTestAccess::StopWorker(rig.session);
                });
                EXPECT_EQ(read.wait_for(std::chrono::seconds(2)), std::future_status::ready)
                    << "stopping chunk work cancels a waiting receiver even while the decoder is paused";
            } else {
                rig.Send(Reply(0, 0, 0, later), true);
                {
                    std::lock_guard lock(gate.mutex);
                    gate.released = 1;
                }
                gate.cv.notify_all();
                {
                    std::unique_lock lock(gate.mutex);
                    EXPECT_TRUE(gate.cv.wait_for(lock, std::chrono::seconds(5), [&] {
                        return gate.entered >= 2;
                    })) << "later queued work remains paused after the captured prefix completes";
                }
                EXPECT_EQ(read.wait_for(std::chrono::seconds(2)), std::future_status::ready)
                    << "a later queued decode does not extend an earlier reader's watermark wait";
            }
            {
                std::lock_guard lock(gate.mutex);
                gate.released = ~0u;
            }
            gate.cv.notify_all();
            reader.join();
            if (stopper.joinable())
                stopper.join();
            else {
                rig.session.WaitChunkWorkIdle();
                ChunkPipelineTestAccess::StopWorker(rig.session);
            }
            InstallPersistentChunkResolver();
            decodeGate = nullptr;
            session::ServerForm form;
            if (stop) {
                EXPECT_FALSE(rig.session.ServerUi().TakeServerForm(form))
                    << "stop cancellation cannot dispatch a stale reader after wakeup";
                EXPECT_EQ(handledThread, std::thread::id{});
            } else {
                EXPECT_TRUE(rig.session.ServerUi().TakeServerForm(form))
                    << "the dependent handler uses completed prefix state on its original receiver thread";
                EXPECT_THAT(form.json, testing::HasSubstr("prefix-text"));
                EXPECT_EQ(handledThread, receiverThread);
            }
        }
    }

    TEST_F(ChunkPipelineTest, WorkerNeverWaitsForItself) {
        Rig rig(2193);
        std::atomic<bool> entered{false}, returned{false};
        rig.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>&) {
            if (id != proto::ClientCacheBlobStatusPacket::kId || entered.exchange(true))
                return;
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(7);
            open.windowType = proto::WindowType::Container;
            open.coordinates = {0, 0, 0};
            rig.Send(open, true, false);
            returned = true;
        });
        auto packet = Column(0, 0, {}, 1);
        packet.cacheEnabled = true;
        packet.blobs.push_back(UINT64_C(0x43504c54fffffffe));
        rig.Send(packet, true);
        ChunkPipelineTestAccess::StartWorker(rig.session, 1);
        rig.session.WaitChunkWorkIdle();
        ChunkPipelineTestAccess::StopWorker(rig.session);
        rig.session.Observers().SetSentTap({});
        EXPECT_TRUE(entered)
            << "a worker-self world reader is cancelled observably without waiting or publishing partial UI";
        EXPECT_TRUE(returned);
        EXPECT_FALSE(ChunkPipelineTestAccess::InventoryOpen(rig.session));
    }
}

namespace perlin::test {
    class ChunkPipelineProtocols : public ChunkPipelineTest, public testing::WithParamInterface<int> {};
    INSTANTIATE_TEST_SUITE_P(Protocols, ChunkPipelineProtocols, testing::Values(944, 2193, kBedrockProtocol),
                             testing::PrintToStringParamName());

    TEST_F(ChunkPipelineTest, AirHasItsOwnHash) {
        EXPECT_EQ(palette.InternRuntime(BlockNetworkHash("minecraft:air", {})), 0)
            << "hashed palette fixtures use the air hash rather than runtime zero for empty liquid";
        EXPECT_NE(palette.InternRuntime(0), 0);
    }

    TEST_P(ChunkPipelineProtocols, PacketOrderSurvivesParallelPreparation) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));
        proto::SubchunkPacket ordered;
        ordered.origin = {0, -4, 0};
        ordered.entries = {Entry(0, Subchunk(-4, 101)), Entry(0, {}, true), Entry(1, Subchunk(-3, 102)),
                           Entry(1, {}, true)};
        rig.Send(ordered);
        EXPECT_EQ(rig.At(0, -4, 0), 0)
            << "success followed by all-air stays in packet order with parallel preparation";
        EXPECT_EQ(rig.At(0, -3, 0), 0);
        std::ranges::reverse(ordered.entries);
        rig.Send(ordered);
        EXPECT_EQ(rig.At(0, -4, 0), Local(101)) << "all-air followed by success also retains packet order";
        EXPECT_EQ(rig.At(0, -3, 0), Local(102));
    }

    TEST_P(ChunkPipelineProtocols, LateSlotBlobsKeepNewerBlocks) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;
        rig.PendingSlot(0, -4, 0, hash + 1);
        EXPECT_EQ(ChunkPipelineTestAccess::PendingBlobs(rig.session), 1)
            << "a missing slot blob retains its original receive ticket";
        auto newer = Subchunk(-4, 103);
        Sign(newer, 0, -64, 0, "newer-slot");
        rig.Send(Reply(0, -4, 0, newer));
        auto older = Subchunk(-4, 104);
        Sign(older, 0, -64, 0, "older-slot");
        rig.Blob(hash + 1, older);
        EXPECT_EQ(rig.At(0, -4, 0), Local(103))
            << "late slot blobs cannot overwrite newer blocks or block entities";
        EXPECT_TRUE(rig.Text(0, -64, 0, "newer-slot"));
        EXPECT_EQ(ChunkPipelineTestAccess::PendingBlobs(rig.session), 0)
            << "obsolete completed blob waits are removed";
    }

    TEST_P(ChunkPipelineProtocols, RedirectedPayloadsKeepNewerSections) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;
        auto newer = Subchunk(-4, 103);
        auto older = Subchunk(-4, 104);

        rig.PendingSlot(0, -4, 0, hash + 2);
        newer = Subchunk(-3, 105);
        Sign(newer, 0, -48, 0, "newer-target");
        rig.Send(Reply(0, -3, 0, newer));
        older = Subchunk(-3, 106);
        Sign(older, 0, -48, 0, "redirected-old");
        rig.Blob(hash + 2, older);
        EXPECT_EQ(rig.At(0, -3, 0), Local(105))
            << "delayed payload Y overrides cannot overwrite a newer destination section";
        EXPECT_TRUE(rig.Text(0, -48, 0, "newer-target"));
    }

    TEST_P(ChunkPipelineProtocols, ColumnBlobsFillUntouchedSections) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;
        auto newer = Subchunk(-4, 103);

        rig.PendingColumn(2, 0, hash + 3, 2);
        newer = Subchunk(-4, 107);
        Sign(newer, 32, -64, 0, "newer-in-column");
        // Request key differs deliberately: publication must stamp payload Y.
        rig.Send(Reply(2, -5, 0, newer));
        auto full = Subchunk(-4, 108);
        const auto upper = Subchunk(-3, 109);
        full.insert(full.end(), upper.begin(), upper.end());
        Sign(full, 32, -64, 0, "older-in-column");
        Sign(full, 32, -48, 0, "untouched-column");
        rig.Blob(hash + 3, full);
        EXPECT_EQ(rig.At(2, -4, 0), Local(107))
            << "old column blobs fill untouched sections while retaining redirected newer writes";
        EXPECT_EQ(rig.At(2, -3, 0), Local(109));
        EXPECT_TRUE(rig.Text(32, -64, 0, "newer-in-column"))
            << "cached column block entities are filtered by each section's receive revision";
        EXPECT_TRUE(rig.Text(32, -48, 0, "untouched-column"));
    }

    TEST_P(ChunkPipelineProtocols, LateColumnKeepsItsReplacement) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;

        rig.PendingColumn(3, 0, hash + 4, 1);
        rig.Send(Column(3, 0, Subchunk(-4, 110), 1));
        rig.Blob(hash + 4, Subchunk(-4, 111));
        EXPECT_EQ(rig.At(3, -4, 0), Local(110))
            << "a late cached column cannot erase a newer whole-column replacement";
    }

    TEST_P(ChunkPipelineProtocols, RecordingKeepsTheBlobsThatArrive) {
        const int protocol = GetParam();
        // A server that knows the client's cache only names the terrain, so a recording has to
        // store it for players who do not have it.
        TempDataDir folder;
        const auto store = [&](const char* name) {
            return std::make_shared<BlobCache>((folder.Path() / name).string(), BlobCache::WhenFull::Grow);
        };
        const auto recorded = store("recorded.bin");
        Rig live(protocol);
        live.PendingColumn(0, 0, 901, 1);
        live.Blob(901, Subchunk(-4, 113));
        live.session.StartRecordingBlobs(recorded).wait();
        live.PendingColumn(1, 0, 902, 1);
        live.Blob(902, Subchunk(-4, 114));
        live.session.StopRecordingBlobs();
        live.PendingColumn(2, 0, 903, 1);
        live.Blob(903, Subchunk(-4, 115));
        const auto used = ChunkPipelineTestAccess::UsedBlobs(live.session);
        EXPECT_EQ(used, (std::vector<uint64_t>{901, 902, 903}))
            << "a session knows which blobs its terrain came from";
        std::vector<uint8_t> blob;
        EXPECT_FALSE(recorded->Get(901, blob)) << "a recording stores the blobs that arrive while it runs";
        EXPECT_TRUE(recorded->Get(902, blob));
        EXPECT_EQ(blob, Subchunk(-4, 114));
        EXPECT_FALSE(recorded->Get(903, blob));
        const auto complete = store("complete.bin");
        recorded->CopyTo(*complete, used);
        EXPECT_TRUE(complete->Get(902, blob)) << "copying skips blobs the source does not have";
        EXPECT_FALSE(complete->Get(901, blob));

        Rig replay(protocol);
        replay.session.SetReplayBlobs(recorded);
        replay.PendingColumn(1, 0, 902, 1);
        EXPECT_EQ(ChunkPipelineTestAccess::PendingBlobs(replay.session), 0)
            << "a replay loads the terrain stored with it";
        EXPECT_EQ(replay.At(1, -4, 0), Local(114));
    }

    TEST_P(ChunkPipelineProtocols, ExpiredColumnWaitsSignalRecovery) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;

        rig.PendingColumn(4, 0, hash + 5, 2);
        rig.Send(Reply(4, -4, 0, Subchunk(-4, 112)));
        const auto pendingBefore = rig.session.chunkPipeline.PendingSubChunkRequests();
        const bool stalled = ChunkPipelineTestAccess::ExpireBlobs(rig.session);
        EXPECT_TRUE(stalled)
            << "expired whole-column cache waits signal recovery without inventing subchunk requests";
        EXPECT_EQ(rig.session.chunkPipeline.PendingSubChunkRequests(), pendingBefore);
        EXPECT_EQ(rig.At(4, -4, 0), Local(112));
    }

    TEST_P(ChunkPipelineProtocols, BiomesDecodeInNetworkOrder) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        ChunkCodec::CellIds biomeCells;
        for (size_t cell = 0; cell < biomeCells.size(); ++cell)
            biomeCells[cell] = static_cast<int32_t>((cell * 7) % 23);
        std::vector<uint8_t> biomeBytes;
        ChunkCodec::WriteStorage(biomeBytes, biomeCells);
        auto biomeColumn = Column(5, 0, biomeBytes);
        biomeColumn.highestSubchunkCount = 0;
        rig.Send(biomeColumn);
        EXPECT_EQ(rig.session.NetLevel().GetBiome(83, -57, 9), biomeCells[3 * 256 + 9 * 16 + 7])
            << "packed biome layers use the validated decoder with the same network axis order";
    }

    TEST_P(ChunkPipelineProtocols, InlineBiomesFollowTheBlocks) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        // A normal LevelChunk must retain the biome data following blocks.
        std::vector<uint8_t> inlineSnow = Subchunk(-4, 110);
        ChunkCodec::CellIds snowy;
        snowy.fill(12);
        ChunkCodec::WriteStorage(inlineSnow, snowy);
        inlineSnow.insert(inlineSnow.end(), 23, 0xff);
        inlineSnow.push_back(0); // border-block count
        rig.Send(Column(7, 0, inlineSnow, 1));
        EXPECT_EQ(rig.session.NetLevel().GetBiome(112, -64, 0), 12)
            << "inline biome palettes and repeated sections preserve snowy climates";
        EXPECT_EQ(rig.session.NetLevel().GetBiome(112, 64, 0), 12);
    }

    TEST_P(ChunkPipelineProtocols, EditsOverlayADelayedSection) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;

        rig.Send(Column(6, 0));
        rig.PendingSlot(6, -1, 0, hash + 6);
        rig.Send(BlockUpdate(96, 0, 0, 121));
        rig.Send(BlockUpdate(96, 0, 0, 122));
        rig.Send(BlockUpdate(96, 0, 0, 123, 1));
        rig.Send(BlockUpdate(96, 0, 0, airRuntimeId, 1));
        rig.Send(BlockUpdate(96, 0, 0, 124, 1));
        rig.Send(BlockUpdate(100, 0, 0, airRuntimeId, 1));
        proto::UpdateBlockSyncedPacket synced;
        synced.position = {97, 0, 0};
        synced.blockRuntimeId = 126;
        rig.Send(synced);
        proto::UpdateSubchunkBlocksPacket edits;
        edits.x = 6;
        proto::BlockUpdate cell;
        cell.position = {98, 0, 0};
        cell.runtimeId = 127;
        edits.extra.push_back(cell);
        cell.runtimeId = 128;
        edits.blocks.push_back(cell);
        rig.Send(edits);
        rig.Send(SignUpdate(96, 0, 0, "cell-current"));
        EXPECT_EQ(ChunkPipelineTestAccess::Changes(rig.session, 6, 0), (std::pair<size_t, size_t>{6, 1}))
            << "pending edits coalesce repeated cells while keeping block and liquid layers separate";
        auto deferred = Subchunk(0, 120);
        deferred[1] = 2;
        ChunkCodec::CellIds water;
        water.fill(125);
        ChunkCodec::WriteStorage(deferred, water);
        Sign(deferred, 96, 0, 0, "cell-old");
        Sign(deferred, 99, 0, 0, "neighbor-old");
        rig.Blob(hash + 6, deferred);
        EXPECT_EQ(rig.At(6, 0, 0), Local(122))
            << "all three authoritative block-update packets survive a delayed section base";
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(96, 0, 0), Local(124));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(97, 0, 0), Local(126));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(98, 0, 0), Local(128));
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(98, 0, 0), Local(127));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(99, 0, 0), Local(120))
            << "overlaying newer single-cell edits preserves untouched base blocks and waterlogging";
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(99, 0, 0), Local(125));
        EXPECT_EQ(rig.session.NetLevel().GetBlock(100, 0, 0), Local(120))
            << "an authoritative air edit clears exactly one cell of a delayed waterlogged base";
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(100, 0, 0), 0);
        EXPECT_TRUE(rig.Text(96, 0, 0, "cell-current"))
            << "a newer BE position suppresses only that old tail entry, preserving untouched entries";
        EXPECT_TRUE(rig.Text(99, 0, 0, "neighbor-old"));
        rig.session.chunkPipeline.PumpRequests(0);
        EXPECT_EQ(ChunkPipelineTestAccess::ChangeColumns(rig.session), 0);
    }

    TEST_P(ChunkPipelineProtocols, EditsOverlayADelayedColumn) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;
        auto deferred = Subchunk(0, 120);

        rig.PendingColumn(8, 0, hash + 7, 1);
        rig.Send(BlockUpdate(128, 0, 0, 141));
        rig.Send(BlockUpdate(128, 0, 0, 142, 1));
        rig.Send(SignUpdate(128, 0, 0, "column-cell-current"));
        deferred = Subchunk(0, 140);
        Sign(deferred, 128, 0, 0, "column-cell-old");
        rig.Blob(hash + 7, deferred);
        EXPECT_EQ(rig.At(8, 0, 0), Local(141))
            << "single-cell overlays also preserve an otherwise unloaded cached column base";
        EXPECT_EQ(rig.session.NetLevel().GetBlock(129, 0, 0), Local(140));
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(128, 0, 0), Local(142));
        EXPECT_TRUE(rig.Text(128, 0, 0, "column-cell-current"));
        rig.session.chunkPipeline.PumpRequests(0);
        EXPECT_EQ(ChunkPipelineTestAccess::ChangeColumns(rig.session), 0);
    }

    TEST_P(ChunkPipelineProtocols, EditsOlderThanTheBaseAreDropped) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        const uint64_t hash = UINT64_C(0x43504c5400000000) + static_cast<uint64_t>(protocol) * 16;
        auto deferred = Subchunk(0, 120);

        rig.Send(Column(9, 0));
        rig.PendingSlot(9, 0, 0, hash + 8);
        rig.Send(BlockUpdate(144, 0, 0, 151));
        rig.Send(SignUpdate(144, 0, 0, "before-new-base"));
        rig.PendingSlot(9, 0, 0, hash + 9);
        deferred = Subchunk(0, 152);
        Sign(deferred, 144, 0, 0, "new-base");
        rig.Blob(hash + 9, deferred);
        rig.Blob(hash + 8, Subchunk(0, 150));
        EXPECT_EQ(rig.At(9, 0, 0), Local(152))
            << "edits older than a newer base ticket are not replayed over that authoritative base";
        EXPECT_TRUE(rig.Text(144, 0, 0, "new-base"));
        rig.session.chunkPipeline.PumpRequests(0);
        EXPECT_EQ(ChunkPipelineTestAccess::ChangeColumns(rig.session), 0)
            << "completed blob contexts release their coalesced history instead of retaining it permanently";
    }

    TEST_P(ChunkPipelineProtocols, QueuedPacketsKeepTheirOrder) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Send(Column(0, 0));

        rig.Send(Column(7, 0));
        auto queuedBase = Subchunk(0, 130);
        Sign(queuedBase, 112, 0, 0, "queued-base");
        rig.Send(Reply(7, 0, 0, queuedBase), true);
        rig.Send(BlockUpdate(112, 0, 0, 131), true);
        rig.Send(BlockUpdate(112, 0, 0, 132, 1), true);
        rig.Send(SignUpdate(112, 0, 0, "queued-current"), true);
        ChunkPipelineTestAccess::StartWorker(rig.session, 4);
        proto::ContainerOpenPacket openContainer;
        openContainer.windowId = static_cast<proto::WindowID>(7);
        openContainer.windowType = proto::WindowType::Container;
        openContainer.coordinates = {112, 0, 0};
        rig.Send(openContainer, true);
        EXPECT_EQ(ChunkPipelineTestAccess::ChestSlotType(rig.session), proto::ContainerSlotType::Barrel)
            << "ContainerOpen selects its transaction slot type after earlier queued block updates";
        proto::OpenSignPacket openSign;
        openSign.position = {112, 0, 0};
        openSign.isFront = true;
        rig.Send(openSign, true);
        proto::LevelEventPacket cracking;
        cracking.event = proto::LevelEventPacketEvent::BlockStartBreak;
        cracking.position = {112, 0, 0};
        cracking.data = 1000;
        rig.Send(cracking, true);
        rig.session.WaitChunkWorkIdle();
        ChunkPipelineTestAccess::StopWorker(rig.session);
        EXPECT_EQ(rig.At(7, 0, 0), Local(131))
            << "the actual receive queue preserves direct section, block, liquid and BE packet order";
        EXPECT_EQ(rig.session.NetLevel().GetLiquid(112, 0, 0), Local(132));
        EXPECT_TRUE(rig.Text(112, 0, 0, "queued-current"));
        session::ServerForm form;
        EXPECT_TRUE(rig.session.ServerUi().TakeServerForm(form))
            << "OpenSign observes earlier queued block-entity data";
        EXPECT_THAT(form.json, testing::HasSubstr("queued-current"));
        const auto cracks = rig.session.BlockChanges().Cracks(rig.session.NetLevel());
        EXPECT_TRUE(std::ranges::any_of(cracks, [](const auto& crack) {
            return crack.x == 112 && crack.y == 0 && crack.z == 0;
        })) << "a crack event observes the preceding queued air-to-solid update";
        rig.session.NetLevel().SetBlock(112, 0, 0, Local(132));
        EXPECT_TRUE(rig.session.BlockChanges().Cracks(rig.session.NetLevel()).empty())
            << "a replacement block does not inherit cracks";
        cracking.event = proto::LevelEventPacketEvent::BlockBreakSpeed;
        rig.Send(cracking);
        EXPECT_TRUE(rig.session.BlockChanges().Cracks(rig.session.NetLevel()).empty())
            << "late break speed cannot restart a cancelled break";
        cracking.event = proto::LevelEventPacketEvent::BlockStartBreak;
        rig.Send(cracking);
        EXPECT_FALSE(rig.session.BlockChanges().Cracks(rig.session.NetLevel()).empty())
            << "a fresh break can target the replacement";
        rig.session.NetLevel().SetBlock(113, 0, 0, Local(131));
        rig.session.BlockChanges().ClearCrack(112, 0, 0);
        rig.session.BlockChanges().ClearCrack(113, 0, 0);
        rig.Send(cracking);
        cracking.position = {113, 0, 0};
        rig.Send(cracking);
        EXPECT_TRUE(rig.session.BlockChanges().Cracks(rig.session.NetLevel()).empty())
            << "no block that the player has just left cracks again when the server reports it";
    }
}
