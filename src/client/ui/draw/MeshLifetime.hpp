#pragma once
#include "client/ui/draw/Canvas.hpp"
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace perlin::ui::draw {
    template <class Release> void ReleaseMeshes(std::vector<Batch>& batches, Release release) {
        for (auto& batch : batches) {
            if (batch.mesh)
                release(batch.mesh);
            batch.mesh = 0;
        }
    }

    inline bool SameGeometry(const Batch& a, const Batch& b) {
        return a.vertices.size() == b.vertices.size() && a.indices == b.indices &&
               (a.vertices.empty() ||
                std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(UiVertex)) == 0);
    }

    inline uint64_t GeometryHash(const Batch& batch) {
        // Word fingerprint is only a lookup accelerator; equality is always
        // checked byte-for-byte before transferring GPU ownership.
        uint64_t hash = 14695981039346656037ull;
        auto bytes = [&](const void* data, size_t size) {
            const auto* p = static_cast<const unsigned char*>(data);
            while (size >= 8) {
                uint64_t word;
                std::memcpy(&word, p, sizeof(word));
                hash = (hash ^ word) * 1099511628211ull;
                hash ^= hash >> 32;
                p += 8;
                size -= 8;
            }
            while (size--) {
                hash ^= *p++;
                hash *= 1099511628211ull;
            }
        };
        const size_t counts[] = {batch.vertices.size(), batch.indices.size()};
        bytes(counts, sizeof(counts));
        bytes(batch.vertices.data(), batch.vertices.size() * sizeof(UiVertex));
        bytes(batch.indices.data(), batch.indices.size() * sizeof(uint32_t));
        return hash;
    }

    // A mesh owns geometry, not texture/scissor/layer state. First match stable
    // positions cheaply, then match moved batches (e.g. inserted hover artwork).
    // Each old handle is consumed once even if multiple batches share geometry.
    template <class Release>
    void ReconcileMeshes(std::vector<Batch>& previous, std::vector<Batch>& next, Release release) {
        for (size_t i = 0; i < std::min(previous.size(), next.size()); ++i) {
            auto& a = previous[i];
            auto& b = next[i];
            if (a.mesh && !b.mesh && SameGeometry(a, b)) {
                b.mesh = a.mesh;
                a.mesh = 0;
            }
        }
        if (std::ranges::any_of(previous,
                                [](const Batch& b) {
                                    return b.mesh != 0;
                                }) &&
            std::ranges::any_of(next, [](const Batch& b) {
                return !b.mesh && !b.vertices.empty() && !b.indices.empty();
            })) {
            std::unordered_multimap<uint64_t, size_t> candidates;
            for (size_t i = 0; i < previous.size(); ++i)
                if (previous[i].mesh)
                    candidates.emplace(GeometryHash(previous[i]), i);
            for (auto& b : next) {
                if (b.mesh || b.vertices.empty() || b.indices.empty())
                    continue;
                const auto [begin, end] = candidates.equal_range(GeometryHash(b));
                for (auto it = begin; it != end; ++it) {
                    auto& a = previous[it->second];
                    if (!SameGeometry(a, b))
                        continue;
                    b.mesh = a.mesh;
                    a.mesh = 0;
                    candidates.erase(it);
                    break;
                }
                if (candidates.empty())
                    break;
            }
        }
        ReleaseMeshes(previous, release);
    }
}
