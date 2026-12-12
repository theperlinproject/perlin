#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/ReplayPose.hpp"
#include "client/systems/model/LocalActor.hpp"

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

using namespace perlin::replay;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::cout << "FAIL line " << __LINE__ << ": " #cond << std::endl;                                \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

int main(int argc, char** argv) {
    const fs::path base = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "perlin_replay_selftest";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);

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
    std::vector<Record> snap = cache.Snapshot();
    CHECK(snap.size() == 5);
    std::vector<std::vector<uint8_t>> snapshotChunks;
    size_t entityCount = 0;
    for (const Record& r : snap) {
        if (r.id == 58)
            snapshotChunks.push_back(r.body);
        entityCount += r.id == 13;
        CHECK(r.id != 5);
    }
    CHECK((snapshotChunks == std::vector{negativeChunk, positiveChunk}));
    CHECK(entityCount == 1);

    {
        StateCache dimensions;
        const std::vector<uint8_t> otherDimension = {2, 6, 2, 5};
        dimensions.OnToClient(2, {0, 0, 0, 3});
        dimensions.OnToClient(58, positiveChunk);
        dimensions.OnToClient(58, otherDimension);
        const auto snapshot = dimensions.Snapshot();
        CHECK(snapshot.size() == 3 && snapshot[1].body == positiveChunk &&
              snapshot[2].body == otherDimension);
    }

    {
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
        auto state = actors.Snapshot();
        CHECK(state.back().id == kLocalActorRecord && state.back().body == updated);
        actors.OnToClient(kLocalActorRecord, EncodeLocalActor(kLocalActorIdBase, true));
        state = actors.Snapshot();
        CHECK(std::none_of(state.begin(), state.end(), [](const Record& r) {
            return r.id == kLocalActorRecord;
        }));
    }
    Metadata meta;
    meta.name = "selftest";
    meta.server = "127.0.0.1:19132";
    meta.startPose = {1, 2, 3, 4, 5, true};
    Recorder rec;
    std::string error;
    CHECK(rec.Start((base / "work").string(), meta, snap, error,
                    [&] {
                        return cache.Snapshot();
                    },
                    100, 0));
    for (int i = 0; i < 10; i++) {
        rec.Push(Dir::ToClient, 9, std::vector<uint8_t>(3, static_cast<uint8_t>(i)));
        std::vector<uint8_t> input(32, 0);
        const float f[5] = {10, 20, static_cast<float>(30 + i), 40, 50};
        std::memcpy(input.data(), f, sizeof f);
        rec.Push(Dir::ToServer, 144, input);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    const std::string file = (base / "t.perlinreplay").string();
    CHECK(rec.Stop(file, {}, error));

    ReplayController c;
    CHECK(c.Open(file, error));
    CHECK(c.Meta().name == "selftest");
    CHECK(c.RecordedPose().known &&
          std::abs(c.RecordedPose().y - (meta.startPose.y + perlin::kPlayerEyeHeight)) < 0.001f);
    CHECK(c.Meta().server == "127.0.0.1:19132");
    CHECK(c.DurationMs() >= 300);
    bool anySnapshotChunk = false;
    for (const ChunkInfo& ci : c.Meta().chunks)
        anySnapshotChunk |= ci.snapshot;
    CHECK(anySnapshotChunk);

    int injected = 0, chat = 0;
    double clockMs = 0;
    c.Advance(
        1e9,
        [&](const Record& r) {
            injected++;
            chat += r.id == 9;
            CHECK(clockMs >= r.timeMs);
        },
        0,
        [&](double at) {
            CHECK(at >= clockMs);
            clockMs = at;
        });
    CHECK(clockMs == c.DurationMs());
    CHECK(chat == 10);
    CHECK(injected == 5 + 10);
    CHECK(c.RecordedPose().known && c.RecordedPose().x == 39.0f && c.RecordedPose().yaw == 20.0f);
    CHECK(c.AtEnd());

    c.Seek(c.DurationMs() - 20);
    CHECK(c.NeedsRestart());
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
    CHECK((seekChunks == std::vector{negativeChunk, positiveChunk}));
    CHECK(afterSeek < injected + 20);

    c.AddPlaybackMarker("hello", 100);
    CHECK(c.SaveMarkers(error));
    ReplayController again;
    CHECK(again.Open(file, error));
    CHECK(again.Markers().size() == 1 && again.Markers()[0].name == "hello");

    Metadata quick;
    CHECK(Reader::ReadMetadata(file, quick, nullptr, error));
    CHECK(quick.chunks.size() == c.Meta().chunks.size());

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
        CHECK(AddArchiveFiles(file, adds, error));
        ReplayController withPacks;
        CHECK(withPacks.Open(file, error));
        const auto sp = withPacks.StoredPacks();
        CHECK(sp.size() == 1);
        if (sp.size() == 1) {
            CHECK(sp[0].uuid == "u-1" && sp[0].key == "k-1");
            CHECK(withPacks.ReadArchiveFile(sp[0].file) == "PK-fake-pack-bytes");
        }
        CHECK(withPacks.Meta().chunks.size() == chunkCount);
        withPacks.Close();
    }

    fs::remove_all(base, ec);
    if (failures == 0)
        std::cout << "replay_selftest ok" << std::endl;
    return failures == 0 ? 0 : 1;
}
