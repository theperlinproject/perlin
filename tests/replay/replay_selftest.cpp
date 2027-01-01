#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/ReplayPose.hpp"
#include "client/systems/actor/LocalActor.hpp"

#include "../support/ReplaySnapshot.hpp"
#include "../client/TestEnvironment.hpp"
#include "../support/TempDirectory.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace perlin::replay;
using perlin::test::snapshotRecords;
namespace fs = std::filesystem;

class ReplayTest : public testing::Test {
protected:
    const perlin::test::TempDirectory temporary;
    const fs::path& base = temporary.Path();
    std::error_code ec;
};

TEST(Replay, StateCacheKeepsTheLastPackets) {
    StateCache cache;
    cache.OnToClient(11, std::vector<uint8_t>(4, 1));
    cache.OnToClient(2, std::vector<uint8_t>{0, 0, 0, 3});
    cache.OnToClient(5, std::vector<uint8_t>{1});
    const std::vector<uint8_t> positiveChunk = {2, 6, 0, 5}; // (1, 3)
    const std::vector<uint8_t> negativeChunk = {1, 5, 0, 9}; // (-1, -3)
    cache.OnToClient(58, {2, 6, 0, 1});
    cache.OnToClient(58, negativeChunk);
    cache.OnToClient(58, positiveChunk);
    cache.OnToClient(13, std::vector<uint8_t>{2, 5, 1, 1});
    cache.OnToClient(13, std::vector<uint8_t>{4, 6, 1, 1});
    cache.OnToClient(14, std::vector<uint8_t>{2});
    std::vector<Record> snap = snapshotRecords(cache);
    EXPECT_EQ(snap.size(), 5);
    std::vector<std::vector<uint8_t>> snapshotChunks;
    size_t entityCount = 0;
    for (const Record& r : snap) {
        if (r.id == 58)
            snapshotChunks.push_back(r.body);
        entityCount += r.id == 13;
        EXPECT_NE(r.id, 5);
    }
    EXPECT_EQ(snapshotChunks, (std::vector{negativeChunk, positiveChunk}));
    EXPECT_EQ(entityCount, 1);
}

TEST(Replay, StateCacheKeepsTheLastSkinOfEveryPlayer) {
    const auto skin = [](uint8_t player, uint8_t look) {
        std::vector<uint8_t> body(17, player);
        body.back() = look;
        return body;
    };
    StateCache cache;
    cache.OnToClient(2, {0, 0, 0, 3});
    cache.OnToClient(63, {1});
    cache.OnToClient(93, skin(1, 10));
    cache.OnToClient(93, skin(2, 20));
    cache.OnToClient(93, skin(1, 11));
    std::vector<std::vector<uint8_t>> kept;
    for (const Record& r : snapshotRecords(cache))
        if (r.id == 63 || r.id == 93)
            kept.push_back(r.body);
    EXPECT_EQ(kept, (std::vector{std::vector<uint8_t>{1}, skin(2, 20), skin(1, 11)}));
}

TEST(Replay, StateCacheFollowsTheDimension) {
    const std::vector<uint8_t> positiveChunk = {2, 6, 0, 5}; // (1, 3)
    StateCache dimensions;
    const std::vector<uint8_t> otherDimension = {2, 6, 2, 5};
    dimensions.OnToClient(2, {0, 0, 0, 3});
    dimensions.OnToClient(58, positiveChunk);
    dimensions.OnToClient(58, otherDimension);
    const auto snapshot = snapshotRecords(dimensions);
    ASSERT_EQ(snapshot.size(), 3);
    EXPECT_EQ(snapshot[1].body, positiveChunk);
    EXPECT_EQ(snapshot[2].body, otherDimension);
}

