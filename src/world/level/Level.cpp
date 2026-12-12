#include "world/level/Level.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>

namespace perlin {
    void Cells16::Reset() {
        narrow.reset();
        wide.reset();
        palette.clear();
        palette.shrink_to_fit();
    }

    void Cells16::Fill(uint16_t value) {
        wide.reset();
        narrow = std::make_unique<uint8_t[]>(4096);
        std::memset(narrow.get(), 0, 4096);
        palette.assign(1, value);
    }

    void Cells16::Widen() {
        auto out = std::make_unique<uint16_t[]>(4096);
        for (size_t i = 0; i < 4096; i++)
            out[i] = palette[narrow[i]];
        wide = std::move(out);
        narrow.reset();
        palette.clear();
        palette.shrink_to_fit();
    }

    void Cells16::Set(int cell, uint16_t value) {
        if (Empty())
            Fill(0);
        if (wide) {
            wide[static_cast<size_t>(cell)] = value;
            return;
        }
        const auto it = std::ranges::find(palette, value);
        if (it != palette.end()) {
            narrow[static_cast<size_t>(cell)] = static_cast<uint8_t>(it - palette.begin());
            return;
        }
        if (palette.size() < 256) {
            palette.push_back(value);
            narrow[static_cast<size_t>(cell)] = static_cast<uint8_t>(palette.size() - 1);
            return;
        }
        Widen();
        wide[static_cast<size_t>(cell)] = value;
    }

    void Cells16::Load(const uint16_t* cells) {
        static thread_local std::vector<int16_t> slotOf(65536, -1);
        std::vector<uint16_t> pal;
        pal.reserve(16);
        auto idx = std::make_unique_for_overwrite<uint8_t[]>(4096);
        bool fits = true;
        // Most groups use only IDs already in the palette. A missing slot is -1, so a
        // single sign check covers the group. Replay misses in first-occurrence order.
        constexpr size_t group = 8;
        for (size_t i = 0; i < 4096 && fits; i += group) {
            int combined = 0;
            for (size_t j = i; j < i + group; ++j) {
                const int slot = slotOf[cells[j]];
                combined |= slot;
                idx[j] = static_cast<uint8_t>(slot);
            }
            if (combined >= 0)
                continue;
            for (size_t j = i; j < i + group; ++j) {
                int16_t& slot = slotOf[cells[j]];
                if (slot < 0) {
                    if (pal.size() == 256) {
                        fits = false;
                        break;
                    }
                    slot = static_cast<int16_t>(pal.size());
                    pal.push_back(cells[j]);
                }
                idx[j] = static_cast<uint8_t>(slot);
            }
        }
        for (uint16_t v : pal)
            slotOf[v] = -1;
        if (fits) {
            wide.reset();
            narrow = std::move(idx);
            pal.shrink_to_fit();
            palette = std::move(pal);
            return;
        }
        narrow.reset();
        palette.clear();
        wide = std::make_unique_for_overwrite<uint16_t[]>(4096);
        std::memcpy(wide.get(), cells, 4096 * sizeof(uint16_t));
    }

    void Cells16::CopyOut(int cell, int n, uint16_t* out) const {
        if (wide) {
            std::memcpy(out, wide.get() + cell, static_cast<size_t>(n) * sizeof(uint16_t));
            return;
        }
        const uint8_t* src = narrow.get() + cell;
        const uint16_t* pal = palette.data();
        for (int i = 0; i < n; i++)
            out[i] = pal[src[i]];
    }

    bool Cells16::AllZero(int cell, int n) const {
        for (int i = 0; i < n; i++)
            if (Get(cell + i) != 0)
                return false;
        return true;
    }

    bool Cells16::Equals(const Cells16& other) const {
        if (Empty() || other.Empty())
            return Empty() && other.Empty();
        if (wide && other.wide)
            return std::memcmp(wide.get(), other.wide.get(), 4096 * sizeof(uint16_t)) == 0;
        if (narrow && other.narrow && palette == other.palette)
            return std::memcmp(narrow.get(), other.narrow.get(), 4096) == 0;
        for (int cell = 0; cell < 4096; ++cell)
            if (Get(cell) != other.Get(cell))
                return false;
        return true;
    }

    size_t Cells16::Bytes() const {
        return (narrow ? 4096 + palette.capacity() * sizeof(uint16_t) : 0) + (wide ? 8192 : 0);
    }

