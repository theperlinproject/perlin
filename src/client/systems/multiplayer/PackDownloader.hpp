#pragma once
#include "protocol/Packets.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace perlin {

    class PackDownloader {
    public:
        void SetDirectory(std::string dir) {
            directory = std::move(dir);
        }
        void Reset();

        // The packs that the server has to send. Those it offers on the web are fetched on threads of their
        // own, so that the connection stays alive meanwhile.
        std::vector<std::string> Plan(const std::vector<proto::TexturePackInfosEntry>& offered);
        struct WebProgress {
            bool finished = false;            // the last one of them was settled by this call
            std::vector<std::string> request; // the server has to send these after all
        };
        WebProgress PollWeb();
        bool WebPending() const {
            return !webJobs.empty();
        }

        enum class Step { Ignore, RequestChunk, PackDone, Failed };
        struct Result {
            Step step = Step::Ignore;
            std::string packId;
            std::vector<uint32_t> chunks;
            std::string message;
            std::string nextPackId;
        };
        using Clock = std::chrono::steady_clock;
        Result Tick(Clock::time_point now = Clock::now());
        Result OnDataInfo(const proto::ResourcePackDataInfoPacket& info);
        Result OnChunk(const proto::ResourcePackChunkDataPacket& chunk);

        void SetStack(const std::vector<proto::ResourcePackIdVersionsEntry>& stack);
        void MountAll();
        bool HasStack() const {
            return stackReceived;
        }
        void RequestValidation() {
            validationRequested = true;
        }
        bool ReadyToMount() const {
            return AllReceived() && (stackReceived || validationRequested);
        }
        struct PackFile {
            std::string path, fileName, uuid, key;
        };
        std::vector<PackFile> Files() const;
        bool AllReceived() const {
            return awaiting.empty() && active.empty() && webJobs.empty();
        }
        size_t Downloaded() const {
            return downloaded;
        }
        struct Progress {
            size_t total = 0, done = 0;
            uint64_t bytes = 0, bytesTotal = 0;
        };
        Progress GetProgress() const {
            return {totalPacks.load(), donePacks.load(), receivedBytes.load(), expectedBytes.load()};
        }
        size_t Cached() const {
            return cached;
        }

        static std::string UuidString(const net::Uuid& id);

    private:
        struct Active {
            std::string packId;
            uint32_t chunkCount = 0;
            uint32_t next = 0;
            uint32_t requested = 0;
            // Bound both the count and the bytes of outstanding requests.
            // Large Realm chunks otherwise overwhelm a single SCTP stream.
            uint32_t window = 100;
            uint64_t size = 0;
            uint64_t received = 0;
            std::vector<uint8_t> hash;
            std::vector<uint8_t> data;

            std::string fileName;
            std::map<uint32_t, std::vector<uint8_t>> held;
        };
        struct Offered {
            std::string fileName, uuid, key, version;
        };
        std::vector<Offered> offeredPacks, orderedPacks;
        bool stackReceived = false;
        bool validationRequested = false;
        const std::vector<Offered>& EffectivePacks() const {
            return stackReceived ? orderedPacks : offeredPacks;
        }
        std::string currentKey;
        std::vector<std::string> queuedKeys;
        std::chrono::steady_clock::time_point requestedAt;
        uint32_t retryCount = 0;
        static constexpr uint32_t kMaxRetries = 4;
        void Refill(Active& a, Result& r);
        std::atomic<size_t> totalPacks{0}, donePacks{0};
        std::atomic<uint64_t> receivedBytes{0}, expectedBytes{0};
        std::string directory;
        std::set<std::string> awaiting;
        std::map<std::string, std::string> fileFor;
        std::map<std::string, uint64_t> offeredSizes;
        std::map<std::string, Active> active;
        size_t downloaded = 0, cached = 0;

        struct WebJob {
            std::string uuid, version, fileName;
            uint64_t size = 0;
            // Shared with the thread, which goes on when the player leaves before it is done.
            struct State {
                std::atomic<bool> done{false}, stored{false};
            };
            std::shared_ptr<State> state;
        };
        std::vector<WebJob> webJobs;
        void Await(const std::string& uuid, const std::string& fileName, uint64_t size);

        static bool Store(const std::string& directory, const std::string& fileName,
                          std::span<const uint8_t> bytes);
        bool Have(const std::string& fileName, uint64_t size) const;
        void RecordCompleted(const std::string& fileName, uint64_t offeredSize, uint64_t actualSize);
    };

}
