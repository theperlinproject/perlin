#include "client/systems/multiplayer/PackDownloader.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "network/http/Http.hpp"

#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <thread>

// This test exercises the actual downloader without network or pack mounting.
namespace perlin::http {
    static Response cdnReply;
    Response Request(const std::string&, uint16_t, bool, const std::string&, const std::string&,
                     const std::string&, const std::string&, const std::map<std::string, std::string>&, int) {
        return cdnReply;
    }
}
namespace perlin {
    ServerPacks& ServerPacks::Instance() {
        static ServerPacks instance;
        return instance;
    }
    void ServerPacks::Replace(const std::vector<PackRef>&) {}
}

using namespace perlin;
using namespace std::chrono_literals;

TEST(PackDownloadRetry, AsksForASortedSet) {
    PackDownloader packs;
    packs.SetDirectory("perlin-pack-order");
    proto::TexturePackInfosEntry first, second;
    first.uuid.bytes[7] = 1;
    second.uuid.bytes[7] = 2;
    first.version = second.version = "1.0.0";
    EXPECT_EQ(packs.Plan({second, first, second}),
              (std::vector<std::string>{PackDownloader::UuidString(first.uuid) + "_1.0.0",
                                        PackDownloader::UuidString(second.uuid) + "_1.0.0"}));
}

TEST(PackDownloadRetry, AsksTheServerWhenTheCdnSendsNoArchive) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("perlin-pack-cdn-" + std::to_string(std::random_device{}()));
    proto::TexturePackInfosEntry offer;
    offer.uuid.bytes[0] = 3;
    offer.version = "1.0.0";
    offer.cdnUrl = "https://cdn.example.com/pack";
    // An archive without entries.
    const std::string archive = std::string("PK\x05\x06", 4) + std::string(18, '\0');
    for (const auto& [body, asked] : std::map<std::string, size_t>{{"<html>busy</html>", 1}, {archive, 0}}) {
        PackDownloader packs;
        packs.SetDirectory(dir.string());
        http::cdnReply = {};
        http::cdnReply.status = 200;
        http::cdnReply.body = body;
        EXPECT_TRUE(packs.Plan({offer}).empty()) << "the connection goes on while the web answers";
        EXPECT_TRUE(packs.WebPending());
        EXPECT_FALSE(packs.AllReceived());
        PackDownloader::WebProgress web;
        for (int wait = 0; wait < 5000 && packs.WebPending(); ++wait) {
            web = packs.PollWeb();
            std::this_thread::sleep_for(1ms);
        }
        EXPECT_TRUE(web.finished);
        EXPECT_EQ(web.request.size(), asked);
        EXPECT_EQ(packs.AllReceived(), asked == 0) << "a pack that the web does not have comes later";
        EXPECT_EQ(packs.Files().size(), 1 - asked);
        EXPECT_FALSE(packs.PollWeb().finished) << "only told once";
    }
    http::cdnReply = {};
    std::filesystem::remove_all(dir);
}

