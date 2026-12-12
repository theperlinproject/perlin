#include "world/level/Level.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>

namespace perlin {
    void Level::Clear() {
        std::lock_guard lock(mutex);
        ingestGeneration.fetch_add(1, std::memory_order_release);
        changeCounter++;
        clearCounter++;
        chunks.clear();
        activePistons.clear();
        javaStateEnabled.store(false, std::memory_order_release);
        loadedBounds = {};
        lightCache.reset();
        lodOnlyCount = 0;
        dirty.clear();
        undo.clear();
        loggedEpoch.clear();
        undoBytes = 0;
        undoFloor = currentEpoch.load();
    }

    void Level::EnableUndo(size_t capBytes) {
        std::lock_guard lock(mutex);
        undoOn = capBytes > 0;
        undoCap = capBytes;
        undo.clear();
        loggedEpoch.clear();
        undoBytes = 0;
        undoFloor = currentEpoch.load();
    }

    void Level::LogBefore(const ChunkPos& pos) {
        if (!undoOn)
            return;
        const int64_t epoch = currentEpoch.load();
        auto [slot, fresh] = loggedEpoch.try_emplace(pos, epoch);
        if (!fresh) {
            if (slot->second == epoch)
                return;
            slot->second = epoch;
        }
        UndoEntry entry;
        entry.epoch = epoch;
        entry.pos = pos;
        const auto it = chunks.find(pos);
        entry.existed = it != chunks.end();
        if (entry.existed) {
            entry.data = it->second.Clone();
            entry.bytes = entry.data.ApproxBytes();
        } else {
            entry.bytes = sizeof(UndoEntry);
        }
        undoBytes += entry.bytes;
        undo.push_back(std::move(entry));
        while (undoBytes > undoCap && undo.size() > 1) {
            const int64_t oldest = undo.front().epoch;
            while (!undo.empty() && undo.front().epoch == oldest) {
                undoBytes -= std::min(undoBytes, undo.front().bytes);
                undo.pop_front();
            }
            undoFloor = oldest + 1;
        }
    }

    bool Level::CanRewindTo(int64_t epoch) const {
        std::lock_guard lock(mutex);
        return undoOn && epoch >= undoFloor;
    }

    bool Level::RewindTo(int64_t epoch) {
        std::lock_guard lock(mutex);
        if (!undoOn || epoch < undoFloor)
            return false;
        ingestGeneration.fetch_add(1, std::memory_order_release);
        while (!undo.empty() && undo.back().epoch >= epoch) {
            UndoEntry& e = undo.back();
            const auto cur = chunks.find(e.pos);
            if (e.existed) {
                uint64_t version = e.data.version, border = e.data.borderVersion;
                if (cur != chunks.end()) {
                    version = std::max(version, cur->second.version);
                    border = std::max(border, cur->second.borderVersion);
                    if (cur->second.lodOnly)
                        lodOnlyCount--;
                    chunks.erase(cur);
                }
                auto [it, inserted] = chunks.emplace(e.pos, std::move(e.data));
                (void)inserted;
                loadedBounds.Include(e.pos.x, e.pos.z);
                it->second.version = version + 1;
                it->second.borderVersion = border + 1;
                it->second.queued = false;
                if (it->second.lodOnly)
                    lodOnlyCount++;
                Touch(it->first, it->second);
            }
            undoBytes -= std::min(undoBytes, e.bytes);
            undo.pop_back();
        }
        loggedEpoch.clear();
        changeCounter++;
        currentEpoch.store(epoch);
        return true;
    }

    void Level::TakeFrom(Level& other) {
        if (&other == this)
            return;
        std::scoped_lock lock(mutex, other.mutex);
        ingestGeneration.fetch_add(1, std::memory_order_release);
        other.ingestGeneration.fetch_add(1, std::memory_order_release);
        chunks = std::move(other.chunks);
        activePistons = std::move(other.activePistons);
        javaProtocol.store(other.javaProtocol.exchange(0), std::memory_order_release);
        javaStateEnabled.store(other.javaStateEnabled.load(std::memory_order_relaxed),
                               std::memory_order_release);
        loadedBounds = other.loadedBounds;
        other.chunks.clear();
        other.javaStateEnabled.store(false, std::memory_order_release);
        other.loadedBounds = {};
        lightCache.reset();
        other.lightCache.reset();
        dirty = std::move(other.dirty);
        other.dirty.clear();
        undo = std::move(other.undo);
        other.undo.clear();
        loggedEpoch = std::move(other.loggedEpoch);
        other.loggedEpoch.clear();
        undoBytes = other.undoBytes;
        other.undoBytes = 0;
        undoCap = other.undoCap;
        undoOn = other.undoOn;
        undoFloor = other.undoFloor;
        currentEpoch.store(other.currentEpoch.load());
        lodOnlyCount = other.lodOnlyCount.load();
        other.lodOnlyCount = 0;
        changeCounter++;
        for (auto& [pos, chunk] : chunks)
            chunk.queued = false;
        dirty.clear();
    }

