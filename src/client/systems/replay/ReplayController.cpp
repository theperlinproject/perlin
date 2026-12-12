#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/replay/ReplayPose.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

namespace perlin::replay {
    namespace fs = std::filesystem;

    namespace {
        std::string Stamp() {
            const std::time_t t = std::time(nullptr);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            char buf[64];
            std::strftime(buf, sizeof buf, "%Y-%m-%d_%H-%M-%S", &tmv);
            return buf;
        }
        std::string PrettyStamp() {
            const std::time_t t = std::time(nullptr);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            char buf[64];
            std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tmv);
            return buf;
        }
        std::string WorkDir() {
            return ReplayDirectory() + "/.recording";
        }
    }

    ReplayController::Tap ReplayController::NewSessionTap() {
        std::lock_guard lock(tapGate);
        const uint64_t gen = ++generation;
        cache.Reset();
        return [this, gen](int dir, uint32_t id, const std::vector<uint8_t>& body) {
            std::lock_guard lock(tapGate);
            if (generation.load() != gen)
                return;
            if (dir != 1)
                cache.OnToClient(id, body);
            recorder.Push(dir == 1 ? Dir::ToServer : Dir::ToClient, id, body, dir == 2);
        };
    }

    void ReplayController::DetachSession() {
        std::lock_guard lock(tapGate);
        generation++;
        cache.Reset();
    }

    bool ReplayController::StartRecording(const LiveInfo& info, const std::string& perlinVersion,
                                          std::string& error) {
        std::lock_guard lock(tapGate);
        if (recorder.Active())
            return false;
        Metadata m;
        m.name = "Replay " + PrettyStamp();
        m.server = info.server;
        m.gameVersion = info.gameVersion;
        m.playerName = info.playerName;
        m.perlinVersion = perlinVersion;
        m.protocol = info.protocol;
        m.createdUnix = static_cast<int64_t>(std::time(nullptr));
        m.localRuntimeId = info.runtimeId;
        m.startPose = info.pose;
        const std::vector<Record> snapshot = cache.Snapshot();
        recordingPacks = info.packs;
        return recorder.Start(
            WorkDir(), std::move(m), snapshot, error,
            [this] {
                return cache.Snapshot();
            },
            info.snapshotMs, 160u << 20);
    }

    bool ReplayController::StopRecording(std::string& outPath, std::string& error) {
        if (!recorder.Active()) {
            error = "not recording";
            return false;
        }
        outPath = ReplayDirectory() + "/" + Stamp() + kExtension;
        int n = 2;
        while (fs::exists(outPath)) {
            outPath = ReplayDirectory() + "/" + Stamp() + "_" + std::to_string(n++) + kExtension;
        }
        if (!recorder.Stop(outPath, {}, error))
            return false;
        if (!recordingPacks.empty()) {
            std::vector<ArchiveAdd> adds;
            json::Value list = json::Value::MakeArray();
            std::set<std::string> seen;
            for (const auto& pk : recordingPacks) {
                if (!seen.insert(pk.fileName).second)
                    continue;
                ArchiveAdd a;
                a.name = "packs/" + SafeFileName(pk.fileName);
                a.diskPath = pk.path;
                adds.push_back(a);
                json::Value e = json::Value::MakeObject();
                e.Set("file", json::Value(a.name));
                e.Set("uuid", json::Value(pk.uuid));
                e.Set("key", json::Value(pk.key));
                list.Push(e);
            }
            ArchiveAdd idx;
            idx.name = "packs.json";
            idx.content = list.Dump(2);
            adds.push_back(idx);
            std::string packError;
            if (!AddArchiveFiles(outPath, adds, packError))
                Log("replay", "could not store the resource packs: {}", packError);
        }
        recordingPacks.clear();
        return true;
    }

    bool ReplayController::RecoverInterrupted(std::string& recoveredPath) {
        const fs::path dir = WorkDir();
        std::error_code ec;
        if (!fs::exists(dir, ec))
            return false;
        std::vector<fs::path> files;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.path().filename().string().starts_with("chunk_"))
                files.push_back(e.path());
        if (files.empty()) {
            fs::remove_all(dir, ec);
            return false;
        }
        std::ranges::sort(files, [](const fs::path& a, const fs::path& b) {
            auto num = [](const fs::path& p) {
                return std::atoi(p.filename().string().c_str() + 6);
            };
            return num(a) < num(b);
        });
        Metadata m;
        m.name = "Recovered replay " + PrettyStamp();
        m.createdUnix = static_cast<int64_t>(std::time(nullptr));
        std::ifstream pm(dir / "pending.json", std::ios::binary);
        if (pm) {
            std::string text;
            file::ReadRest(pm, text);
            json::Value j;
            std::string err;
            Metadata loaded;
            if (json::Value::Parse(text, j, err) && Metadata::FromJson(j, loaded, err)) {
                m = loaded;
                m.name = "Recovered " + loaded.name;
            }
        }
        m.chunks.clear();
        uint32_t last = 0;
        for (const fs::path& f : files) {
            std::ifstream in(f, std::ios::binary);
            std::vector<uint8_t> raw;
            file::ReadRest(in, raw);
            ChunkInfo ci;
            ci.file = f.filename().string();
            size_t pos = 0;
            bool first = true;
            while (pos < raw.size()) {
                Record r;
                const size_t n = DecodeRecord(raw.data() + pos, raw.size() - pos, r);
                if (!n)
                    break;
                pos += n;
                if (first) {
                    ci.startMs = r.timeMs;
                    first = false;
                }
                ci.endMs = r.timeMs;
                ci.records++;
                last = std::max(last, r.timeMs);
            }
            if (ci.records)
                m.chunks.push_back(ci);
        }
        if (m.chunks.empty()) {
            fs::remove_all(dir, ec);
            return false;
        }
        m.durationMs = last;
        recoveredPath = ReplayDirectory() + "/recovered_" + Stamp() + kExtension;
        std::string error;
        const bool ok = PackArchive(dir.string(), m, {}, recoveredPath, error);
        if (ok)
            fs::remove_all(dir, ec);
        return ok;
    }

    std::vector<ReplayController::StoredPack> ReplayController::StoredPacks() {
        std::vector<StoredPack> out;
        if (!reader)
            return out;
        const std::string text = reader->ReadFile("packs.json");
        json::Value j;
        std::string err;
        if (text.empty() || !json::Value::Parse(text, j, err) || !j.IsArray())
            return out;
        for (const json::Value& e : j.array) {
            StoredPack sp;
            const auto str = [&](const char* k) {
                const json::Value* v = e.Find(k);
                return v ? v->StringOr("") : std::string();
            };
            sp.file = str("file");
            sp.uuid = str("uuid");
            sp.key = str("key");
            if (!sp.file.empty())
                out.push_back(sp);
        }
        return out;
    }

    bool ReplayController::Open(const std::string& p, std::string& error) {
        auto r = std::make_unique<Reader>();
        if (!r->Open(p, error))
            return false;
        reader = std::move(r);
        meta = reader->Meta();
        path = p;
        paused = false;
        speed = 1.0;
        seekTarget = -1;
        restartRequested = false;
        chunkRecords.clear();
        chunkLoaded = false;
        checkpointPoses.clear();
        Rewind();
        return true;
    }

    void ReplayController::Close() {
        reader.reset();
        chunkRecords.clear();
        chunkLoaded = false;
        path.clear();
        meta = Metadata{};
        checkpointPoses.clear();
        recorded = {};
        recordedAtMs = 0;
        poseLookaheadReady = false;
        timeMs = 0;
        seekTarget = -1;
        ended = false;
    }

    void ReplayController::Rewind() {
        chunkIndex = 0;
        recordIndex = 0;
        chunkLoaded = false;
        chunkRecords.clear();
        timeMs = 0;
        ended = false;
        useSnapshot = false;
        RestoreRecordedPose(0);
    }

    void ReplayController::Seek(double ms) {
        ms = std::clamp(ms, 0.0, static_cast<double>(meta.durationMs));
        size_t best = 0;
        for (size_t i = 0; i < meta.chunks.size(); i++)
            if (meta.chunks[i].snapshot && meta.chunks[i].startMs <= ms)
                best = i;
        const bool backwards = ms < timeMs;
        if (backwards) {
            restartRequested = true;
            chunkIndex = best;
            recordIndex = 0;
            chunkLoaded = false;
            chunkRecords.clear();
            timeMs = best == 0 ? 0 : meta.chunks[best].startMs;
            useSnapshot = best != 0;
            RestoreRecordedPose(best);
        }
        seekTarget = ms;
        ended = false;
    }

    void ReplayController::RestoreRecordedPose(size_t index) {
        poseLookaheadReady = false;
        recorded = StartEyePose(meta.startPose);
        recordedAtMs = 0;
        if (!reader || index == 0)
            return;
        if (auto it = checkpointPoses.find(index); it != checkpointPoses.end()) {
            recorded = it->second.first;
            recordedAtMs = it->second.second;
            return;
        }
        // A world snapshot contains incoming packets, not the outgoing local
        // player's pose. Recover the last AuthInput before the checkpoint.
        // Cache the result so repeated scrubbing across the same checkpoint is cheap.
        std::vector<Record> previous;
        std::string error;
        for (size_t i = index; i > 0; --i) {
            if (!reader->LoadChunk(i - 1, previous, error))
                continue;
            bool found = false;
            for (auto it = previous.rbegin(); it != previous.rend(); ++it) {
                if (ReadAuthInputPose(*it, recorded)) {
                    recordedAtMs = it->timeMs;
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
        checkpointPoses.emplace(index, std::pair{recorded, recordedAtMs});
    }

    void ReplayController::LoadChunkFor(size_t index) {
        std::string error;
        chunkRecords.clear();
        chunkLoaded = reader && reader->LoadChunk(index, chunkRecords, error);
        recordIndex = 0;
    }

    bool ReplayController::Advance(double dtMs, const std::function<void(const Record&)>& inject,
                                   double budgetMs, const std::function<void(double)>& advanceClock) {
        if (!reader)
            return false;
        const auto started = std::chrono::steady_clock::now();
        double target = timeMs;
        if (seekTarget >= 0)
            target = seekTarget;
        else if (!paused)
            target = timeMs + std::max(0.0, std::isfinite(dtMs) ? dtMs : 0.0) * speed;
        else
            return true;
        if (target >= meta.durationMs)
            target = meta.durationMs;
        const auto clockTo = [&](double ms) {
            ms = std::clamp(ms, timeMs, target);
            if (ms > timeMs && advanceClock)
                advanceClock(ms);
            timeMs = ms;
        };
        for (;;) {
            if (!chunkLoaded) {
                if (chunkIndex >= meta.chunks.size()) {
                    ended = true;
                    break;
                }
                LoadChunkFor(chunkIndex);
                if (!chunkLoaded) {
                    ended = true;
                    break;
                }
            }
            bool progressed = false;
            while (recordIndex < chunkRecords.size()) {
                const Record& rec = chunkRecords[recordIndex];
                if (rec.timeMs > target)
                    break;
                clockTo(rec.timeMs);
                if (rec.dir == Dir::Snapshot) {
                    if (useSnapshot)
                        inject(rec);
                } else if (rec.dir == Dir::ToServer) {
                    if (ReadAuthInputPose(rec, recorded)) {
                        recordedAtMs = rec.timeMs;
                        poseLookaheadReady = false;
                    }
                    if (clientSink)
                        clientSink(rec);
                } else {
                    inject(rec);
                }
                recordIndex++;
                progressed = true;
                if (budgetMs > 0 && (recordIndex & 63) == 0 &&
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                            .count() > budgetMs) {
                    return true;
                }
            }
            if (recordIndex >= chunkRecords.size()) {
                useSnapshot = false;
                chunkIndex++;
                if (chunkIndex < meta.chunks.size() && meta.chunks[chunkIndex].snapshot)
                    checkpointPoses.try_emplace(chunkIndex, std::pair{recorded, recordedAtMs});
                chunkLoaded = false;
                if (!progressed && chunkIndex >= meta.chunks.size())
                    break;
                continue;
            }
            break;
        }
        clockTo(target);
        if (seekTarget >= 0 && timeMs >= seekTarget)
            seekTarget = -1;
        if (timeMs >= meta.durationMs && chunkIndex >= meta.chunks.size())
            ended = true;
        return !ended;
    }

    void ReplayController::AddPlaybackMarker(const std::string& name, uint32_t atMs) {
        Marker m;
        m.timeMs = atMs;
        m.name = name;
        meta.markers.push_back(m);
        std::ranges::sort(meta.markers, [](const Marker& a, const Marker& b) {
            return a.timeMs < b.timeMs;
        });
    }

    bool ReplayController::SaveMarkers(std::string& error) {
        return SaveArchiveFile("metadata.json", meta.ToJson().Dump(2), error);
    }

    bool ReplayController::SaveArchiveFile(const std::string& name, const std::string& content,
                                           std::string& error) {
        if (path.empty())
            return false;
        reader.reset();
        const bool ok = UpdateArchiveFile(path, name, content, error);
        auto r = std::make_unique<Reader>();
        std::string err2;
        if (r->Open(path, err2))
            reader = std::move(r);
        return ok;
    }
}

namespace perlin::replay {
    Pose ReplayController::InterpolatedPose() const {
        if (!recorded.known || !reader)
            return recorded;
        if (!poseLookaheadReady) {
            nextRecorded = {};
            nextRecordedAtMs = 0;
            const double horizon = recordedAtMs + kMaxPoseGapMs;
            const auto scan = [&](const std::vector<Record>& records, size_t first) {
                for (size_t i = first; i < records.size(); ++i) {
                    const Record& r = records[i];
                    if (r.timeMs > horizon)
                        return true;
                    if (r.timeMs <= recordedAtMs || !ReadAuthInputPose(r, nextRecorded))
                        continue;
                    nextRecordedAtMs = r.timeMs;
                    return true;
                }
                return false;
            };
            if (!chunkLoaded || !scan(chunkRecords, recordIndex)) {
                // A dense burst of world/entity packets or a snapshot boundary
                // must not interrupt the recorded player's interpolation.
                std::vector<Record> future;
                std::string error;
                for (size_t i = chunkIndex + (chunkLoaded ? 1 : 0);
                     i < meta.chunks.size() && meta.chunks[i].startMs <= horizon; ++i) {
                    if (!reader->LoadChunk(i, future, error))
                        break;
                    if (scan(future, 0))
                        break;
                }
            }
            poseLookaheadReady = true;
        }
        return InterpolateReplayPose(recorded, recordedAtMs, nextRecorded, nextRecordedAtMs, timeMs);
    }
}
