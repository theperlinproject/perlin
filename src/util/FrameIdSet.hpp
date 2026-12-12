#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include <utility>

namespace perlin {
    // Reusable contiguous hash table for frame-local resource IDs. No node allocation per ID.
    class FrameIdSet {
        std::vector<uint32_t> slots;
        size_t used = 0;
        bool zero = false;
        static uint32_t Hash(uint32_t x) {
            x ^= x >> 16;
            x *= 0x7feb352du;
            x ^= x >> 15;
            x *= 0x846ca68bu;
            return x ^ (x >> 16);
        }
        bool Place(uint32_t id) {
            size_t i = Hash(id) & (slots.size() - 1);
            while (slots[i] && slots[i] != id)
                i = (i + 1) & (slots.size() - 1);
            if (slots[i])
                return false;
            slots[i] = id;
            ++used;
            return true;
        }

    public:
        void Clear() {
            std::fill(slots.begin(), slots.end(), 0u);
            used = 0;
            zero = false;
        }
        bool Insert(uint32_t id) {
            if (!id) {
                const bool fresh = !zero;
                zero = true;
                return fresh;
            }
            if (slots.empty())
                slots.resize(32);
            if (used * 2 >= slots.size()) {
                auto old = std::move(slots);
                slots.assign(old.size() * 2, 0);
                used = 0;
                for (uint32_t x : old)
                    if (x)
                        Place(x);
            }
            return Place(id);
        }
    };
}
