#include "client/systems/multiplayer/PackDownloader.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "network/http/Http.hpp"
#include "util/Strings.hpp"
#include "client/systems/multiplayer/PackStackOrder.hpp"

#include <memory>
#include <thread>
#include <miniz.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include "util/Log.hpp"

namespace perlin {

    namespace {

        std::string BareId(const std::string& id) {
            const size_t us = id.find('_');
            return str::Lower(us == std::string::npos ? id : id.substr(0, us));
        }

        std::string SafeName(std::string s) {
            for (char& c : s)
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.'))
                    c = '_';
            return s;
        }

        bool IsArchive(const std::string& bytes) {
            mz_zip_archive zip{};
            const bool opened = mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(),
                                                       MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY);
            if (opened)
                mz_zip_reader_end(&zip);
            return opened;
        }

        std::vector<uint8_t> Sha256(const std::vector<uint8_t>& data) {
            std::vector<uint8_t> out(32);
            unsigned int len = 0;
            EVP_Digest(data.data(), data.size(), out.data(), &len, EVP_sha256(), nullptr);
            out.resize(len);
            return out;
        }

        bool SplitUrl(const std::string& url, bool& tls, std::string& host, uint16_t& port,
                      std::string& path) {
            size_t p = 0;
            if (url.starts_with("https://")) {
                tls = true;
                p = 8;
            } else if (url.starts_with("http://")) {
                tls = false;
                p = 7;
            } else {
                return false;
            }
            const size_t slash = url.find('/', p);
            std::string authority = url.substr(p, slash == std::string::npos ? std::string::npos : slash - p);
            path = slash == std::string::npos ? "/" : url.substr(slash);
            port = tls ? 443 : 80;
            const size_t colon = authority.rfind(':');
            if (colon != std::string::npos) {
                port = static_cast<uint16_t>(std::atoi(authority.c_str() + colon + 1));
                authority = authority.substr(0, colon);
            }
            host = authority;
            return !host.empty();
        }
    }

    std::string PackDownloader::UuidString(const net::Uuid& id) {
        char buf[40];
        uint8_t b[16];
        for (int i = 0; i < 8; i++) {
            b[i] = id.bytes[7 - i];
            b[8 + i] = id.bytes[15 - i];
        }
        std::snprintf(
            buf, sizeof(buf), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0],
            b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
        return buf;
    }

    void PackDownloader::Reset() {
        webJobs.clear();
        awaiting.clear();
        currentKey.clear();
        queuedKeys.clear();
        fileFor.clear();
        offeredSizes.clear();
        active.clear();
        offeredPacks.clear();
        orderedPacks.clear();
        stackReceived = false;
        validationRequested = false;
        retryCount = 0;
        requestedAt = {};
        downloaded = cached = 0;
        totalPacks = donePacks = 0;
        receivedBytes = expectedBytes = 0;
    }

    bool PackDownloader::Have(const std::string& fileName, uint64_t size) const {
        std::error_code ec;
        const auto path = std::filesystem::path(directory) / fileName;
        if (!std::filesystem::is_regular_file(path, ec))
            return false;
        const uint64_t actual = std::filesystem::file_size(path, ec);
        if (ec)
            return false;
        if (size == 0 || actual == size)
            return true;
        // ResourcePacksInfo and ResourcePackDataInfo can advertise different
        // sizes. Only reuse such a file when a completed, validated transfer
        // recorded both sizes for this exact UUID/version.
        std::ifstream receipt(path.string() + ".complete");
        uint64_t offered = 0, received = 0;
        return (receipt >> offered >> received) && offered == size && received == actual;
    }

    void PackDownloader::RecordCompleted(const std::string& fileName, uint64_t offeredSize,
                                         uint64_t actualSize) {
        const auto path = std::filesystem::path(directory) / (fileName + ".complete");
        std::ofstream receipt(path, std::ios::trunc);
        receipt << offeredSize << ' ' << actualSize << '\n';
    }

    bool PackDownloader::Store(const std::string& directory, const std::string& fileName,
                               std::span<const uint8_t> bytes) {
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        const auto path = std::filesystem::path(directory) / fileName;
        // A download of an earlier visit can still be running.
        static std::atomic<unsigned> serial{0};
        const auto tmp =
            std::filesystem::path(directory) / (fileName + "." + std::to_string(++serial) + ".part");
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
            if (!out)
                return false;
        }
        // Invalidate any receipt before replacing the corresponding archive.
        std::filesystem::remove(path.string() + ".complete", ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
        return !ec;
    }

    std::vector<std::string> PackDownloader::Plan(const std::vector<proto::TexturePackInfosEntry>& offered) {
        std::vector<std::string> request;
        Reset();
        totalPacks = offered.size();
        for (const auto& pack : offered) {
            const std::string uuid = UuidString(pack.uuid);
            const std::string fileName = SafeName(uuid + "_" + pack.version) + ".zip";
            offeredPacks.push_back({fileName, uuid, pack.contentKey, pack.version});
            if (Have(fileName, pack.size)) {
                cached++;
                donePacks++;
                Log("packs", "{} {} already downloaded", uuid, pack.version);
                continue;
            }
            if (!pack.cdnUrl.empty()) {
                bool tls = true;
                std::string host, path;
                uint16_t port = 443;
                if (SplitUrl(pack.cdnUrl, tls, host, port, path)) {
                    Log("packs", "{} from {}", uuid, pack.cdnUrl);
                    const auto state = std::make_shared<WebJob::State>();
                    webJobs.push_back({uuid, pack.version, fileName, pack.size, state});
                    std::thread([state, tls, host, port, path, uuid, fileName, folder = directory] {
                        const auto resp = http::Request(host, port, tls, "GET", path, {}, {}, {}, 60);
                        // An error page or a cut download would leave the player without this pack.
                        const bool whole = resp.status >= 200 && resp.status < 300 && IsArchive(resp.body);
                        state->stored = whole && Store(folder, fileName,
                                                       {reinterpret_cast<const uint8_t*>(resp.body.data()),
                                                        resp.body.size()});
                        if (state->stored)
                            Log("packs", "{} downloaded ({} bytes)", uuid, resp.body.size());
                        else
                            Log("packs", "CDN download failed (HTTP {}), asking the server instead",
                                resp.status);
                        state->done = true;
                    }).detach();
                    continue;
                }
            }
            Await(uuid, fileName, pack.size);
            request.push_back(uuid + "_" + pack.version);
        }
        // The game asks for a sorted set.
        std::ranges::sort(request);
        request.erase(std::unique(request.begin(), request.end()), request.end());
        return request;
    }

    void PackDownloader::Await(const std::string& uuid, const std::string& fileName, uint64_t size) {
        const std::string key = str::Lower(uuid);
        awaiting.insert(key);
        fileFor[key] = fileName;
        offeredSizes[key] = size;
    }

    PackDownloader::WebProgress PackDownloader::PollWeb() {
        WebProgress progress;
        const size_t before = webJobs.size();
        std::erase_if(webJobs, [&](const WebJob& job) {
            if (!job.state->done)
                return false;
            if (job.state->stored) {
                downloaded++;
                donePacks++;
            } else {
                Await(job.uuid, job.fileName, job.size);
                progress.request.push_back(job.uuid + "_" + job.version);
            }
            return true;
        });
        progress.finished = before && webJobs.empty();
        std::ranges::sort(progress.request);
        return progress;
    }

    std::vector<PackDownloader::PackFile> PackDownloader::Files() const {
        std::vector<PackFile> out;
        for (const Offered& o : EffectivePacks()) {
            const auto path = std::filesystem::path(directory) / o.fileName;
            std::error_code ec;
            if (std::filesystem::exists(path, ec))
                out.push_back({path.string(), o.fileName, o.uuid, o.key});
        }
        return out;
    }

    void PackDownloader::SetStack(const std::vector<proto::ResourcePackIdVersionsEntry>& stack) {
        orderedPacks = packstack::Order(offeredPacks, stack, [](const auto& missing) {
            // Built-in packs may occur in the stack without a downloadable offer.
            Log("packs", "stack entry {} {} has no matching downloadable offer", missing.uuid,
                missing.version);
        });
        stackReceived = true;
        Log("packs", "authoritative stack: {} of {} offered packs", orderedPacks.size(), offeredPacks.size());
        for (const auto& pack : orderedPacks)
            Log("packs", "stack (low to high priority): {} {}", pack.uuid, pack.version);
    }

    void PackDownloader::MountAll() {
        const auto started = std::chrono::steady_clock::now();
        const ServerPacks::Batch batch;
        std::vector<ServerPacks::PackRef> refs;
        for (const Offered& o : EffectivePacks()) {
            const auto path = std::filesystem::path(directory) / o.fileName;
            std::error_code ec;
            if (std::filesystem::exists(path, ec))
                refs.push_back({path.string(), o.uuid, o.key});
        }
        ServerPacks::Instance().Replace(refs);
        const auto elapsed = std::chrono::steady_clock::now() - started;
        Log("startup", "Mounted {} server packs in {} ms", refs.size(),
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    }

    PackDownloader::Result PackDownloader::OnDataInfo(const proto::ResourcePackDataInfoPacket& info) {
        Result r;
        const std::string key = BareId(info.packId);
        auto want = awaiting.find(key);
        if (want == awaiting.end()) {
            r.message = "unrequested pack " + info.packId;
            return r;
        }
        awaiting.erase(want);
        Active a;
        a.packId = info.packId;
        if (info.size > (512ull << 20)) {
            r.step = Step::Failed;
            r.message = "pack " + info.packId + " is larger than 512 MB";
            return r;
        }
        a.chunkCount = info.chunkCount;
        if (info.maxChunkSize > 0) {
            const uint64_t computed = (info.size + info.maxChunkSize - 1) / info.maxChunkSize;
            if (computed <= 0xFFFFFFFFull)
                a.chunkCount = static_cast<uint32_t>(computed);
        }
        a.size = info.size;
        if (info.maxChunkSize > 0)
            a.window = std::clamp(512u * 1024u / info.maxChunkSize, 1u, 100u);
        expectedBytes += info.size;
        a.hash = info.hash;
        a.fileName = fileFor.contains(key) ? fileFor[key] : SafeName(key) + ".zip";
        Log("packs", "{}: {} bytes in {} chunks", info.packId, info.size, a.chunkCount);
        if (a.chunkCount == 0) {
            r.step = Step::PackDone;
            r.packId = info.packId;
            if (a.size != 0 || !Store(directory, a.fileName, a.data)) {
                r.step = Step::Failed;
                r.message = "could not store empty pack " + a.packId;
                return r;
            }
            downloaded++;
            donePacks++;
            return r;
        }
        auto& slot = active[key] = std::move(a);
        if (currentKey.empty()) {
            currentKey = key;
            requestedAt = std::chrono::steady_clock::now();
            retryCount = 0;
            Refill(slot, r);
        } else {
            queuedKeys.push_back(key);
        }
        return r;
    }

    void PackDownloader::Refill(Active& a, Result& r) {
        // Only the active download needs an archive buffer, not every queued pack.
        if (a.requested == 0)
            a.data.reserve(static_cast<size_t>(a.size));
        r.packId = a.packId;
        // Zeqa sends chunk zero last. Buffered replies have already freed their
        // request slots even though they cannot be appended to the archive yet.
        while (a.requested < a.chunkCount && a.requested - a.next - a.held.size() < a.window)
            r.chunks.push_back(a.requested++);
        if (!r.chunks.empty())
            r.step = Step::RequestChunk;
    }

    PackDownloader::Result PackDownloader::Tick(Clock::time_point now) {
        const auto cur = active.find(currentKey);
        if (cur == active.end())
            return {};
        Active& a = cur->second;
        // Retry the oldest missing chunk even if NO chunk has arrived yet.
        // Reliable NetherNet handles packet loss; this additionally handles
        // stalled application requests and missing responses. Back off, and
        // report a real error rather than spinning until a generic join timeout.
        const auto delay = std::chrono::seconds(std::min(15u, 5u + retryCount * 3u));
        if (now - requestedAt < delay)
            return {};
        Result r;
        if (retryCount >= kMaxRetries) {
            r.step = Step::Failed;
            r.message = "no response for pack " + a.packId + " chunk " + std::to_string(a.next) + " after " +
                        std::to_string(kMaxRetries) + " retries";
            Log("packs", "{}", r.message);
            return r;
        }
        requestedAt = now;
        ++retryCount;
        // A server can defer chunk zero until the rest have been requested.
        // On a single-slot transfer, probe one more chunk after the first stall.
        // Keep one slot free for progress while the first reply is pending.
        if (a.next == 0 && a.requested < a.chunkCount) {
            a.window = 2;
            Refill(a, r);
        } else {
            a.window = 1;
        }
        r.step = Step::RequestChunk;
        r.packId = a.packId;
        if (r.chunks.empty())
            r.chunks.push_back(a.next);
        Log("packs", "retry {}/{} for {} chunk {} (requested={}, buffered={})", retryCount, kMaxRetries,
            a.packId, r.chunks.front(), a.requested, a.held.size());
        return r;
    }

    PackDownloader::Result PackDownloader::OnChunk(const proto::ResourcePackChunkDataPacket& chunk) {
        Result r;
        const std::string key = BareId(chunk.packId);
        auto it = active.find(key);
        if (it == active.end() || key != currentKey)
            return r;
        Active& a = it->second;

        if (chunk.chunkIndex < a.next || chunk.chunkIndex >= a.requested || a.held.contains(chunk.chunkIndex))
            return r;
        if (chunk.payload.size() > a.size - a.received) {
            r.step = Step::Failed;
            r.message = "pack " + a.packId + " exceeded its announced size";
            return r;
        }
        a.received += chunk.payload.size();
        receivedBytes += chunk.payload.size();
        requestedAt = Clock::now();
        retryCount = 0;
        if (chunk.chunkIndex != a.next) {
            a.held.emplace(chunk.chunkIndex, chunk.payload);
            Refill(a, r);
            return r;
        }
        a.data.insert(a.data.end(), chunk.payload.begin(), chunk.payload.end());
        a.next++;
        while (true) {
            auto held = a.held.find(a.next);
            if (held == a.held.end())
                break;
            a.data.insert(a.data.end(), held->second.begin(), held->second.end());
            a.held.erase(held);
            a.next++;
        }
        if (a.next < a.chunkCount) {
            Refill(a, r);
            return r;
        }
        if (a.data.size() != a.size) {
            r.step = Step::Failed;
            r.message = "incomplete pack " + a.packId + ": received " + std::to_string(a.data.size()) +
                        " of " + std::to_string(a.size) + " bytes";
            return r;
        }
        const bool hashMatches = a.hash.empty() || Sha256(a.data) == a.hash;
        if (!hashMatches)
            Log("packs", "warning: {} does not match the SHA-256 the server announced", a.packId);
        if (!Store(directory, a.fileName, a.data)) {
            r.step = Step::Failed;
            r.message = "could not write " + a.fileName + " to " + directory;
            return r;
        }
        if (hashMatches)
            RecordCompleted(a.fileName, offeredSizes.at(key), a.size);
        Log("packs", "{} saved as {} ({} bytes)", a.packId, a.fileName, a.data.size());
        downloaded++;
        donePacks++;
        r.step = Step::PackDone;
        r.packId = a.packId;
        active.erase(it);
        currentKey.clear();
        if (!queuedKeys.empty()) {
            currentKey = queuedKeys.front();
            queuedKeys.erase(queuedKeys.begin());
            const auto next = active.find(currentKey);
            if (next != active.end()) {
                requestedAt = Clock::now();
                retryCount = 0;
                Result follow;
                Refill(next->second, follow);
                r.nextPackId = follow.packId;
                r.chunks = std::move(follow.chunks);
            }
        }
        return r;
    }

}
