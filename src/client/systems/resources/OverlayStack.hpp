#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace perlin {
    // Incremental loading is valid only if the old ordered stack is a prefix.
    // Equal pack counts do not mean equal identities or versions.
    inline bool CanAppendOverlayStack(const std::vector<std::string>& previous,
                                      const std::vector<std::string>& next) {
        return next.size() >= previous.size() && std::equal(previous.begin(), previous.end(), next.begin());
    }
}
