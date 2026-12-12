#pragma once
#include <array>
#include <cstddef>
#include <vector>
#include <utility>
#include <cstdint>
#include <cstring>
#include <span>
#include <algorithm>
#include <cmath>
#include <limits>

namespace perlin::gpu {
    // Small exact-key cache for hot descriptor sets. Never owns GPU resources;
    // invalidate with the owning cache. Most recently used first, no heap allocation.
    template <class Key, class Value, std::size_t Count = 4> class PackRecent {
        static_assert(Count > 0);
        struct Entry {
            Key key{};
            Value value{};
        };
        std::array<Entry, Count> entries{};
        std::size_t used = 0;

    public:
        void clear() {
            used = 0;
        }
        bool get(const Key& key, Value& value) {
            for (std::size_t i = 0; i < used; ++i) {
                if (!(entries[i].key == key))
                    continue;
                value = entries[i].value;
                if (i) {
                    auto hit = std::move(entries[i]);
                    for (; i > 0; --i)
                        entries[i] = std::move(entries[i - 1]);
                    entries[0] = std::move(hit);
                }
                return true;
            }
            return false;
        }
        void put(const Key& key, Value value) {
            for (std::size_t i = 0; i < used; ++i) {
                if (entries[i].key == key) {
                    entries[i].value = value;
                    Value ignored{};
                    get(key, ignored);
                    return;
                }
            }
            if (used < Count)
                ++used;
            for (std::size_t i = used - 1; i > 0; --i)
                entries[i] = std::move(entries[i - 1]);
            entries[0] = {key, value};
        }
    };

    // Exact-byte uniform reuse within one GPU frame. Ring offsets never survive
    // a frame change. Only small register blocks participate; no hash collision
    // can substitute the wrong draw constants (including NaNs and signed zero).
    template <class Slice, std::size_t Count = 4, std::size_t MaxFloats = 256> class PackUniformReuse {
        struct Entry {
            std::array<float, MaxFloats> regs{};
            std::size_t size = 0;
            Slice slice{};
        };
        std::array<Entry, Count> entries{};
        std::size_t next = 0, used = 0;
        uint64_t frame = 0;

    public:
        void clear() {
            next = used = 0;
        }
        bool get(uint64_t frameId, std::span<const float> regs, Slice& out) {
            if (frame != frameId) {
                clear();
                frame = frameId;
            }
            if (regs.empty() || regs.size() > MaxFloats)
                return false;
            for (std::size_t n = 0; n < used; ++n) {
                const auto& e = entries[(next + Count - 1 - n) % Count];
                if (e.size == regs.size() &&
                    std::memcmp(e.regs.data(), regs.data(), regs.size_bytes()) == 0) {
                    out = e.slice;
                    return true;
                }
            }
            return false;
        }
        void put(uint64_t frameId, std::span<const float> regs, Slice slice) {
            if (frame != frameId) {
                clear();
                frame = frameId;
            }
            if (regs.empty() || regs.size() > MaxFloats)
                return;
            auto& e = entries[next];
            std::memcpy(e.regs.data(), regs.data(), regs.size_bytes());
            e.size = regs.size();
            e.slice = slice;
            next = (next + 1) % Count;
            if (used < Count)
                ++used;
        }
    };

    // Plane support of an AABB replaces eight clip-space corner transforms.
    // Retain boxes near a plane (or with invalid input), never falsely cull them.
    inline bool PackBoxOutside(const std::array<double, 4>& plane, const std::array<float, 3>& lo,
                               const std::array<float, 3>& hi) {
        double maximum = plane[3];
        double magnitude = std::abs(plane[3]);
        for (std::size_t i = 0; i < 3; ++i) {
            const double a = plane[i] * lo[i], b = plane[i] * hi[i];
            if (!std::isfinite(a) || !std::isfinite(b))
                return false;
            maximum += std::max(a, b);
            magnitude += std::max(std::abs(a), std::abs(b));
        }
        return std::isfinite(maximum) &&
               maximum < -std::max(1.0e-6, magnitude * 8.0 * std::numeric_limits<float>::epsilon());
    }

    constexpr bool PackNeedsClear(bool clearEveryFrame, bool undefined) {
        return clearEveryFrame || undefined;
    }

    // Repeated sampler slots often alias the same white/default texture.
    // A read-only transition is needed once per handle, not once per sampler.
    template <class Transition, class Handle, class State>
    void AppendPackRead(std::vector<Transition>& reads, Handle texture, State state) {
        for (const auto& entry : reads)
            if (entry.texture == texture && entry.to == state)
                return;
        reads.push_back({texture, state});
    }

    template <class Draw, std::size_t Count>
    void BucketPackDraws(const std::vector<Draw>& draws,
                         std::array<std::vector<std::size_t>, Count>& buckets) {
        for (auto& bucket : buckets)
            bucket.clear();
        for (std::size_t i = 0; i < draws.size(); ++i) {
            const auto kind = static_cast<std::size_t>(draws[i].kind);
            if (draws[i].count && kind < Count)
                buckets[kind].push_back(i);
        }
    }
}
