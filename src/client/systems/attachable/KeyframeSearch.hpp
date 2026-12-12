#pragma once

#include <algorithm>
#include <cstddef>
#include <span>

namespace perlin::attachable {
    // Caller has checked the first/last key. Find the last key at or before
    // time, keeping the original last-duplicate semantics. NaN time used to
    // select key zero, because every <= comparison was false.
    template <class Key>
    size_t KeyframeInterval(std::span<const Key> keys, float time, bool orderedFinite = true) noexcept {
        if (!orderedFinite || keys.size() < 16 || !(time >= keys.front().time)) {
            size_t i = 0;
            while (i + 1 < keys.size() && keys[i + 1].time <= time)
                ++i;
            return i;
        }
        const auto it = std::upper_bound(keys.begin() + 1, keys.end() - 1, time, [](float t, const Key& key) {
            return t < key.time;
        });
        return static_cast<size_t>(it - keys.begin() - 1);
    }
}
