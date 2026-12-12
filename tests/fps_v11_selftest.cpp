#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/level/Level.hpp"
#include "world/level/chunk/ChunkLoadOrder.hpp"
#include "client/systems/multiplayer/InventorySnapshots.hpp"
#include "util/SnapshotCache.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <iostream>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace perlin;
using Key = std::pair<int, int>;
using Clock = std::chrono::steady_clock;
static std::set<Key> OutsideReference(const std::set<Key>& keys, int x, int z, int r) {
    std::set<Key> out;
    for (auto p : keys) {
        auto dx = int64_t(p.first) - x, dz = int64_t(p.second) - z;
        if (dx < -int64_t(r) || dx > r || dz < -int64_t(r) || dz > r)
            out.insert(p);
    }
    return out;
}
static void Compare(Level& level, const std::set<Key>& keys, int x, int z, int r) {
    std::vector<ChunkPos> out;
    level.CollectOutsideChunks(x, z, r, out);
    std::set<Key> actual;
    for (auto p : out)
        actual.emplace(p.x, p.z);
    assert(actual.size() == out.size());
    assert(actual == OutsideReference(keys, x, z, r));
}
struct Item {
    std::string name;
    int count = 0, aux = 0;
    std::vector<std::string> lore;
    std::vector<std::pair<int, int>> enchants;
    bool operator==(const Item&) const = default;
};
struct Inventory {
    Item hotbar[9], main[27], offhand, armor[4], craft[4], work[9], output, cursor, horse[17], chest[54];
    int selected = 0;
};
struct Row {
    std::string name;
    int score = 0, order = 0;
    bool operator==(const Row&) const = default;
};
int main() {
    std::mt19937 rng(0x12341234);
    Level level;
    SeenChunkColumns seen;
    ChunkLoadOrder order;
    std::set<Key> keys;
    std::map<Key, ChunkLoadOrder::Ticket> tickets;
    int prunes = 0;
    for (int i = 0; i < 30000; ++i) {
        Key p{int(rng() % 81) - 40, int(rng() % 81) - 40};
        switch (rng() % 7) {
        case 0:
        case 1:
        case 2:
            keys.insert(p);
            level.EnsureChunk(p.first, p.second);
            seen.insert(p);
            tickets[p] = order.BeginColumn(p.first, p.second);
            break;
        case 3: {
            // A repeated packet may introduce an outlying column after a
            // previous successful pruning; insertion must widen all bounds.
            int x = int(rng() % 21) - 10, z = int(rng() % 21) - 10, r = int(rng() % 41);
            auto outside = OutsideReference(keys, x, z, r);
            Compare(level, keys, x, z, r);
            for (auto q : outside) {
                level.RemoveChunk(q.first, q.second);
                keys.erase(q);
            }
            seen.EraseOutside(x, z, r);
            order.ForgetOutside(x, z, r);
            assert(seen.size() == keys.size());
            for (const auto& [k, t] : tickets) {
                assert(seen.contains(k) == keys.contains(k));
                assert(order.CurrentColumn(t) == keys.contains(k));
            }
            for (int j = 0; j < 3; ++j) {
                Compare(level, keys, x, z, r);
                seen.EraseOutside(x, z, r);
                order.ForgetOutside(x, z, r);
            }
            ++prunes;
            break;
        }
        case 4: {
            // Generic erasure must not underestimate remaining bounds.
            level.RemoveChunk(p.first, p.second);
            // Only Level is independently edited; sync the test's remaining containers.
            if (keys.erase(p)) {
                order.ForgetColumn(p.first, p.second);
                seen.clear();
                for (auto k : keys)
                    seen.insert(k);
            }
            break;
        }
        case 5:
            Compare(level, keys, 0, 0, 12);
            break;
        default:
            if (i % 173 == 0) {
                level.Clear();
                keys.clear();
                seen.clear();
                order.Synchronize(level.IngestGeneration());
                for (auto& [k, t] : tickets)
                    assert(!order.CurrentColumn(t));
            }
            break;
        }
    }
    // Move, undo, and removal of LOD-only chunks are separate membership paths.
    Level moved;
    moved.TakeFrom(level);
    Compare(moved, keys, 0, 0, 0);
    Compare(level, {}, 0, 0, 0);
    Level rewind;
    rewind.EnsureChunk(-20, 30);
    rewind.EnableUndo(1 << 20);
    rewind.SetEpoch(1);
    rewind.RemoveChunk(-20, 30);
    assert(rewind.RewindTo(1));
    Compare(rewind, {{-20, 30}}, 0, 0, 5);
    rewind.EnsureChunk(50, -50, true, true);
    assert(rewind.RemoveLodOnly(50, -50));
    Compare(rewind, {{-20, 30}}, 0, 0, 5);
    Level extreme;
    extreme.EnsureChunk(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    Compare(extreme, {{std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}}, 0, 0, 100);

    Inventory inv;
    auto item = [&] {
        return Item{"minecraft:custom_item_" + std::to_string(rng()),
                    int(rng() % 64),
                    int(rng() % 100),
                    {"some long item lore for a test", "more metadata"},
                    {{1, 3}, {2, 5}}};
    };
    for (int i = 0; i < 20000; ++i) {
        inv.hotbar[rng() % 9] = item();
        inv.armor[rng() % 4] = item();
        inv.offhand = item();
        inv.main[rng() % 27] = item();
        inv.chest[rng() % 54] = item();
        inv.selected = int(rng() % 9);
        const auto snapshot = CopyEquipment<Item>(inv);
        auto armor = CopyArmor<Item>(inv);
        assert(std::equal(snapshot.hotbar.begin(), snapshot.hotbar.end(), inv.hotbar));
        assert(std::equal(snapshot.armor.begin(), snapshot.armor.end(), inv.armor));
        assert(std::equal(armor.begin(), armor.end(), inv.armor));
        assert(snapshot.offhand == inv.offhand && snapshot.selected == inv.selected);
    }
    SnapshotCache<std::vector<Row>> cache;
    std::vector<Row> rows;
    int builds = 0;
    auto build = [&] {
        ++builds;
        auto result = rows;
        std::stable_sort(result.begin(), result.end(), [](auto& a, auto& b) {
            return a.score != b.score ? a.score > b.score : a.order < b.order;
        });
        if (result.size() > 15)
            result.resize(15);
        return result;
    };
    for (int i = 0; i < 2000; ++i) {
        auto old = cache.Get(build);
        auto oldRows = *old;
        rows.push_back({"scoreboard entry " + std::to_string(i), int(rng() % 12), i});
        cache.Invalidate();
        auto next = cache.Get(build);
        int before = builds;
        for (int j = 0; j < 100; ++j)
            assert(cache.Get(build) == next);
        assert(builds == before && *old == oldRows);
        assert(*next == build());
    }
    // Benchmark the exact production Level pruning entry point vs the former
    // locked full scan in a loaded stationary square. Not a gameplay FPS test.
    Level stationary;
    for (int x = -10; x <= 10; ++x)
        for (int z = -10; z <= 10; ++z)
            stationary.EnsureChunk(x, z);
    const int repetitions = 100000;
    std::vector<ChunkPos> found;
    const auto before = Clock::now();
    for (int i = 0; i < repetitions; ++i) {
        std::lock_guard lock(stationary.mutex);
        for (const auto& entry : stationary.chunks)
            if (ChunkBounds::Outside(entry.first.x, entry.first.z, i % 2, 0, 12))
                found.push_back(entry.first);
    }
    const auto middle = Clock::now();
    for (int i = 0; i < repetitions; ++i)
        stationary.CollectOutsideChunks(i % 2, 0, 12, found);
    const auto after = Clock::now();
    assert(found.empty());
    auto ms = [](auto a, auto b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    std::cout << "publisher differential prunes=" << prunes
              << "; 30000 world operations; 20000 equipment snapshots; 200000 cache hits\n";
    std::cout << "441 loaded columns, " << repetitions << " no-eviction checks: full scan "
              << ms(before, middle) << " ms; bounds " << ms(middle, after) << " ms\n";
}
