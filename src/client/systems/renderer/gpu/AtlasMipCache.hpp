#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <list>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin::gpu {
    using TileMips = std::vector<std::vector<uint8_t>>;

    // Budget the generated mip payloads, rather than a fixed number of frames.
    // HD packs otherwise retain hundreds of MiB after an animation has played.
    // Oversized single entries use a temporary result instead of evicting the
    // entire working set. Returned references live until the next cache call.
    class AnimatedMipCache {
    public:
        explicit AnimatedMipCache(size_t budget = 32u << 20, size_t maxEntries = 4096)
            : budget_(budget), maxEntries_(maxEntries) {}
        AnimatedMipCache(const AnimatedMipCache&) = delete;
        AnimatedMipCache& operator=(const AnimatedMipCache&) = delete;
        template <class Build> const TileMips& Get(uint64_t key, Build&& build) {
            if (!scratch_.empty())
                TileMips{}.swap(scratch_);
            const auto hit = entries_.find(key);
            if (hit != entries_.end()) {
                order_.splice(order_.begin(), order_, hit->second.position);
                return hit->second.mips;
            }
            TileMips mips = build();
            const size_t bytes = Payload(mips);
            if (!maxEntries_ || bytes > budget_) {
                scratch_ = std::move(mips);
                return scratch_;
            }
            while (!order_.empty() && (bytes > budget_ - used_ || entries_.size() >= maxEntries_)) {
                const auto old = entries_.find(order_.back());
                used_ -= old->second.bytes;
                entries_.erase(old);
                order_.pop_back();
            }
            order_.push_front(key);
            const auto it = entries_.emplace(key, Entry{std::move(mips), bytes, order_.begin()}).first;
            used_ += bytes;
            return it->second.mips;
        }
        const TileMips* Find(uint64_t key) const {
            const auto it = entries_.find(key);
            return it == entries_.end() ? nullptr : &it->second.mips;
        }
        void clear() {
            entries_.clear();
            order_.clear();
            TileMips{}.swap(scratch_);
            used_ = 0;
        }
        size_t bytes() const {
            return used_;
        }
        size_t size() const {
            return entries_.size();
        }
        static size_t Payload(const TileMips& mips) {
            size_t total = mips.capacity() * sizeof(TileMips::value_type);
            for (const auto& mip : mips)
                total += mip.capacity();
            return total;
        }

    private:
        struct Entry {
            TileMips mips;
            size_t bytes;
            std::list<uint64_t>::iterator position;
        };
        size_t budget_, maxEntries_, used_ = 0;
        std::list<uint64_t> order_;
        std::unordered_map<uint64_t, Entry> entries_;
        TileMips scratch_;
    };

    // Includes the trailing bytes for odd-sized tiles, which the former word
    // hash silently ignored. Hash is a cache fingerprint, not a security hash.
    inline uint64_t TileMipKey(const uint8_t* rgba, size_t bytes, uint32_t tileSize) {
        uint64_t key = 1469598103934665603ull ^ tileSize;
        size_t i = 0;
        for (; bytes - i >= 8; i += 8) {
            uint64_t word;
            std::memcpy(&word, rgba + i, 8);
            key = (key ^ word) * 1099511628211ull;
            key ^= key >> 29;
        }
        for (; i < bytes; ++i)
            key = (key ^ rgba[i]) * 1099511628211ull;
        return key;
    }

    struct MipRect {
        uint32_t x, y, width, height;
        explicit operator bool() const {
            return width && height;
        }
    };

    // A single rectangular upload is sufficient to reproduce the new mip.
    // Keep one copy per changed mip; a fully changed image exits as soon as
    // both horizontal edges are known instead of inspecting every pixel.
    inline MipRect ChangedRgbaRect(std::span<const uint8_t> before, std::span<const uint8_t> after,
                                   uint32_t width, uint32_t height) {
        const size_t pitch = size_t{width} * 4;
        if (!width || !height || before.size() != after.size() || after.size() != pitch * height)
            return {0, 0, width, height};
        if (std::memcmp(before.data(), after.data(), after.size()) == 0)
            return {};
        const auto sameRow = [&](uint32_t y) {
            return std::memcmp(before.data() + size_t{y} * pitch, after.data() + size_t{y} * pitch, pitch) ==
                   0;
        };
        uint32_t top = 0, bottom = height;
        while (top < bottom && sameRow(top))
            ++top;
        while (bottom > top && sameRow(bottom - 1))
            --bottom;
        uint32_t left = width, right = 0;
        for (uint32_t y = top; y < bottom && (left || right < width); ++y) {
            const auto* a = before.data() + size_t{y} * pitch;
            const auto* b = after.data() + size_t{y} * pitch;
            for (uint32_t x = 0; x < left; ++x) {
                if (std::memcmp(a + size_t{x} * 4, b + size_t{x} * 4, 4) != 0) {
                    left = x;
                    break;
                }
            }
            for (uint32_t x = width; x > right; --x) {
                if (std::memcmp(a + size_t{x - 1} * 4, b + size_t{x - 1} * 4, 4) != 0) {
                    right = x;
                    break;
                }
            }
        }
        return {left, top, right - left, bottom - top};
    }

    // Bound temporary mip chains (not the GPU atlas or upload staging).
    // 2x base size is a conservative upper bound for a complete mip chain.
    inline size_t MipBatchSize(size_t tileBytes, size_t count, size_t budget = 8u << 20) {
        if (!tileBytes || !count)
            return 0;
        return std::min(count, std::max<size_t>(1, budget / 2 / tileBytes));
    }
}
