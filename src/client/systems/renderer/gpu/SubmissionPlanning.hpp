#pragma once
#include <conduit/submission.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <limits>
#include <vector>

namespace perlin::gpu::submission {
    inline uint64_t Digest(std::span<const uint8_t> bytes) {
        uint64_t h = 14695981039346656037ull;
        for (uint8_t b : bytes)
            h = (h ^ b) * 1099511628211ull;
        return h;
    }

    // Ranges are sorted by beginning, and end is monotonic. The batch builder
    // may overlap by alignment padding; choose the last applicable beginning.
    template <class Batch> size_t FindStagingBatch(std::span<const Batch> batches, uint64_t source) {
        const auto it =
            std::upper_bound(batches.begin(), batches.end(), source, [](uint64_t value, const Batch& b) {
                return value < b.begin;
            });
        if (it == batches.begin())
            return batches.size();
        const auto prev = it - 1;
        return source < prev->end ? static_cast<size_t>(prev - batches.begin()) : batches.size();
    }

    struct WorkRange {
        size_t first = 0, end = 0;
    };
    // Groups cover contiguous nonempty copy ranges. Balance the number of
    // copies per recording job without ever splitting a destination group.
    // Bound the number of command lists by the supplied worker budget.
    template <class Group> size_t PartitionGroups(std::span<const Group> groups, std::span<WorkRange> jobs) {
        const size_t count = std::min(groups.size(), jobs.size());
        if (!count)
            return 0;
        size_t first = 0;
        for (size_t lane = 0; lane < count; ++lane) {
            const size_t left = count - lane;
            const size_t maxEnd = groups.size() - (left - 1);
            const size_t remaining = groups.back().end - groups[first].first;
            const size_t target = groups[first].first + remaining / left + (remaining % left != 0);
            size_t end = first + 1;
            if (left == 1)
                end = maxEnd;
            else
                while (end < maxEnd && groups[end - 1].end < target) {
                    // If the next whole group crosses the target, choose the
                    // closer boundary. Always leave one group per remaining lane.
                    if (groups[end].end >= target && target - groups[end - 1].end <= groups[end].end - target)
                        break;
                    ++end;
                }
            jobs[lane] = {first, end};
            first = end;
        }
        return count;
    }

    // Exact overlap detection for rectangles sorted by x within one subresource.
    // Small batches stay allocation-free. Large batches use a sweep with two
    // Fenwick trees and sorted expiry events, avoiding quadratic atlas scans.
    // Rect fields: x, y, width, height. All dimensions must be nonzero.
    template <class Rect> bool OverlappingRects(std::span<const Rect* const> rects) {
        if (rects.size() < 2)
            return false;
        if (rects.size() <= 32) {
            for (size_t i = 0; i < rects.size(); ++i) {
                const auto& a = *rects[i];
                for (size_t j = i + 1; j < rects.size() && rects[j]->x < uint64_t{a.x} + a.width; ++j) {
                    const auto& b = *rects[j];
                    if (a.y < uint64_t{b.y} + b.height && b.y < uint64_t{a.y} + a.height)
                        return true;
                }
            }
            return false;
        }
        struct Event {
            uint64_t right;
            size_t index;
        };
        struct YRange {
            size_t start, end;
        };
        static thread_local std::vector<uint64_t> coordinates;
        static thread_local std::vector<Event> events;
        static thread_local std::vector<YRange> ys;
        static thread_local std::vector<size_t> starts, ends;
        coordinates.clear();
        events.clear();
        ys.clear();
        coordinates.reserve(rects.size() * 2);
        events.reserve(rects.size());
        ys.reserve(rects.size());
        for (size_t i = 0; i < rects.size(); ++i) {
            const auto& r = *rects[i];
            coordinates.push_back(r.y);
            coordinates.push_back(uint64_t{r.y} + r.height);
            events.push_back({uint64_t{r.x} + r.width, i});
        }
        std::sort(coordinates.begin(), coordinates.end());
        coordinates.erase(std::unique(coordinates.begin(), coordinates.end()), coordinates.end());
        std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
            return a.right < b.right;
        });
        for (const auto* r : rects) {
            const auto index = [&](uint64_t y) {
                return static_cast<size_t>(std::lower_bound(coordinates.begin(), coordinates.end(), y) -
                                           coordinates.begin());
            };
            ys.push_back({index(r->y), index(uint64_t{r->y} + r->height)});
        }
        starts.assign(coordinates.size() + 1, 0);
        ends.assign(coordinates.size() + 1, 0);
        const auto update = [](std::vector<size_t>& tree, size_t index, bool add) {
            for (++index; index < tree.size(); index += index & (~index + 1)) {
                if (add)
                    ++tree[index];
                else
                    --tree[index];
            }
        };
        const auto prefix = [](const std::vector<size_t>& tree, size_t count) {
            size_t total = 0;
            for (; count; count &= count - 1)
                total += tree[count];
            return total;
        };
        size_t expired = 0;
        for (size_t i = 0; i < rects.size(); ++i) {
            while (expired < events.size() && events[expired].right <= rects[i]->x) {
                const auto& y = ys[events[expired++].index];
                update(starts, y.start, false);
                update(ends, y.end, false);
            }
            const auto& y = ys[i];
            // Active intervals beginning below our end, less intervals ending
            // at/before our start. Touching edges do not overlap.
            if (prefix(starts, y.end) > prefix(ends, y.start + 1))
                return true;
            update(starts, y.start, true);
            update(ends, y.end, true);
        }
        return false;
    }

    struct CopyRange {
        conduit::buffer_handle dst, src;
        uint64_t dstOffset = 0, srcOffset = 0, bytes = 0;
    };
    constexpr bool MergeCopy(CopyRange& a, const CopyRange& b) {
        if (!a.bytes || !b.bytes || a.dst != b.dst || a.src != b.src || a.bytes > UINT64_MAX - a.dstOffset ||
            a.bytes > UINT64_MAX - a.srcOffset || a.dstOffset + a.bytes != b.dstOffset ||
            a.srcOffset + a.bytes != b.srcOffset || b.bytes > UINT64_MAX - a.bytes ||
            b.bytes > UINT64_MAX - b.dstOffset || b.bytes > UINT64_MAX - b.srcOffset)
            return false;
        a.bytes += b.bytes;
        return true;
    }
    constexpr uint32_t DrawBound(uint32_t need, uint32_t capacity) {
        return std::min(need, capacity);
    }
    constexpr bool CountFits(uint32_t need, uint32_t capacity, uint32_t limit) {
        return need <= capacity && need <= limit;
    }

    // Changes are compared against the last staged copy, not the working mirror:
    // freed/reused slots may be changed before their next visibility upload.
    template <class T, class Fn>
    void DirtySpans(std::span<const T> current, std::span<const T> previous, size_t maxGap, Fn emit) {
        size_t i = 0;
        while (i < current.size()) {
            if (i < previous.size() && current[i] == previous[i]) {
                ++i;
                continue;
            }
            const size_t first = i++;
            size_t last = i;
            while (i < current.size()) {
                if (i >= previous.size() || current[i] != previous[i])
                    last = i + 1;
                else if (i - last >= maxGap)
                    break;
                ++i;
            }
            emit(first, last - first);
        }
    }
}
