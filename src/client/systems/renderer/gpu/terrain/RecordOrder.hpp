#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    // The order in which the cull shader visits the records, nearest first. The draws come out in about
    // the same order, so near blocks hide far ones before those are shaded.
    // It always holds every index once. A late update costs speed, never a block.
    class RecordOrder {
    public:
        static constexpr float kCell = 16.0f;
        static constexpr uint32_t kQuietFrames = 30;

        // The first index that differs from the last order, or its size when nothing changed.
        template <class Record>
        size_t Update(std::span<const Record> records, const float (&camera)[3], bool edited) {
            ++sinceSort;
            stale |= edited;
            std::array<int32_t, 3> cell;
            for (size_t axis = 0; axis < 3; ++axis)
                cell[axis] = static_cast<int32_t>(std::floor(camera[axis] / kCell));
            const size_t known = order.size();
            if (cell != sortedCell || records.size() < known || (stale && sinceSort >= kQuietFrames)) {
                Sort(records, camera);
                sortedCell = cell;
                sinceSort = 0;
                stale = false;
                return 0;
            }
            for (size_t i = known; i < records.size(); ++i)
                order.push_back(static_cast<uint32_t>(i));
            return known;
        }

        void Clear() {
            order.clear();
            sortedCell = {INT32_MIN, INT32_MIN, INT32_MIN};
        }
        std::span<const uint32_t> Indices() const {
            return order;
        }

    private:
        static constexpr size_t kBins = 512;
        static constexpr float kBinBlocks = 4.0f;

        template <class Record> void Sort(std::span<const Record> records, const float (&camera)[3]) {
            bins.resize(records.size());
            std::array<uint32_t, kBins + 1> start{};
            for (size_t i = 0; i < records.size(); ++i) {
                const Record& r = records[i];
                size_t bin = kBins - 1;
                if (r.bucket != ~0u) {
                    const float dx = std::max({r.minX - camera[0], camera[0] - r.maxX, 0.0f});
                    const float dy = std::max({r.minY - camera[1], camera[1] - r.maxY, 0.0f});
                    const float dz = std::max({r.minZ - camera[2], camera[2] - r.maxZ, 0.0f});
                    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz) / kBinBlocks;
                    if (distance < static_cast<float>(kBins - 1))
                        bin = static_cast<size_t>(distance);
                }
                bins[i] = static_cast<uint16_t>(bin);
                ++start[bin + 1];
            }
            for (size_t bin = 0; bin < kBins; ++bin)
                start[bin + 1] += start[bin];
            order.resize(records.size());
            for (size_t i = 0; i < records.size(); ++i)
                order[start[bins[i]]++] = static_cast<uint32_t>(i);
        }

        std::vector<uint32_t> order;
        std::vector<uint16_t> bins;
        std::array<int32_t, 3> sortedCell{INT32_MIN, INT32_MIN, INT32_MIN};
        uint32_t sinceSort = 0;
        bool stale = false;
    };
}