    Cells16 Cells16::Clone() const {
        Cells16 c;
        if (narrow) {
            c.narrow = std::make_unique<uint8_t[]>(4096);
            std::memcpy(c.narrow.get(), narrow.get(), 4096);
            c.palette = palette;
        }
        if (wide) {
            c.wide = std::make_unique<uint16_t[]>(4096);
            std::memcpy(c.wide.get(), wide.get(), 4096 * sizeof(uint16_t));
        }
        return c;
    }

    Chunk::Section& Chunk::Ensure(int section) {
        auto& slot = sections[section];
        if (!slot)
            slot = std::make_unique<Section>();
        return *slot;
    }

    Chunk Chunk::Clone() const {
        Chunk c;
        c.javaLight = javaLight;
        c.javaStates = javaStates;
        c.version = version;
        c.borderVersion = borderVersion;
        c.incarnation = incarnation;
        c.streaming = streaming;
        c.readyAt = readyAt;
        c.firstSeen = firstSeen;
        c.queued = false;
        c.lodOnly = lodOnly;
        for (int i = 0; i < SECTION_COUNT; i++) {
            const auto& src = sections[static_cast<size_t>(i)];
            if (!src)
                continue;
            auto dst = std::make_unique<Section>();
            dst->uniform = src->uniform;
            dst->uniformBiome = src->uniformBiome;
            dst->blocks = src->blocks.Clone();
            dst->liquid = src->liquid.Clone();
            if (src->biomes)
                dst->biomes = std::make_unique<std::array<uint8_t, 4096>>(*src->biomes);
            c.sections[static_cast<size_t>(i)] = std::move(dst);
        }
        return c;
    }