TEST(Replay, StateCacheStartsAgainAfterATransfer) {
    constexpr uint32_t startGame = 11, playerList = 63, itemRegistry = 162, voxelShapes = 337;
    StateCache cache;
    const auto join = [&](uint8_t server) {
        // Some servers describe shapes and players before they start the game.
        cache.OnToClient(2, {0, 0, 0, 0});
        cache.OnToClient(voxelShapes, {server});
        cache.OnToClient(playerList, {server});
        cache.OnToClient(startGame, {server});
        cache.OnToClient(itemRegistry, {server});
        cache.OnToClient(2, {0, 0, 0, 3});
        cache.OnToClient(58, {2, 6, 0, server});
        cache.OnToClient(13, {static_cast<uint8_t>(server * 2), server, 0});
        cache.OnToServer(31, {server});
    };
    join(1);
    cache.OnToClient(perlin::recording::kTransferRecord, {});
    EXPECT_TRUE(snapshotRecords(cache).empty());
    EXPECT_EQ(cache.Bytes(), 0u);
    join(2);
    const auto records = snapshotRecords(cache);
    for (const uint32_t id : {startGame, playerList, itemRegistry, voxelShapes, 58u, 13u, 31u})
        EXPECT_EQ(std::ranges::count(records, id, &Record::id), 1) << "packet " << id;
    for (const Record& record : records)
        if (record.id == startGame || record.id == playerList || record.id == itemRegistry ||
            record.id == voxelShapes || record.id == 31)
            EXPECT_EQ(record.body, std::vector<uint8_t>{2}) << "packet " << record.id;
}

TEST(Replay, StateCacheKeepsTheHeldItem) {
    const std::vector<uint8_t> positiveChunk = {2, 6, 0, 5}; // (1, 3)
    StateCache equipment;
    const std::vector<uint8_t> selected = {7, 1}, forced = {0, 1};
    equipment.OnToClient(2, {0, 0, 0, 3});
    equipment.OnToClient(58, positiveChunk);
    equipment.OnToServer(144, {9});
    equipment.OnToServer(31, {7, 0});
    equipment.OnToServer(31, selected);
    equipment.OnToClient(61, {4});
    auto snapshot = snapshotRecords(equipment);
    EXPECT_EQ(std::ranges::count(snapshot, 31u, &Record::id), 1);
    EXPECT_EQ(snapshot.back().body, selected);
    equipment.OnToClient(48, forced);
    snapshot = snapshotRecords(equipment);
    EXPECT_EQ(snapshot.back().id, 48);
    EXPECT_EQ(snapshot.back().body, forced); // the server's choice came later
}

TEST(Replay, StateCacheForgetsTheUpdatesOfAnActorThatLeft) {
    constexpr uint32_t metadata = 39, effect = 28;
    StateCache cache;
    cache.OnToClient(2, {0, 0, 0, 3});
    for (const uint8_t actor : {1, 2, 3}) {
        cache.OnToClient(13, {static_cast<uint8_t>(actor * 2), actor, 0});
        cache.OnToClient(metadata, {actor, 9});
        cache.OnToClient(effect, {actor, 1, 0});
        cache.OnToClient(effect, {actor, 1, 250}); // its key lies between those of the next actors
    }
    cache.OnToClient(14, {4});
    std::vector<uint8_t> updates;
    for (const Record& r : snapshotRecords(cache)) {
        EXPECT_FALSE(r.id == 13 && r.body[1] == 2);
        if (r.id == metadata || r.id == effect)
            updates.push_back(r.body[0]);
    }
    EXPECT_EQ(updates, (std::vector<uint8_t>{1, 1, 1, 3, 3, 3}));
}

TEST(Replay, StateCacheFollowsTheScoreboard) {
    constexpr uint32_t removeObjective = 106, display = 107, score = 108, boss = 74;
    const std::vector<uint8_t> shown = {1, 's', 1, 'a', 0}, other = {1, 's', 1, 'b', 0};
    StateCache cache;
    cache.OnToClient(display, shown);
    cache.OnToClient(score, {1});
    cache.OnToClient(2, {0, 0, 0, 3});
    cache.OnToClient(score, {2});
    cache.OnToClient(boss, {9});
    const auto state = [&] {
        std::vector<std::vector<uint8_t>> out;
        for (const Record& r : snapshotRecords(cache))
            if (r.id == display || r.id == score || r.id == removeObjective || r.id == boss)
                out.push_back(r.body);
        return out;
    };
    using Bodies = std::vector<std::vector<uint8_t>>;
    EXPECT_EQ(state(), (Bodies{shown, {1}, {2}, {9}}));
    cache.OnToClient(display, other);
    cache.OnToClient(removeObjective, {1, 'a'});
    EXPECT_EQ(state(), (Bodies{shown, {1}, {2}, {9}, other, {1, 'a'}})) << "the other one is still there";
    cache.OnToClient(removeObjective, {1, 'b'});
    EXPECT_EQ(state(), (Bodies{{9}})) << "an empty scoreboard has no past";
    cache.OnToClient(display, shown);
    EXPECT_EQ(state(), (Bodies{{9}, shown}));
}

