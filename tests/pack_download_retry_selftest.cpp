#include "client/systems/multiplayer/PackDownloader.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "network/Http.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

// This test exercises the actual downloader without network or pack mounting.
namespace perlin::http {
    Response Request(const std::string&, uint16_t, bool, const std::string&, const std::string&,
                     const std::string&, const std::string&, const std::map<std::string, std::string>&, int) {
        return {};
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
static int failures = 0;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                                        \
            ++failures;                                                                                      \
        }                                                                                                    \
    } while (0)

int main() {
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
    CHECK(packs.Plan({offer}).size() == 1);
    auto result = packs.OnDataInfo(info);
    CHECK(result.step == PackDownloader::Step::RequestChunk);
    // Like the game, every chunk is requested at once (up to 100).
    CHECK((result.chunks == std::vector<uint32_t>{0, 1, 2}));
    const auto now = PackDownloader::Clock::now();
    CHECK(packs.Tick(now + 1s).step == PackDownloader::Step::Ignore);
    // No responses whatsoever: retry the first missing chunk, not only gaps.
    result = packs.Tick(now + 6s);
    CHECK(result.step == PackDownloader::Step::RequestChunk && result.chunks == std::vector<uint32_t>{0});
    CHECK(packs.Tick(now + 7s).step == PackDownloader::Step::Ignore);
    // Out-of-order responses and duplicates are retained only once.
    result = packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {'c', 'd'}});
    CHECK(result.step == PackDownloader::Step::Ignore);
    packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = {'c', 'd'}});
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = {'a', 'b'}});
    CHECK(result.step == PackDownloader::Step::Ignore && result.chunks.empty());
    CHECK(packs.GetProgress().bytes == 4);
    result = packs.OnChunk({.packId = id, .chunkIndex = 2, .payload = {'e', 'f'}});
    CHECK(result.step == PackDownloader::Step::PackDone && packs.AllReceived());
    CHECK(packs.GetProgress().bytes == 6 && packs.GetProgress().done == 1);
    std::ifstream in(dir / (id + "_1.0.0.zip"), std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), {});
    CHECK(data == "abcdef");
    in.close();
    packs.Reset();
    std::filesystem::remove_all(dir);
    CHECK(packs.Plan({offer}).size() == 1);
    packs.OnDataInfo(info);
    const auto t = PackDownloader::Clock::now();
    for (auto sec : {6, 15, 27, 42}) {
        result = packs.Tick(t + std::chrono::seconds(sec));
        CHECK(result.step == PackDownloader::Step::RequestChunk && result.chunks == std::vector<uint32_t>{0});
    }
    CHECK(packs.Tick(t + 58s).step == PackDownloader::Step::Failed);
    std::filesystem::remove_all(dir);
    packs.Reset();
    constexpr uint32_t largeChunk = 256 * 1024;
    offer.size = largeChunk * 2;
    CHECK(packs.Plan({offer}).size() == 1);
    result =
        packs.OnDataInfo({.packId = id, .maxChunkSize = largeChunk, .chunkCount = 2, .size = offer.size});
    CHECK(result.step == PackDownloader::Step::RequestChunk &&
          (result.chunks == std::vector<uint32_t>{0, 1}));
    const std::vector<uint8_t> payload(largeChunk, 42);
    result = packs.OnChunk({.packId = id, .chunkIndex = 0, .payload = payload});
    CHECK(result.step == PackDownloader::Step::Ignore && result.chunks.empty());
    result = packs.OnChunk({.packId = id, .chunkIndex = 1, .payload = payload});
    CHECK(result.step == PackDownloader::Step::PackDone && packs.AllReceived());
    std::filesystem::remove_all(dir);
    if (!failures)
        std::puts("pack_download_retry_selftest: ok");
    return failures != 0;
}
