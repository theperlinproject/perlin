#pragma once

#include <array>
#include <cstddef>

namespace perlin::gpu {
    // Move only slot indices on hits, not the large material keys. Hits keep
    // recurring sets alive even when many one-off textures stream in.
    template <class Key, class Handle, size_t Capacity> class RecentMaterialGroups {
        static_assert(Capacity > 0);

    public:
        RecentMaterialGroups() {
            Clear();
        }

        Handle Find(const Key& key) {
            for (size_t i = 0; i < Capacity; ++i) {
                const auto& entry = entries[order[i]];
                if (entry.handle && entry.key == key) {
                    Promote(i);
                    return entry.handle;
                }
            }
            return {};
        }

        void Remember(const Key& key, Handle handle) {
            if (!handle)
                return;
            size_t i = Capacity - 1;
            for (size_t candidate = 0; candidate < Capacity; ++candidate) {
                if (!entries[order[candidate]].handle) {
                    i = candidate;
                    break;
                }
            }
            entries[order[i]] = {key, handle};
            Promote(i);
        }

        template <class Predicate> void ForgetIf(Predicate uses) {
            for (auto& entry : entries)
                if (entry.handle && uses(entry.key))
                    entry.handle = {};
        }

        void Clear() {
            entries = {};
            for (size_t i = 0; i < Capacity; ++i)
                order[i] = i;
        }

    private:
        void Promote(size_t i) {
            const size_t slot = order[i];
            for (; i > 0; --i)
                order[i] = order[i - 1];
            order[0] = slot;
        }
        struct Entry {
            Key key{};
            Handle handle{};
        };
        std::array<Entry, Capacity> entries{};
        std::array<size_t, Capacity> order{};
    };
}