    std::vector<Level::SnapshotCell> Level::SnapshotRegion(int x, int y, int z, uint32_t w, uint32_t h,
                                                           uint32_t d) const {
        if (!w || !h || !d || w > 4096 || h > 4096 || d > 4096 || uint64_t(w) * h * d > 4096 ||
            x < -30000000 || x > 30000000 - int(w) || z < -30000000 || z > 30000000 - int(d) ||
            y < Chunk::MIN_Y || y > Chunk::MIN_Y + Chunk::HEIGHT - int(h))
            return {};
        std::vector<SnapshotCell> out;
        out.reserve(size_t(w) * h * d);
        std::lock_guard lock(mutex);
        for (uint32_t dy = 0; dy < h; ++dy)
            for (uint32_t dz = 0; dz < d; ++dz)
                for (uint32_t dx = 0; dx < w; ++dx) {
                    const int wx = x + int(dx), wy = y + int(dy), wz = z + int(dz);
                    const auto it = chunks.find({wx >> 4, wz >> 4});
                    if (it == chunks.end()) {
                        out.push_back({});
                        continue;
                    }
                    const auto& c = it->second;
                    out.push_back({c.Get(wx & 15, wy, wz & 15), c.GetLiquid(wx & 15, wy, wz & 15),
                                   c.GetBiome(wx & 15, wy, wz & 15), true});
                }
        return out;
    }