    bool Chunk::SectionEquals(int section, const uint16_t* cells, const uint16_t* liquidCells) const {
        const auto& s = sections[static_cast<size_t>(section)];
        if (!s)
            return false;
        bool anyLiquid = false;
        if (liquidCells)
            for (int i = 0; i < 4096 && !anyLiquid; i++)
                anyLiquid = liquidCells[i] != 0;
        if (anyLiquid != !s->liquid.Empty())
            return false;
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++) {
                    const int src = x * 256 + z * 16 + y;
                    const int dst = (y * 16 + z) * 16 + x;
                    if (s->Block(dst) != cells[src])
                        return false;
                    if (anyLiquid && s->liquid.Get(dst) != liquidCells[src])
                        return false;
                }
        return true;
    }

    bool Chunk::BiomeSectionEquals(int section, const uint8_t* cells) const {
        const auto& s = sections[static_cast<size_t>(section)];
        if (!s)
            return false;
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++)
                    if (s->Biome((y * 16 + z) * 16 + x) != cells[x * 256 + z * 16 + y])
                        return false;
        return true;
    }

    size_t Chunk::ApproxBytes() const {
        size_t n = sizeof(Chunk);
        if (javaStates) {
            n += sizeof(JavaChunkStates);
            for (const auto& section : javaStates->wireSections)
                if (section)
                    n += sizeof(JavaChunkStates::Section);

            for (const auto& section : javaStates->sections)
                if (section)
                    n += sizeof(JavaChunkStates::Section);
        }
        for (const auto& s : sections)
            if (s)
                n += sizeof(Section) + s->blocks.Bytes() + s->liquid.Bytes() + (s->biomes ? 4096 : 0);
        return n;
    }

    uint16_t Chunk::Get(int x, int y, int z) const {
        if (!InBounds(x, y, z))
            return 0;
        const auto& s = sections[(y - MIN_Y) >> 4];
        return s ? s->Block(Local(x, y, z)) : 0;
    }

    int Chunk::FindBlockBelowPure(int x, int z, int fromY,
                                  const std::function<bool(uint16_t)>& accept) const {
        // Level supplies local x/z. Retain Get() semantics for other callers.
        int y = std::min(fromY, MIN_Y + HEIGHT - 1);
        if (x < 0 || x >= SIZE || z < 0 || z >= SIZE)
            return y >= MIN_Y && accept(0) ? y : MIN_Y - 1;
        while (y >= MIN_Y) {
            const int section = (y - MIN_Y) >> 4;
            const int bottom = MIN_Y + section * 16;
            const auto& s = sections[section];
            if (!s || s->blocks.Empty()) {
                if (accept(s ? s->uniform : 0))
                    return y;
                y = bottom - 1;
                continue;
            }
            // Read only this column, stepping directly between its cells.
            int cell = Local(x, y, z);
            for (; y >= bottom; --y, cell -= 256)
                if (accept(s->blocks.Get(cell)))
                    return y;
        }
        return MIN_Y - 1;
    }

    void Chunk::Set(int x, int y, int z, uint16_t id) {
        if (!InBounds(x, y, z))
            return;
        const int index = (y - MIN_Y) >> 4;
        if (!sections[index] && id == 0)
            return;
        Ensure(index).SetBlock(Local(x, y, z), id);
    }

    uint16_t Chunk::GetLiquid(int x, int y, int z) const {
        if (!InBounds(x, y, z))
            return 0;
        const auto& s = sections[(y - MIN_Y) >> 4];
        return s && !s->liquid.Empty() ? s->liquid.Get(Local(x, y, z)) : 0;
    }

    void Chunk::SetLiquid(int x, int y, int z, uint16_t id) {
        if (!InBounds(x, y, z))
            return;
        const int index = (y - MIN_Y) >> 4;
        if (!sections[index] && id == 0)
            return;
        Section& s = Ensure(index);
        if (s.liquid.Empty()) {
            if (id == 0)
                return;
            s.liquid.Fill(0);
        }
        s.liquid.Set(Local(x, y, z), id);
    }

    void Chunk::ReadLiquid(int x, int z, int yLo, int yHi, uint16_t* out, size_t stride) const {
        for (int y = yLo; y <= yHi; y++) {
            const auto& s = sections[(y - MIN_Y) >> 4];
            if (s && !s->liquid.Empty())
                out[static_cast<size_t>(y - yLo) * stride] = s->liquid.Get(Local(x, y, z));
        }
    }

    uint8_t Chunk::GetBiome(int x, int y, int z) const {
        if (!InBounds(x, y, z))
            return DEFAULT_BIOME;
        const auto& s = sections[(y - MIN_Y) >> 4];
        return s ? s->Biome(Local(x, y, z)) : DEFAULT_BIOME;
    }

    bool Chunk::YRange(int& lo, int& hi) const {
        bool any = false;
        for (int i = 0; i < SECTION_COUNT; i++) {
            const auto& s = sections[i];
            if (!s)
                continue;
            if (s->blocks.Empty() && s->uniform == 0)
                continue;
            for (int layer = 0; layer < 16; layer++) {
                if (!s->blocks.Empty() && s->blocks.AllZero(layer * 256, 256))
                    continue;
                const int y = MIN_Y + i * 16 + layer;
                if (!any)
                    lo = y;
                hi = y;
                any = true;
            }
        }
        return any;
    }

    void Chunk::ReadColumn(int x, int z, int yLo, int yHi, uint16_t* blocks, uint8_t* biomes,
                           size_t stride) const {
        for (int y = yLo; y <= yHi; y++) {
            const auto& s = sections[(y - MIN_Y) >> 4];
            if (!s)
                continue;
            const int local = Local(x, y, z);
            const size_t out = static_cast<size_t>(y - yLo) * stride;
            blocks[out] = s->Block(local);
            biomes[out] = s->Biome(local);
        }
    }

    void Chunk::CopyRun(int y, int z, int x0, int n, uint16_t* blocks, uint8_t* biomes,
                        uint16_t* liquid) const {
        if (y < MIN_Y || y >= MIN_Y + HEIGHT)
            return;
        const auto& s = sections[(y - MIN_Y) >> 4];
        if (!s)
            return;
        const int local = Local(x0, y, z);
        if (blocks) {
            if (!s->blocks.Empty())
                s->blocks.CopyOut(local, n, blocks);
            else
                std::fill_n(blocks, n, s->uniform);
        }
        if (biomes) {
            if (s->biomes)
                std::memcpy(biomes, s->biomes->data() + local, static_cast<size_t>(n));
            else
                std::memset(biomes, s->uniformBiome, static_cast<size_t>(n));
        }
        if (liquid && !s->liquid.Empty())
            s->liquid.CopyOut(local, n, liquid);
    }

    void Chunk::CopyRows(int y, int z0, int zn, int x0, int n, uint16_t* blocks, size_t zStride) const {
        const auto* s = y >= MIN_Y && y < MIN_Y + HEIGHT ? sections[(y - MIN_Y) >> 4].get() : nullptr;
        if (!s || s->blocks.Empty()) {
            const uint16_t fill = s ? s->uniform : uint16_t(0);
            for (int i = 0; i < zn; i++)
                std::fill_n(blocks + static_cast<size_t>(i) * zStride, n, fill);
            return;
        }
        for (int i = 0; i < zn; i++)
            s->blocks.CopyOut(Local(x0, y, z0 + i), n, blocks + static_cast<size_t>(i) * zStride);
    }

    void Chunk::ReadBlocks(int x, int z, int yLo, int yHi, uint16_t* blocks, size_t stride) const {
        for (int y = yLo; y <= yHi; y++) {
            const auto& s = sections[(y - MIN_Y) >> 4];
            if (s)
                blocks[static_cast<size_t>(y - yLo) * stride] = s->Block(Local(x, y, z));
        }
    }

    Chunk::PreparedSection Chunk::PrepareSection(const uint16_t* cells, const uint16_t* liquidCells) {
        PreparedSection prepared;
        const uint16_t first = cells[0];
        uint16_t local[4096];
        if (std::memcmp(cells, cells + 1, 4095 * sizeof(*cells)) == 0) {
            prepared.uniform = first;
        } else {
            for (int x = 0; x < 16; x++)
                for (int z = 0; z < 16; z++)
                    for (int y = 0; y < 16; y++)
                        local[(y * 16 + z) * 16 + x] = cells[x * 256 + z * 16 + y];
            prepared.blocks.Load(local);
        }
        bool any = false;
        if (liquidCells)
            for (int i = 0; i < 4096 && !any; i++)
                any = liquidCells[i] != 0;
        if (!any) {
            return prepared;
        }
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++)
                    local[(y * 16 + z) * 16 + x] = liquidCells[x * 256 + z * 16 + y];
        prepared.liquid.Load(local);
        return prepared;
    }

    void Chunk::SetSection(int section, const uint16_t* cells, const uint16_t* liquidCells) {
        SetSection(section, PrepareSection(cells, liquidCells));
    }

    void Chunk::SetSection(int section, PreparedSection&& prepared) {
        Section& s = Ensure(section);
        s.blocks = std::move(prepared.blocks);
        s.liquid = std::move(prepared.liquid);
        s.uniform = prepared.uniform;
    }

    bool Chunk::SectionEquals(int section, const PreparedSection& prepared) const {
        const auto& stored = sections[static_cast<size_t>(section)];
        if (!stored || !stored->liquid.Equals(prepared.liquid))
            return false;
        if (stored->blocks.Empty() && prepared.blocks.Empty())
            return stored->uniform == prepared.uniform;
        if (!stored->blocks.Empty() && !prepared.blocks.Empty())
            return stored->blocks.Equals(prepared.blocks);
        for (int cell = 0; cell < 4096; ++cell) {
            const uint16_t value = prepared.blocks.Empty() ? prepared.uniform : prepared.blocks.Get(cell);
            if (stored->Block(cell) != value)
                return false;
        }
        return true;
    }

    void Chunk::SetBiomeSection(int section, const uint8_t* cells) {
        Section& s = Ensure(section);
        const uint8_t first = cells[0];
        if (std::all_of(cells, cells + 4096, [first](uint8_t v) { return v == first; })) {
            s.biomes.reset();
            s.uniformBiome = first;
            return;
        }
        if (!s.biomes)
            s.biomes = std::make_unique<std::array<uint8_t, 4096>>();
        for (int x = 0; x < 16; x++)
            for (int z = 0; z < 16; z++)
                for (int y = 0; y < 16; y++)
                    (*s.biomes)[static_cast<size_t>((y * 16 + z) * 16 + x)] = cells[x * 256 + z * 16 + y];
    }

    void Level::Clear() {
        std::lock_guard lock(mutex);
        ingestGeneration.fetch_add(1, std::memory_order_release);
        changeCounter++;
        clearCounter++;
        chunks.clear();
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

    void Level::SetJavaBlock(int x, int y, int z, uint16_t id, uint16_t raw, uint16_t wireState) {
        if (y < Chunk::MIN_Y || y >= Chunk::MIN_Y + Chunk::HEIGHT)
            return;
        std::lock_guard lock(mutex);
        if (y < 0 || y >= 256) {
            auto it = chunks.find({x >> 4, z >> 4});
            if (it == chunks.end() || !it->second.javaStates || it->second.javaStates->bottom != -4)
                return;
        }
        SetBlockLocked(x, y, z, id, raw, wireState);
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
                               uint16_t wireState) {
        const auto it = chunks.find({x >> 4, z >> 4});
        if (it == chunks.end())
            return;
        const auto& previous = it->second.javaStates;
        if (raw && (!previous || previous->Get(x, y, z) != *raw ||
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
            if (wire || wireState != UINT16_MAX) {
                auto section = std::make_shared<JavaChunkStates::Section>();
                if (wire)
                    *section = *wire;
                else
                    section->fill(UINT16_MAX);

                (*section)[cell] = wireState;
                wire = std::move(section);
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
                    if (std::ranges::none_of(other->second.javaLight->sections,
                                             [](const auto& section) { return bool(section); }))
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