TEST(Replay, StateCacheForgetsAnActorOfTheJoinThatLeft) {
    StateCache cache;
    cache.OnToClient(13, {2, 1, 0});
    cache.OnToClient(13, {4, 2, 0});
    cache.OnToClient(2, {0, 0, 0, 3});
    cache.OnToClient(14, {2});
    std::vector<std::vector<uint8_t>> actors;
    for (const Record& r : snapshotRecords(cache))
        if (r.id == 13)
            actors.push_back(r.body);
    EXPECT_EQ(actors, (std::vector<std::vector<uint8_t>>{{4, 2, 0}}));
}

TEST(Replay, StateCacheKeepsLocalActors) {
    const std::vector<uint8_t> positiveChunk = {2, 6, 0, 5}; // (1, 3)
    using namespace perlin::entity;
    StateCache actors;
    actors.OnToClient(11, {1, 2, 3, 4});
    actors.OnToClient(58, positiveChunk);
    LocalActor a;
    a.type = "test:actor";
    a.variables["pose"] = 0.5f;
    actors.OnToClient(kLocalActorRecord, EncodeLocalActor(kLocalActorIdBase, false, a));
    a.x = 123;
    a.variant = 2;
    const auto updated = EncodeLocalActor(kLocalActorIdBase, false, a);
    actors.OnToClient(kLocalActorRecord, updated);
    auto state = snapshotRecords(actors);
    ASSERT_FALSE(state.empty());
    EXPECT_EQ(state.back().id, kLocalActorRecord);
    EXPECT_EQ(state.back().body, updated);
    actors.OnToClient(kLocalActorRecord, EncodeLocalActor(kLocalActorIdBase, true));
    state = snapshotRecords(actors);
    EXPECT_TRUE(std::none_of(state.begin(), state.end(), [](const Record& r) {
        return r.id == kLocalActorRecord;
    }));
}

