#include "client/systems/renderer/LightBandCache.hpp"

#include "world/level/lighting/LightStore.hpp"

namespace perlin {
    uint8_t LightBandCache::At(Level& level, int bx, int by, int bz, TimePoint now) {
        const uint64_t currentGeneration = registry.Generation();
        if (owner != &level || bands.size() > 2048 || lightGeneration != currentGeneration) {
            lightGeneration = currentGeneration;
            bands.clear();
            owner = &level;
        }
        if (now != budgetFrame) {
            budgetFrame = now;
            budget = 2;
        }
        const int cx = bx >> 4, cz = bz >> 4, band = by >> 4;
        const uint64_t key = (static_cast<uint64_t>(cx & 0xFFFFF) << 28) |
                             (static_cast<uint64_t>(cz & 0xFFFFF) << 8) |
                             static_cast<uint64_t>((band + 128) & 0xFF);
        Band& b = bands[key];
        const auto age = now - b.at;
        const bool fresh = b.at == TimePoint{};
        const uint64_t counter = level.changeCounter.load(std::memory_order_relaxed);
        if (fresh && budget <= 0)
            return 0xF0;
        if (!fresh && counter != b.counter && age > std::chrono::milliseconds(400)) {
            const uint64_t area = level.AreaVersion(cx, cz);
            if (area == b.area) {
                b.counter = counter;
                b.at = now;
            }
        }
        if (fresh || (budget > 0 && ((counter != b.counter && age > std::chrono::milliseconds(400)) ||
                                     age > std::chrono::seconds(20)))) {
            budget--;
            const uint64_t area = level.AreaVersion(cx, cz);
            std::shared_lock lock(level.mutex, std::try_to_lock);
            // Never wait for the store either: a mesh worker can hold it for a whole relight.
            std::unique_lock<std::mutex> storeLock;
            if (lock.owns_lock()) {
                LightStore& store = LightStore::For(level, registry);
                storeLock = std::unique_lock(store.storeMutex, std::try_to_lock);
                if (!storeLock.owns_lock())
                    lock.unlock();
            }
            if (lock.owns_lock()) {
                LightStore& store = LightStore::For(level, registry);
                const bool relightHere = fresh || !deferRelight ||
                                         (b.staleSince != TimePoint{} && now - b.staleSince >= kMaxDeferred);
                bool current = true;
                if (relightHere)
                    store.ExtractHeld(level, {cx, cz}, band * 16 - 8, band * 16 + 23, b.lit);
                else
                    current = store.ExtractLitOnlyHeld(level, {cx, cz}, band * 16 - 8, band * 16 + 23, b.lit);
                storeLock.unlock();
                lock.unlock();
                b.at = now;
                if (current) {
                    b.counter = counter;
                    b.area = area;
                    b.staleSince = {};
                } else if (b.staleSince == TimePoint{}) {
                    // Keep the old counter and area version: the band is looked at again after the
                    // usual debounce, and the unchanged-area shortcut cannot mark it current.
                    b.staleSince = now;
                }
            } else if (fresh) {
                return 0xF0;
            }
        }
        return b.lit.At(bx & 15, by, bz & 15);
    }
}
