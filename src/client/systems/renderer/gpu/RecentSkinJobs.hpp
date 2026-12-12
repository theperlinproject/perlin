#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <cstring>
#include <algorithm>
#include <vector>

namespace perlin::gpu {
    // Bounded per-model MRU of exact matches. No hashing of all bone matrices,
    // no approximate pose matching and no cross-frame GPU buffer references.
    struct RecentSkinJobs {
        static constexpr uint32_t missing = std::numeric_limits<uint32_t>::max();
        uint64_t frame = 0;
        std::array<uint32_t, 4> jobs{missing, missing, missing, missing};
        void Reset(uint64_t now) {
            if (frame != now) {
                frame = now;
                jobs.fill(missing);
            }
        }
        void Touch(uint32_t job) {
            for (size_t i = 0; i < jobs.size(); ++i) {
                if (jobs[i] == job) {
                    for (; i > 0; --i)
                        jobs[i] = jobs[i - 1];
                    jobs[0] = job;
                    return;
                }
            }
            for (size_t i = jobs.size() - 1; i > 0; --i)
                jobs[i] = jobs[i - 1];
            jobs[0] = job;
        }
        template <class Equal> uint32_t Find(size_t count, Equal equal) {
            for (uint32_t job : jobs)
                if (job < count && equal(job)) {
                    Touch(job);
                    return job;
                }
            return missing;
        }
    };

    // Keep exact input bytes in ordinary CPU memory: reading a mapped DX12
    // upload heap for comparisons can be particularly expensive.
    class SkinPoseBytes {
    public:
        void Reset() noexcept {
            bytes.clear();
            lastSize = 0;
        }
        size_t Append(const void* data, size_t count) {
            const size_t offset = bytes.size();
            if (!count)
                return offset;
            // Adjacent entities frequently share a static pose. Keep one
            // immutable copy; all referencing jobs retain the same bytes.
            if (count == lastSize && Matches(offset - lastSize, data, count))
                return offset - lastSize;
            const auto* first = static_cast<const uint8_t*>(data);
            bytes.insert(bytes.end(), first, first + count);
            lastSize = count;
            return offset;
        }
        bool Matches(size_t offset, const void* data, size_t count) const noexcept {
            return data && count && offset <= bytes.size() && count <= bytes.size() - offset &&
                   std::memcmp(bytes.data() + offset, data, count) == 0;
        }
        void Swap(SkinPoseBytes& other) noexcept {
            bytes.swap(other.bytes);
            std::swap(lastSize, other.lastSize);
        }

    private:
        std::vector<uint8_t> bytes;
        size_t lastSize = 0;
    };

    template <class Slice, size_t Capacity = 8> class RecentBonePalettes {
        static_assert(Capacity > 0);

    public:
        struct Entry {
            Slice slice{};
            size_t offset = 0, bytes = 0;
        };
        void Reset() noexcept {
            entries = {};
        }
        Entry Find(const SkinPoseBytes& poses, const void* bones, size_t bytes) noexcept {
            for (size_t i = 0; i < entries.size(); ++i) {
                const Entry entry = entries[i];
                if (entry.bytes != bytes || !entry.slice.data || !poses.Matches(entry.offset, bones, bytes))
                    continue;
                for (; i > 0; --i)
                    entries[i] = entries[i - 1];
                entries[0] = entry;
                return entry;
            }
            return {};
        }
        void Remember(Slice slice, size_t offset, size_t bytes) noexcept {
            if (!slice.data || !bytes)
                return;
            for (size_t i = entries.size() - 1; i > 0; --i)
                entries[i] = entries[i - 1];
            entries[0] = {slice, offset, bytes};
        }

    private:
        std::array<Entry, Capacity> entries{};
    };

    // Previous submitted results are reusable only at their original output
    // offsets. No cross-frame upload-ring pointers are retained. Every new
    // output allocation is disjoint, so misses cannot overwrite a hit.
    template <class Params> class SkinResultHistory {
    public:
        struct Entry {
            uint32_t skin;
            Params params;
            size_t offset, bytes;
        };
        bool Matches(uint32_t skin, const Params& params, const void* bones, size_t count) noexcept {
            // Output offsets are allocated monotonically in the usual frame.
            // Fall back to binary search for misses, holes or out-of-order queries.
            size_t index = hint;
            if (index >= entries.size() || entries[index].params.outBase != params.outBase) {
                const auto it = std::lower_bound(entries.begin(), entries.end(), params.outBase,
                                                 [](const Entry& e, uint32_t base) {
                                                     return e.params.outBase < base;
                                                 });
                index = static_cast<size_t>(it - entries.begin());
            }
            hint = index;
            if (index == entries.size() || entries[index].params.outBase != params.outBase)
                return false;
            ++hint;
            const auto& entry = entries[index];
            return entry.skin == skin && entry.bytes == count &&
                   std::memcmp(&entry.params, &params, sizeof(Params)) == 0 &&
                   poses.Matches(entry.offset, bones, count);
        }
        void Clear() noexcept {
            entries.clear();
            poses.Reset();
            hint = 0;
        }
        void Forget(uint32_t skin) {
            std::erase_if(entries, [skin](const Entry& e) {
                return e.skin == skin;
            });
            hint = 0;
        }
        void BeginCommit() noexcept {
            entries.clear();
            hint = 0;
        }
        void Remember(uint32_t skin, const Params& params, size_t offset, size_t count) {
            entries.push_back({skin, params, offset, count});
        }
        void EndCommit(SkinPoseBytes& next) noexcept {
            poses.Swap(next);
        }

    private:
        std::vector<Entry> entries;
        SkinPoseBytes poses;
        size_t hint = 0;
    };

    // A long sustained period of low usage is required to resize down, avoiding
    // churn on normal fluctuations. Never shrink while an allocation is needed.
    inline bool BufferShrinkDue(uint64_t capacity, uint64_t used, uint64_t wanted, uint64_t minimum,
                                uint32_t& lowFrames) {
        if (wanted > capacity || capacity <= minimum || used > capacity / 4) {
            lowFrames = 0;
            return false;
        }
        if (++lowFrames < 240)
            return false;
        lowFrames = 0;
        return true;
    }
}