TEST_F(ReplayTest, RecordsAndPlaysBack) {
    StateCache cache;
    cache.OnToClient(11, std::vector<uint8_t>(4, 1));
    cache.OnToClient(2, std::vector<uint8_t>{0, 0, 0, 3});
    cache.OnToClient(5, std::vector<uint8_t>{1});
    const std::vector<uint8_t> positiveChunk = {2, 6, 0, 5}; // (1, 3)
    const std::vector<uint8_t> negativeChunk = {1, 5, 0, 9}; // (-1, -3)
    cache.OnToClient(58, {2, 6, 0, 1});
    cache.OnToClient(58, negativeChunk);
    cache.OnToClient(58, positiveChunk);
    cache.OnToClient(13, std::vector<uint8_t>{2, 5, 1, 1});
    cache.OnToClient(13, std::vector<uint8_t>{4, 6, 1, 1});
    cache.OnToClient(14, std::vector<uint8_t>{2});
    Metadata meta;
    meta.name = "selftest";
    meta.server = "127.0.0.1:19132";
    meta.startPose = {1, 2, 3, 4, 5, true};
    Recorder rec;
    std::string error;
    EXPECT_TRUE(rec.Start((base / "work").string(), meta,
                          [&](const SnapshotSink& sink) {
                              cache.Snapshot(sink);
                          },
                          error, 100, 0));
    for (int i = 0; i < 10; i++) {
        rec.Push(Dir::ToClient, 9, std::vector<uint8_t>(3, static_cast<uint8_t>(i)));
        std::vector<uint8_t> input(32, 0);
        const float f[5] = {10, 20, static_cast<float>(30 + i), 40, 50};
        std::memcpy(input.data(), f, sizeof f);
        rec.Push(Dir::ToServer, 144, input);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    const std::string file = (base / "t.perlinreplay").string();
    EXPECT_TRUE(rec.Stop(file, {}, error));

    ReplayController c;
    EXPECT_TRUE(c.Open(file, error));
    EXPECT_EQ(c.Meta().name, "selftest");
    EXPECT_TRUE(c.RecordedPose().known);
    EXPECT_NEAR(c.RecordedPose().y, (meta.startPose.y + perlin::kPlayerEyeHeight), 0.001f);
    EXPECT_EQ(c.Meta().server, "127.0.0.1:19132");
    EXPECT_GE(c.DurationMs(), 300);
    bool anySnapshotChunk = false;
    for (const ChunkInfo& ci : c.Meta().chunks)
        anySnapshotChunk |= ci.snapshot;
    EXPECT_TRUE(anySnapshotChunk);

    int injected = 0, chat = 0;
    double clockMs = 0;
    c.Advance(
        1e9,
        [&](const Record& r) {
            injected++;
            chat += r.id == 9;
            EXPECT_GE(clockMs, r.timeMs);
        },
        0,
        [&](double at) {
            EXPECT_GE(at, clockMs);
            clockMs = at;
        });
    EXPECT_EQ(clockMs, c.DurationMs());
    EXPECT_EQ(chat, 10);
    EXPECT_EQ(injected, 5 + 10);
    EXPECT_TRUE(c.RecordedPose().known);
    EXPECT_EQ(c.RecordedPose().x, 39.0f);
    EXPECT_EQ(c.RecordedPose().yaw, 20.0f);
    EXPECT_TRUE(c.AtEnd());

    c.Seek(c.DurationMs() - 20);
    EXPECT_TRUE(c.NeedsRestart());
    int afterSeek = 0;
    std::vector<std::vector<uint8_t>> seekChunks;
    c.Advance(
        0,
        [&](const Record& r) {
            afterSeek++;
            if (r.id == 58)
                seekChunks.push_back(r.body);
        },
        0);
    EXPECT_EQ(seekChunks, (std::vector{negativeChunk, positiveChunk}));
    EXPECT_LT(afterSeek, injected + 20);

    c.AddPlaybackMarker("hello", 100);
    EXPECT_TRUE(c.SaveMarkers(error));
    ReplayController again;
    EXPECT_TRUE(again.Open(file, error));
    ASSERT_EQ(again.Markers().size(), 1);
    EXPECT_EQ(again.Markers()[0].name, "hello");

    Metadata quick;
    EXPECT_TRUE(Reader::ReadMetadata(file, quick, nullptr, error));
    EXPECT_EQ(quick.chunks.size(), c.Meta().chunks.size());

    {
        // Terrain collected while recording belongs to the replay, and a recording without any has none.
        const fs::path work = base / "blob_work";
        fs::create_directories(work, ec);
        const std::string packed = (base / "blobs.perlinreplay").string(), out = (base / "out.bin").string();
        EXPECT_TRUE(PackArchive(work.string(), Metadata{}, {}, packed, error));
        Reader without;
        EXPECT_TRUE(without.Open(packed, error));
        EXPECT_FALSE(without.ExtractFile(kBlobFile, out));
        std::ofstream(work / kBlobFile, std::ios::binary) << "terrain";
        EXPECT_TRUE(PackArchive(work.string(), Metadata{}, {}, packed, error));
        Reader with;
        EXPECT_TRUE(with.Open(packed, error));
        EXPECT_TRUE(with.ExtractFile(kBlobFile, out));
        std::string text;
        std::ifstream(out, std::ios::binary) >> text;
        EXPECT_EQ(text, "terrain");
    }
    {
        const size_t chunkCount = c.Meta().chunks.size();
        c.Close();
        again.Close();
        const fs::path fake = base / "pack.zip";
        {
            std::ofstream f(fake, std::ios::binary);
            f << "PK-fake-pack-bytes";
        }
        std::vector<ArchiveAdd> adds;
        ArchiveAdd a;
        a.name = "packs/pack.zip";
        a.diskPath = fake.string();
        adds.push_back(a);
        ArchiveAdd idx;
        idx.name = "packs.json";
        idx.content = R"([{"file":"packs/pack.zip","uuid":"u-1","key":"k-1"}])";
        adds.push_back(idx);
        EXPECT_TRUE(AddArchiveFiles(file, adds, error));
        ReplayController withPacks;
        EXPECT_TRUE(withPacks.Open(file, error));
        const auto sp = withPacks.StoredPacks();
        EXPECT_EQ(sp.size(), 1);
        if (sp.size() == 1) {
            EXPECT_EQ(sp[0].uuid, "u-1");
            EXPECT_EQ(sp[0].key, "k-1");
            EXPECT_EQ(withPacks.ReadArchiveFile(sp[0].file), "PK-fake-pack-bytes");
        }
        EXPECT_EQ(withPacks.Meta().chunks.size(), chunkCount);
        withPacks.Close();

        // Removing the pack index must leave the separate pack payload intact.
        EXPECT_TRUE(UpdateArchiveFile(file, "packs.json", "", error));
        ReplayController withoutPacks;
        EXPECT_TRUE(withoutPacks.Open(file, error));
        EXPECT_TRUE(withoutPacks.StoredPacks().empty());
        EXPECT_EQ(withoutPacks.ReadArchiveFile("packs/pack.zip"), "PK-fake-pack-bytes");
        withoutPacks.Close();
        EXPECT_TRUE(AddArchiveFiles(file, {{"packs/pack.zip", "", "replacement"}}, error));
        Reader replaced;
        EXPECT_TRUE(replaced.Open(file, error));
        EXPECT_EQ(replaced.ReadFile("packs/pack.zip"), "replacement");
    }
}

TEST_F(ReplayTest, SnapshotsLargerThanTheBufferStayWhole) {
    constexpr uint32_t chunkId = 58;
    constexpr size_t bodySize = 3u << 20;
    Recorder recorder;
    std::string error;
    ASSERT_TRUE(recorder.Start((base / "work").string(), Metadata{},
                               [](const SnapshotSink& sink) {
                                   for (const uint8_t fill : {1, 2, 3}) {
                                       sink(chunkId, std::vector<uint8_t>(bodySize, fill));
                                   }
                               },
                               error));
    const std::string file = (base / "large.perlinreplay").string();
    ASSERT_TRUE(recorder.Stop(file, {}, error));

    Reader reader;
    ASSERT_TRUE(reader.Open(file, error));
    ASSERT_EQ(reader.Meta().chunks.size(), 1);
    EXPECT_EQ(reader.Meta().chunks[0].records, 3);
    ArchiveFile chunk;
    ASSERT_TRUE(reader.LoadChunk(0, chunk, error));
    std::vector<uint8_t> fills;
    for (size_t at = 0; at < chunk.size;) {
        RecordView record;
        at += DecodeRecord(chunk.data.get() + at, chunk.size - at, record);
        EXPECT_EQ(record.id, chunkId);
        EXPECT_EQ(record.body.size(), bodySize);
        fills.push_back(record.body.back());
    }
    EXPECT_EQ(fills, (std::vector<uint8_t>{1, 2, 3}));
}

TEST(Replay, RecordingsAreSavedWhileTheNextOneRuns) {
    const perlin::test::TempDataDir data;
    ReplayController controller;
    std::string error, path;
    const fs::path work = fs::path(ReplayDirectory()) / ".recording";
    fs::create_directories(work / "crashed_0");
    std::ofstream(work / "crashed_0" / "pending.json") << "{}";
    std::ofstream(work / "pack.zip") << "pack";

    ReplayController::LiveInfo info;
    info.packs = {{(work / "pack.zip").string(), "pack.zip", "id", "key"},
                  {(work / "gone.zip").string(), "gone.zip", "id", "key"}};
    ASSERT_TRUE(controller.StartRecording(info, "test", error)) << error;
    const std::string first = controller.RecordingBlobPath();
    std::ofstream(first) << "terrain";
    ASSERT_TRUE(controller.StopRecording(error)) << error;
    ASSERT_TRUE(controller.StartRecording({}, "test", error)) << "the next one starts at once: " << error;
    EXPECT_NE(controller.RecordingBlobPath(), first);
    controller.WaitForSaves();

    const auto saved = controller.TakeSaved();
    ASSERT_EQ(saved.size(), 1u);
    EXPECT_EQ(saved[0].error, "");
    EXPECT_TRUE(controller.TakeSaved().empty()) << "each one is told once";
    EXPECT_FALSE(fs::exists(fs::path(first).parent_path())) << "its work files are gone";
    ReplayController player;
    ASSERT_TRUE(player.Open(saved[0].path, error)) << error;
    EXPECT_EQ(player.ReadArchiveFile(kBlobFile), "terrain");
    ASSERT_EQ(player.StoredPacks().size(), 1u) << "a pack that is gone does not cost the others";
    EXPECT_EQ(player.ReadArchiveFile(player.StoredPacks()[0].file), "pack");

    EXPECT_FALSE(ReplayController::RecoverInterrupted(path)) << "nothing was recorded there";
    EXPECT_FALSE(fs::exists(work / "crashed_0"));
    EXPECT_TRUE(controller.Recording());
    ASSERT_TRUE(controller.StopRecording(error)) << error;
    controller.WaitForSaves();
    const auto second = controller.TakeSaved();
    ASSERT_EQ(second.size(), 1u);
    EXPECT_EQ(second[0].error, "") << "recovery leaves a running recording alone";
    EXPECT_NE(second[0].path, saved[0].path);
}
