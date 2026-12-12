#pragma once

#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <set>
#include <utility>

namespace perlin {
    // Conservative bounds: removing a key need not shrink the bounds. A stale
    // bound can only cause an extra scan, never suppress a required eviction.
    struct ChunkBounds {
        bool empty = true;
        int minX = 0, maxX = 0, minZ = 0, maxZ = 0;

        void Include(int x, int z) {
            if (empty) {
                empty = false;
                minX = maxX = x;
                minZ = maxZ = z;
            } else {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minZ = std::min(minZ, z);
                maxZ = std::max(maxZ, z);
            }
        }
        static bool Outside(int x, int z, int cx, int cz, int radius) {
            const int64_t dx = int64_t(x) - cx, dz = int64_t(z) - cz;
            return dx < -int64_t(radius) || dx > radius || dz < -int64_t(radius) || dz > radius;
        }
        bool Within(int cx, int cz, int radius) const {
            return empty || (!Outside(minX, minZ, cx, cz, radius) && !Outside(maxX, maxZ, cx, cz, radius));
        }
    };

    // Same membership semantics as the old std::set, with a constant-time
    // rejection of publisher notifications that cannot evict any entries.
    class SeenChunkColumns {
    public:
        using Key = std::pair<int, int>;
        void insert(Key p) {
            keys.insert(p);
            bounds.Include(p.first, p.second);
        }
        bool contains(Key p) const {
            return keys.contains(p);
        }
        std::size_t size() const {
            return keys.size();
        }
        void clear() {
            keys.clear();
            bounds = {};
        }
        void EraseOutside(int cx, int cz, int radius) {
            if (bounds.Within(cx, cz, radius))
                return;
            bounds = {};
            std::erase_if(keys, [&](const Key& p) {
                if (ChunkBounds::Outside(p.first, p.second, cx, cz, radius))
                    return true;
                bounds.Include(p.first, p.second);
                return false;
            });
        }

    private:
        std::set<Key> keys;
        ChunkBounds bounds;
    };
}
