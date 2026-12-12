#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

namespace perlin::gpu {
    // Compact live record ranges in their existing order. GPU record offsets
    // change, but vertex/index offsets and material buckets do not.
    template <class Entry, class Record>
    uint32_t CompactRecordRanges(std::span<Entry*> ordered, std::vector<Record>& records) {
        static_assert(std::is_trivially_copyable_v<Record>);
        std::sort(ordered.begin(), ordered.end(), [](const Entry* a, const Entry* b) {
            return a->start < b->start;
        });
        uint32_t next = 0;
        for (Entry* e : ordered) {
            if (!e->size)
                continue;
            if (next != e->start)
                std::memmove(records.data() + next, records.data() + e->start,
                             size_t(e->size) * sizeof(Record));
            e->start = next;
            next += e->size;
        }
        return next;
    }
    constexpr bool ShouldCompactRecords(uint32_t high, uint32_t live, bool explicitTrim) {
        // At least a sizeable absolute saving; avoid repeated compactions on
        // ordinary chunk churn. Explicit contractions can reclaim smaller tables.
        return high > live && (explicitTrim || (high - live >= 4096u && uint64_t(live) * 2 < high));
    }
}
