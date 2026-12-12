#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace perlin::nethernet {
    inline constexpr size_t kFragmentSize = 262143;
    // A false result from libdatachannel means queued, not rejected. Let the
    // caller distinguish a thrown transport error from successful buffering.
    template <class Send> bool SendFragments(const std::vector<uint8_t>& data, Send&& send) {
        if (data.empty())
            return true;
        const size_t count = (data.size() - 1) / kFragmentSize + 1;
        if (count > 256)
            return false;
        for (size_t i = 0; i < count; ++i) {
            const size_t offset = i * kFragmentSize;
            send(static_cast<uint8_t>(count - 1 - i), data.data() + offset,
                 std::min(kFragmentSize, data.size() - offset));
        }
        return true;
    }
}