    uint16_t Level::GetBlock(int x, int y, int z) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        return it == chunks.end() ? 0 : it->second.Get(x & 15, y, z & 15);
    }

    uint16_t Level::GetBlock(int x, int y, int z, bool& loaded) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        loaded = it != chunks.end();
        return loaded ? it->second.Get(x & 15, y, z & 15) : 0;
    }

    uint16_t Level::GetLiquid(int x, int y, int z) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        return it == chunks.end() ? 0 : it->second.GetLiquid(x & 15, y, z & 15);
    }

    void Level::SetLiquid(int x, int y, int z, uint16_t id) {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end())
            return;
        if (it->second.GetLiquid(x & 15, y, z & 15) == id)
            return;
        LogBefore(it->first);
        changeCounter++;
        it->second.SetLiquid(x & 15, y, z & 15, id);
        it->second.version++;
        if ((x & 15) == 0 || (x & 15) == 15 || (z & 15) == 0 || (z & 15) == 15)
            it->second.borderVersion++;
        Touch(it->first, it->second);
    }

    uint8_t Level::GetBiome(int x, int y, int z) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        return it == chunks.end() ? Chunk::DEFAULT_BIOME : it->second.GetBiome(x & 15, y, z & 15);
    }

    int Level::FindBlockBelow(int x, int z, int fromY, const std::function<bool(uint16_t)>& accept) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end())
            return Chunk::MIN_Y - 1;
        const Chunk& chunk = it->second;
        const int top = std::min(fromY, Chunk::MIN_Y + Chunk::HEIGHT - 1);
        for (int y = top; y >= Chunk::MIN_Y; y--)
            if (accept(chunk.Get(x & 15, y, z & 15)))
                return y;
        return Chunk::MIN_Y - 1;
    }

    int Level::FindBlockBelowPure(int x, int z, int fromY,
                                  const std::function<bool(uint16_t)>& accept) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end())
            return Chunk::MIN_Y - 1;
        return it->second.FindBlockBelowPure(x & 15, z & 15, fromY, accept);
    }

    void Level::SetBlock(int x, int y, int z, uint16_t id) {
        std::lock_guard lock(mutex);
        SetBlockLocked(x, y, z, id, std::nullopt);
    }

    uint16_t JavaChunkStates::Get(int x, int y, int z) const {
        if ((y >> 4) < bottom || (y >> 4) >= bottom + 24)
            return 0;
        const auto& section = sections[(y >> 4) - bottom];
        return section ? (*section)[((y & 15) * 16 + (z & 15)) * 16 + (x & 15)] : 0;
    }

    uint16_t JavaChunkStates::WireState(int x, int y, int z) const {
        const int index = (y >> 4) - bottom;
        if (index < 0 || index >= static_cast<int>(wireSections.size()) || !wireSections[index])
            return UINT16_MAX;

        return (*wireSections[index])[((y & 15) * 16 + (z & 15)) * 16 + (x & 15)];
    }

    const JavaPiston* JavaChunkStates::PistonAt(int x, int y, int z) const {
        for (const auto& piston : pistons) {
            if (piston.block.position == physics::java1201::PistonCell{x, y, z})
                return &piston;
        }

        return nullptr;
    }

    std::vector<physics::java1201::MovingBlock> Level::AdvanceJavaPistons() {
        std::vector<physics::java1201::MovingBlock> moving;
        std::lock_guard lock(mutex);
        size_t count = 0;
        for (const auto position : activePistons) {
            const auto [x, y, z] = position;
            const auto column = chunks.find({x >> 4, z >> 4});
            if (column == chunks.end() || !column->second.javaStates)
                continue;

            auto& current = column->second.javaStates;
            const auto* piston = current->PistonAt(x, y, z);
            if (!piston)
                continue;

            // The client keeps the tile for five more ticks at full progress.
            if (piston->block.tick >= 7) {
                SetBlockLocked(x, y, z, piston->finalId, piston->finalRaw, piston->block.state);
                continue;
            }

            if (piston->block.tick < 2)
                moving.push_back(piston->block);

            LogBefore(column->first);
            auto next = std::make_shared<JavaChunkStates>(*current);
            const auto index = piston - current->pistons.data();
            ++next->pistons[index].block.tick;
            current = std::move(next);
            activePistons[count++] = position;
        }

        activePistons.resize(count);
        return moving;
    }

    void Level::SetJavaBlock(int x, int y, int z, uint16_t id, uint16_t raw, uint16_t wireState,
                             const JavaPiston* piston) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return;
        std::lock_guard lock(mutex);
        if (y < 0 || y >= 256) {
            auto it = chunks.find({x >> 4, z >> 4});
            if (it == chunks.end() || !it->second.javaStates || it->second.javaStates->bottom != -4)
                return;
        }
        SetBlockLocked(x, y, z, id, raw, wireState, piston);
    }

    void Level::SetJavaAppearance(int x, int y, int z, uint16_t id) {
        if (y < 0 || y >= 256)
            return;
        std::lock_guard lock(mutex);
        auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end() || !it->second.javaStates || it->second.Get(x & 15, y, z & 15) == id)
            return;
        LogBefore(it->first);
        ++changeCounter;
        it->second.Set(x & 15, y, z & 15, id);
        ++it->second.version;
        if ((x & 15) == 0 || (x & 15) == 15 || (z & 15) == 0 || (z & 15) == 15)
            ++it->second.borderVersion;
        Touch(it->first, it->second);
    }

    std::shared_ptr<const JavaChunkStates> Level::JavaStatesSnapshot(int cx, int cz) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        return it == chunks.end() ? nullptr : it->second.javaStates;
    }

    std::optional<uint16_t> Level::GetJavaBlock(int x, int y, int z) const {
        if (!HasJavaStates())
            return std::nullopt;
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end() || !it->second.javaStates)
            return std::nullopt;
        return it->second.javaStates->Get(x, y, z);
    }

    std::optional<int> Level::GetJavaLight(int x, int y, int z) const {
        if (y < -64 || y > 319)
            return std::nullopt;
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end() || !it->second.javaLight)
            return std::nullopt;
        auto index = (y >> 4) - it->second.javaLight->bottom;
        if (index < 0 || index >= 24 || (!it->second.javaLight->authoritative && y > 255))
            return std::nullopt;
        const auto& section = it->second.javaLight->sections[index];
        if (!section)
            return it->second.javaLight->sky ? 15 : 0;
        const uint8_t v = (*section)[static_cast<size_t>(((y & 15) * 16 + (z & 15)) * 16 + (x & 15))];
        return std::max(v & 15, it->second.javaLight->sky ? v >> 4 : 0);
    }

    void Level::SetJavaStates(int cx, int cz, JavaChunkStates states, uint16_t mask, bool full) {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        if (it == chunks.end())
            return;
        if (!full && it->second.javaStates)
            for (int i = 0; i < 16; i++)
                if (!(mask & (1u << i))) {
                    states.sections[i] = it->second.javaStates->sections[i];
                    states.wireSections[i] = it->second.javaStates->wireSections[i];
                }
        LogBefore(it->first);
        it->second.javaStates = std::make_shared<const JavaChunkStates>(std::move(states));
        javaStateEnabled.store(true, std::memory_order_release);
    }

    void Level::SetBlockLocked(int x, int y, int z, uint16_t id, std::optional<uint16_t> raw,
                               uint16_t wireState, const JavaPiston* piston) {
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end())
            return;
        const auto& previous = it->second.javaStates;
        if (raw && !piston && previous && previous->WireState(x, y, z) == wireState &&
            previous->PistonAt(x, y, z))
            return;

        if (raw && (piston || !previous || previous->Get(x, y, z) != *raw ||
                    previous->WireState(x, y, z) != wireState)) {
            LogBefore(it->first);
            auto states = it->second.javaStates ? std::make_shared<JavaChunkStates>(*it->second.javaStates)
                                                : std::make_shared<JavaChunkStates>();
            const int index = (y >> 4) - states->bottom;
            if (index < 0 || index >= static_cast<int>(states->sections.size()))
                return;

            const int cell = ((y & 15) * 16 + (z & 15)) * 16 + (x & 15);
            auto& old = states->sections[index];
            if (!old || (*old)[cell] != *raw) {
                auto section = old ? std::make_shared<JavaChunkStates::Section>(*old)
                                   : std::make_shared<JavaChunkStates::Section>();
                (*section)[cell] = *raw;
                old = std::move(section);
            }

            auto& wire = states->wireSections[index];
            if ((wire && (*wire)[cell] != wireState) || (!wire && wireState != UINT16_MAX)) {
                auto section = std::make_shared<JavaChunkStates::Section>();
                if (wire)
                    *section = *wire;
                else
                    section->fill(UINT16_MAX);

                (*section)[cell] = wireState;
                wire = std::move(section);
            }

            const physics::java1201::PistonCell position{x, y, z};
            std::erase_if(states->pistons, [&](const JavaPiston& active) {
                return active.block.position == position;
            });

            if (piston) {
                states->pistons.push_back(*piston);
                if (std::ranges::find(activePistons, position) == activePistons.end())
                    activePistons.push_back(position);
            }

            it->second.javaStates = std::move(states);
            javaStateEnabled.store(true, std::memory_order_release);
        }
        if (it->second.Get(x & 15, y, z & 15) == id)
            return;
        LogBefore(it->first);
        changeCounter++;
        it->second.Set(x & 15, y, z & 15, id);
        if (it->second.javaLight && !it->second.javaLight->authoritative) {
            // Block changes do not include light arrays in protocol 47. Recompute locally until refreshed.
            for (int dz = -1; dz <= 1; dz++)
                for (int dx = -1; dx <= 1; dx++) {
                    auto other = chunks.find({(x >> 4) + dx, (z >> 4) + dz});
                    if (other == chunks.end() || !other->second.javaLight)
                        continue;
                    if (std::ranges::none_of(other->second.javaLight->sections, [](const auto& section) {
                            return bool(section);
                        }))
                        continue;
                    LogBefore(other->first);
                    auto replacement = std::make_shared<JavaChunkLight>();
                    replacement->sky = other->second.javaLight->sky;
                    other->second.javaLight = std::move(replacement);
                    ++other->second.version;
                    ++other->second.borderVersion;
                    Touch(other->first, other->second);
                }
        }
        it->second.version++;
        if ((x & 15) == 0 || (x & 15) == 15 || (z & 15) == 0 || (z & 15) == 15)
            it->second.borderVersion++;
        Touch(it->first, it->second);
    }

    void Level::CollectOutsideChunks(int cx, int cz, int radius, std::vector<ChunkPos>& out) const {
        std::lock_guard lock(mutex);
        if (loadedBounds.Within(cx, cz, radius))
            return;
        // Refresh from actual membership, including columns the caller will
        // remove afterwards. Until the next scan these bounds may be larger
        // than needed, but never smaller than the live map.
        loadedBounds = {};
        for (const auto& [pos, chunk] : chunks) {
            loadedBounds.Include(pos.x, pos.z);
            if (ChunkBounds::Outside(pos.x, pos.z, cx, cz, radius))
                out.push_back(pos);
        }
    }

    bool Level::RemoveChunk(int cx, int cz) {
        return RemoveChunkIf(cx, cz, 0);
    }

    bool Level::RemoveChunkIf(int cx, int cz, uint64_t incarnation) {
        std::lock_guard lock(mutex);
        const auto found = chunks.find({cx, cz});
        if (found == chunks.end() || (incarnation && found->second.incarnation != incarnation))
            return false;
        LogBefore(found->first);
        if (found->second.lodOnly)
            lodOnlyCount--;
        chunks.erase(found);
        if (chunks.empty())
            loadedBounds = {};
        dirty.push_back({cx, cz});
        changeCounter++;
        return true;
    }

    uint64_t Level::NowMs() {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }

    void Level::TouchNeighbors(int cx, int cz) {
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                const auto it = chunks.find({cx + dx, cz + dz});
                if (it != chunks.end())
                    Touch(it->first, it->second);
            }
    }

    void Level::MarkAllDirty() {
        std::lock_guard lock(mutex);
        for (auto& [pos, chunk] : chunks)
            Touch(pos, chunk);
    }

    void Level::DrainDirty(std::vector<DirtyChunk>& out) {
        std::lock_guard lock(mutex);
        for (const ChunkPos& pos : dirty) {
            const auto it = chunks.find(pos);
            DirtyChunk d;
            d.pos = pos;
            if (it != chunks.end()) {
                it->second.queued = false;
                d.exists = true;
                d.version = it->second.version;
                d.borderVersion = it->second.borderVersion;
                d.streaming = it->second.streaming;
                d.firstSeen = it->second.firstSeen;
                d.readyAt = it->second.readyAt;
                d.lodOnly = it->second.lodOnly;
            }
            out.push_back(d);
        }
        dirty.clear();
    }

    bool Level::PromoteLodOnly(int cx, int cz) {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        if (it == chunks.end())
            return false;
        if (it->second.lodOnly) {
            LogBefore(it->first);
            it->second.lodOnly = false;
            lodOnlyCount--;
            it->second.version++;
            it->second.borderVersion++;
            Touch(it->first, it->second);
            changeCounter++;
        }
        return true;
    }

    bool Level::RemoveLodOnly(int cx, int cz) {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        if (it == chunks.end() || !it->second.lodOnly)
            return false;
        LogBefore(it->first);
        chunks.erase(it);
        if (chunks.empty())
            loadedBounds = {};
        lodOnlyCount--;
        dirty.push_back({cx, cz});
        changeCounter++;
        return true;
    }

    bool Level::EnsureChunk(int cx, int cz, bool streaming, bool lodOnly) {
        std::lock_guard lock(mutex);
        changeCounter++;
        if (chunks.find({cx, cz}) == chunks.end())
            LogBefore({cx, cz});
        const auto [it, inserted] = chunks.try_emplace({cx, cz});
        if (inserted) {
            loadedBounds.Include(cx, cz);
            it->second.lodOnly = lodOnly;
            if (lodOnly)
                lodOnlyCount++;
            static std::atomic<uint64_t> loads{0};
            it->second.incarnation = loads.fetch_add(1, std::memory_order_relaxed) + 1;
            it->second.version = it->second.incarnation << 24;
            it->second.streaming = streaming;
            it->second.firstSeen = NowMs();
            it->second.readyAt = streaming ? 0 : it->second.firstSeen;
            Touch(it->first, it->second);
        }
        return inserted;
    }

    void Level::MarkComplete(int cx, int cz) {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        if (it == chunks.end() || !it->second.streaming)
            return;
        it->second.streaming = false;
        it->second.readyAt = NowMs();
        Touch(it->first, it->second);
        changeCounter++;
    }

    bool Level::HasSectionAt(int x, int y, int z) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({x >> 4, z >> 4});
        return it != chunks.end() && !it->second.lodOnly && it->second.HasSection(y);
    }

    uint64_t Level::AreaVersion(int cx, int cz) const {
        std::lock_guard lock(mutex);
        uint64_t h = 1469598103934665603ull;
        for (int dz = -1; dz <= 1; dz++)
            for (int dx = -1; dx <= 1; dx++) {
                const auto it = chunks.find({cx + dx, cz + dz});
                const uint64_t v = it == chunks.end() ? 0x9e3779b97f4a7c15ull : it->second.version + 1;
                h = (h ^ v) * 1099511628211ull;
            }
        return h;
    }

    bool Level::HasChunk(int cx, int cz) const {
        std::lock_guard lock(mutex);
        return chunks.contains({cx, cz});
    }

    bool Level::ColumnReady(int cx, int cz) const {
        std::lock_guard lock(mutex);
        const auto it = chunks.find({cx, cz});
        return it != chunks.end() && !it->second.streaming && !it->second.lodOnly;
    }

    void Level::SetSubChunk(int cx, int cz, int absSubY, const uint16_t* cells, const uint16_t* liquidCells) {
        if (absSubY < Chunk::MIN_Y / 16 || absSubY >= (Chunk::MIN_Y + Chunk::HEIGHT) / 16)
            return;
        const ChunkWriteTarget target = CaptureChunkWriteTarget(cx, cz);
        if (!target.incarnation)
            return;
        auto prepared = Chunk::PrepareSection(cells, liquidCells);
        SetPreparedSubChunk(cx, cz, absSubY, std::move(prepared), target);
    }

    Level::ChunkWriteTarget Level::CaptureChunkWriteTarget(int cx, int cz) const {
        std::lock_guard lock(mutex);
        const auto found = chunks.find({cx, cz});
        return {IngestGeneration(), found == chunks.end() ? 0 : found->second.incarnation};
    }

    bool Level::SetPreparedSubChunk(int cx, int cz, int absSubY, Chunk::PreparedSection&& prepared,
                                    ChunkWriteTarget target) {
        if (absSubY < Chunk::MIN_Y / 16 || absSubY >= (Chunk::MIN_Y + Chunk::HEIGHT) / 16)
            return false;
        const int section = absSubY - Chunk::MIN_Y / 16;
        std::lock_guard lock(mutex);
        if (target.generation != IngestGeneration())
            return false;
        const auto found = chunks.find({cx, cz});
        if (found == chunks.end() || found->second.incarnation != target.incarnation)
            return false;
        if (found->second.SectionEquals(section, prepared))
            return true;
        LogBefore(found->first);
        changeCounter++;
        Chunk& chunk = found->second;
        chunk.SetSection(section, std::move(prepared));
        chunk.version++;
        chunk.borderVersion++;
        Touch(found->first, chunk);
        return true;
    }

    JavaChunkLight Level::JavaLightSnapshot(int cx, int cz) const {
        std::lock_guard lock(mutex);
        auto it = chunks.find({cx, cz});
        return it != chunks.end() && it->second.javaLight ? *it->second.javaLight : JavaChunkLight{};
    }

    void Level::SetJavaLighting(int cx, int cz, JavaChunkLight light, bool full) {
        std::lock_guard lock(mutex);
        auto found = chunks.find({cx, cz});
        if (found == chunks.end())
            return;
        auto& chunk = found->second;
        if (!full && chunk.javaLight)
            for (size_t i = 0; i < light.sections.size(); i++)
                if (!light.sections[i])
                    light.sections[i] = chunk.javaLight->sections[i];
        LogBefore(found->first);
        chunk.javaLight = std::make_shared<const JavaChunkLight>(std::move(light));
        ++chunk.version;
        ++chunk.borderVersion;
        ++changeCounter;
        TouchNeighbors(cx, cz);
    }

    void Level::SetBiomeSubChunk(int cx, int cz, int absSubY, const uint8_t* cells) {
        const int baseY = absSubY * 16;
        if (baseY < Chunk::MIN_Y || baseY + 16 > Chunk::MIN_Y + Chunk::HEIGHT)
            return;

        std::lock_guard lock(mutex);
        const auto found = chunks.find({cx, cz});
        if (found == chunks.end())
            return;
        if (found->second.BiomeSectionEquals((baseY - Chunk::MIN_Y) >> 4, cells))
            return;
        LogBefore(found->first);
        changeCounter++;
        Chunk& chunk = found->second;
        chunk.SetBiomeSection((baseY - Chunk::MIN_Y) >> 4, cells);
        chunk.version++;
        chunk.borderVersion++;
        Touch(found->first, chunk);
    }
}
