#pragma once
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>

namespace perlin {
    // GPU arena free spans are indexed both by address (coalescing) and size
    // (best fit). Allocation no longer scans a fragmented arena linearly.
    class RangeAllocator {
    public:
        RangeAllocator() = default;
        explicit RangeAllocator(uint32_t capacity) {
            Reset(capacity);
        }

        void Reset(uint32_t capacity) {
            cap = freeTotal = capacity;
            blocks.clear();
            bySize.clear();
            if (cap)
                Insert(0, cap);
        }

        bool Alloc(uint32_t n, uint32_t& off) {
            if (!n) {
                off = 0;
                return true;
            }
            const auto fit = bySize.lower_bound({n, 0});
            if (fit == bySize.end())
                return false;
            const auto [length, start] = *fit;
            off = start;
            bySize.erase(fit);
            blocks.erase(start);
            if (length != n)
                Insert(start + n, length - n);
            freeTotal -= n;
            return true;
        }

        void Free(uint32_t off, uint32_t n) {
            if (!n || off >= cap || n > cap - off)
                return;
            auto next = blocks.lower_bound(off);
            // A duplicate/overlapping free must not corrupt either index.
            if (next != blocks.end() && next->first < off + n)
                return;
            if (next != blocks.begin()) {
                auto prev = std::prev(next);
                if (prev->first + prev->second > off)
                    return;
                if (prev->first + prev->second == off) {
                    off = prev->first;
                    const uint32_t length = prev->second;
                    Erase(prev);
                    freeTotal -= length;
                    n += length;
                }
            }
            if (next != blocks.end() && off + n == next->first) {
                const uint32_t length = next->second;
                Erase(next);
                freeTotal -= length;
                n += length;
            }
            Insert(off, n);
            freeTotal += n;
        }

        uint32_t BestFitSize(uint32_t n) const {
            const auto fit = bySize.lower_bound({n, 0});
            return fit == bySize.end() ? 0 : fit->first;
        }
        uint32_t Capacity() const {
            return cap;
        }
        uint32_t FreeTotal() const {
            return freeTotal;
        }
        std::size_t FreeBlocks() const {
            return blocks.size();
        }
        uint32_t LargestFree() const {
            return bySize.empty() ? 0 : bySize.rbegin()->first;
        }
        bool Unused() const {
            return cap != 0 && freeTotal == cap;
        }

    private:
        void Insert(uint32_t off, uint32_t n) {
            blocks.emplace(off, n);
            bySize.emplace(n, off);
        }
        void Erase(std::map<uint32_t, uint32_t>::iterator it) {
            bySize.erase({it->second, it->first});
            blocks.erase(it);
        }
        uint32_t cap = 0, freeTotal = 0;
        std::map<uint32_t, uint32_t> blocks;
        std::set<std::pair<uint32_t, uint32_t>> bySize;
    };
}