TEST(PackDownloadRetry, DownloadsInAnyOrderAndRetries) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("perlin-pack-retry-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    PackDownloader packs;
    packs.SetDirectory(dir.string());
    proto::TexturePackInfosEntry offer;
    offer.uuid.bytes[0] = 1;
    offer.version = "1.0.0";
    offer.size = 6;
    const std::string id = PackDownloader::UuidString(offer.uuid);
    const auto info =
        proto::ResourcePackDataInfoPacket{.packId = id, .maxChunkSize = 2, .chunkCount = 3, .size = 6};
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    auto result = packs.OnDataInfo(info);
    EXPECT_EQ(result.step, PackDownloader::Step::RequestChunk);
    // Like the game, every chunk is requested at once (up to 100).
    EXPECT_EQ(result.chunks, (std::vector<uint32_t>{0, 1, 2}));
    const auto now = PackDownloader::Clock::now();
    EXPECT_EQ(packs.Tick(now + 1s).step, PackDownloader::Step::Ignore);
    // No responses whatsoever: retry the first missing chunk, not only gaps.
    result = packs.Tick(now + 6s);
    EXPECT_EQ(result.step, PackDownloader::Step::RequestChunk);
    EXPECT_EQ(result.chunks, std::vector<uint32_t>{0});
    EXPECT_EQ(packs.Tick(now + 7s).step, PackDownloader::Step::Ignore);
    // Out-of-order responses and duplicates are retained only once.
    result = packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {'c', 'd'}});
    EXPECT_EQ(result.step, PackDownloader::Step::Ignore);
    packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {'c', 'd'}});
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = {'a', 'b'}});
    EXPECT_EQ(result.step, PackDownloader::Step::Ignore);
    EXPECT_TRUE(result.chunks.empty());
    EXPECT_EQ(packs.GetProgress().bytes, 4);
    result = packs.OnChunk({.packId = id, .chunkIndex = 2, .payload = {'e', 'f'}});
    EXPECT_EQ(result.step, PackDownloader::Step::PackDone);
    EXPECT_TRUE(packs.AllReceived());
    EXPECT_EQ(packs.GetProgress().bytes, 6);
    EXPECT_EQ(packs.GetProgress().done, 1);
    std::ifstream in(dir / (id + "_1.0.0.zip"), std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    EXPECT_EQ(data, "abcdef");
    in.close();
    packs.Reset();
    std::filesystem::remove_all(dir);
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    packs.OnDataInfo(info);
    const auto t = PackDownloader::Clock::now();
    for (auto sec : {6, 15, 27, 42}) {
        result = packs.Tick(t + std::chrono::seconds(sec));
        EXPECT_EQ(result.step, PackDownloader::Step::RequestChunk);
        EXPECT_EQ(result.chunks, std::vector<uint32_t>{0});
    }
    EXPECT_EQ(packs.Tick(t + 58s).step, PackDownloader::Step::Failed);
    std::filesystem::remove_all(dir);
    packs.Reset();
    constexpr uint32_t largeChunk = 256 * 1024;
    offer.size = largeChunk * 2;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    result =
        packs.OnDataInfo({.packId = id, .maxChunkSize = largeChunk, .chunkCount = 2, .size = offer.size});
    EXPECT_EQ(result.step, PackDownloader::Step::RequestChunk);
    EXPECT_EQ(result.chunks, (std::vector<uint32_t>{0, 1}));
    const std::vector<uint8_t> payload(largeChunk, 42);
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = payload});
    EXPECT_EQ(result.step, PackDownloader::Step::Ignore);
    EXPECT_TRUE(result.chunks.empty());
    result = packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = payload});
    EXPECT_EQ(result.step, PackDownloader::Step::PackDone);
    EXPECT_TRUE(packs.AllReceived());
    std::filesystem::remove_all(dir);
    packs.Reset();
    // A Realm may advertise a different size in the initial offer.
    offer.size = 9;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    packs.OnDataInfo(info);
    packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = {'a', 'b'}});
    packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {'c', 'd'}});
    EXPECT_EQ(packs.OnChunk({.packId = id, .chunkIndex = 2, .payload = {'e', 'f'}}).step,
              PackDownloader::Step::PackDone);
    packs.Reset();
    EXPECT_TRUE(packs.Plan({offer}).empty());
    EXPECT_EQ(packs.Cached(), 1);
    packs.Reset();
    offer.size = 10;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    std::filesystem::remove_all(dir);
    packs.Reset();
    // Realm-sized chunks get a bounded request window, replenished on receipt.
    constexpr uint32_t realmChunk = 102400;
    offer.size = 37ull * realmChunk;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    result =
        packs.OnDataInfo({.packId = id, .maxChunkSize = realmChunk, .chunkCount = 37, .size = offer.size});
    EXPECT_EQ(result.chunks, (std::vector<uint32_t>{0, 1, 2, 3, 4}));
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = std::vector<uint8_t>(realmChunk, 42)});
    EXPECT_EQ(result.chunks, std::vector<uint32_t>{5});
    std::filesystem::remove_all(dir);
    packs.Reset();
    // Zeqa delays chunk 0 until every other chunk has been requested.
    offer.size = 4778204;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    result =
        packs.OnDataInfo({.packId = id, .maxChunkSize = realmChunk, .chunkCount = 47, .size = offer.size});
    EXPECT_EQ(result.chunks, (std::vector<uint32_t>{0, 1, 2, 3, 4}));
    for (uint32_t i = 1; i < 47; ++i) {
        const auto length = i == 46 ? offer.size - 46 * realmChunk : realmChunk;
        const proto::ResourcePackChunkDataPacket reply{
            .packId = id, .chunkIndex = i, .payload = std::vector<uint8_t>(length, static_cast<uint8_t>(i))};
        result = packs.OnChunk(reply);
        if (i + 4 < 47)
            EXPECT_EQ(result.chunks, std::vector<uint32_t>{i + 4});
        else
            EXPECT_TRUE(result.chunks.empty());
        EXPECT_EQ(packs.OnChunk(reply).step, PackDownloader::Step::Ignore);
        EXPECT_EQ(packs.GetProgress().bytes, (i - 1) * realmChunk + length);
    }
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = std::vector<uint8_t>(realmChunk, 0)});
    EXPECT_EQ(result.step, PackDownloader::Step::PackDone);
    EXPECT_TRUE(packs.AllReceived());
    EXPECT_EQ(packs.GetProgress().bytes, offer.size);
    std::ifstream saved(dir / (id + "_1.0.0.zip"), std::ios::binary);
    for (int i = 0; i < 47; ++i) {
        saved.seekg(i * realmChunk);
        EXPECT_EQ(saved.get(), i);
    }
    saved.close();
    std::filesystem::remove_all(dir);
    packs.Reset();
    offer.size = 6;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    packs.OnDataInfo(info);
    packs.OnChunk({.packId = id, .chunkIndex = 2, .payload = {1, 2, 3, 4}});
    EXPECT_EQ(packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {5, 6, 7}}).step,
              PackDownloader::Step::Failed);
    EXPECT_EQ(packs.GetProgress().bytes, 4);
    std::filesystem::remove_all(dir);
    // A replacement offer cancels incomplete and queued packs from the previous negotiation.
    auto other = offer;
    other.uuid.bytes[0] = 2;
    const auto otherId = PackDownloader::UuidString(other.uuid);
    EXPECT_EQ(packs.Plan({offer, other}).size(), 2);
    EXPECT_EQ(packs.OnDataInfo(info).step, PackDownloader::Step::RequestChunk);
    auto queued = info;
    queued.packId = otherId;
    EXPECT_EQ(packs.OnDataInfo(queued).step, PackDownloader::Step::Ignore);
    packs.RequestValidation();
    EXPECT_FALSE(packs.ReadyToMount());
    EXPECT_TRUE(packs.Plan({}).empty());
    EXPECT_TRUE(packs.AllReceived());
    EXPECT_FALSE(packs.ReadyToMount());
    EXPECT_EQ(packs.Tick(PackDownloader::Clock::now() + 1h).step, PackDownloader::Step::Ignore);
    EXPECT_EQ(packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = {1}}).step,
              PackDownloader::Step::Ignore);

    // One request fits the byte budget. The server holds chunk zero until the end.
    constexpr uint32_t big = 512 * 1024;
    offer.size = 3 * big;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    result = packs.OnDataInfo({.packId = id, .maxChunkSize = big, .chunkCount = 3, .size = offer.size});
    EXPECT_EQ(result.chunks, std::vector<uint32_t>{0});
    packs.RequestValidation();
    EXPECT_FALSE(packs.ReadyToMount());
    result = packs.Tick(PackDownloader::Clock::now() + 6s);
    EXPECT_EQ(result.chunks, std::vector<uint32_t>{1});
    const std::vector<uint8_t> bigPayload(big, 1);
    result = packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = bigPayload});
    EXPECT_EQ(result.chunks, std::vector<uint32_t>{2});
    packs.OnChunk({.packId = id, .chunkIndex = 2, .payload = bigPayload});
    EXPECT_FALSE(packs.ReadyToMount());
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = bigPayload});
    EXPECT_EQ(result.step, PackDownloader::Step::PackDone);
    EXPECT_TRUE(packs.ReadyToMount());
    EXPECT_FALSE(packs.HasStack());
    EXPECT_EQ(packs.Downloaded(), 1);
    std::filesystem::remove_all(dir);

    // A short final payload must not replace a cached archive or signal completion.
    offer.size = 6;
    EXPECT_EQ(packs.Plan({offer}).size(), 1);
    packs.OnDataInfo(info);
    for (uint32_t i = 0; i < 3; ++i)
        result = packs.OnChunk({.packId = id, .chunkIndex = i, .payload = {1}});
    EXPECT_EQ(result.step, PackDownloader::Step::Failed);
    EXPECT_FALSE(packs.AllReceived());
    EXPECT_EQ(packs.Downloaded(), 0);
    EXPECT_FALSE(std::filesystem::exists(dir / (id + "_1.0.0.zip")));
    std::filesystem::remove_all(dir);
}
