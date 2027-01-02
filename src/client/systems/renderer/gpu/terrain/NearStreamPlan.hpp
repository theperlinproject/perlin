#pragma once
#include "client/systems/renderer/gpu/terrain/TerrainBounds.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainRecordSummary.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace perlin::gpu {
    // Consecutive records of one chunk in one bucket.
    struct RecordRun {
        uint32_t offset = 0, count = 0, bucket = 0, commands = 0;
        float minLo = 0, maxLo = 0, minHi = 0, maxHi = 0;
        bool finite = true;
        uint32_t member = 0;
    };
    // All records of a chunk. They share their horizontal extent.
    struct RecordBlock {
        uint32_t start = 0, size = 0;
        std::array<float, 3> lo{}, hi{};
        std::array<RecordRun, 3> runs{};
    };

    template <class Record>
    RecordBlock SummarizeRecords(std::span<const Record> records, uint32_t start) noexcept {
        RecordBlock block{start, static_cast<uint32_t>(records.size())};
        if (records.empty())
            return block;
        const auto finite = [](float lo, float hi) {
            return std::isfinite(lo) && std::isfinite(hi) && lo <= hi;
        };
        const Record& first = records.front();
        block.lo = {first.minX, first.minY, first.minZ};
        block.hi = {first.maxX, first.maxY, first.maxZ};
        RecordRun* run = block.runs.data();
        for (uint32_t i = 0; i < block.size; ++i) {
            const Record& r = records[i];
            if (run->count && r.bucket != run->bucket)
                ++run;
            if (!run->count)
                *run = {i,      0,      r.bucket,
                        0,      r.minY, r.minY,
                        r.maxY, r.maxY, finite(r.minX, r.maxX) && finite(r.minZ, r.maxZ)};
            ++run->count;
            run->commands += TerrainRecordCommandBound(r.flags, r.faces);
            run->minLo = std::min(run->minLo, r.minY);
            run->maxLo = std::max(run->maxLo, r.minY);
            run->minHi = std::min(run->minHi, r.maxY);
            run->maxHi = std::max(run->maxHi, r.maxY);
            run->finite &= finite(r.minY, r.maxY);
            block.lo[1] = std::min(block.lo[1], r.minY);
            block.hi[1] = std::max(block.hi[1], r.maxY);
        }
        return block;
    }

    // Cached bounds for the actual records in each indirect bucket. The GPU
    // still performs section-level culling. This only skips submissions that
    // provably cannot contain a visible command.
    class NearStreamPlan {
    public:
        static constexpr float kNearSquared = 1600.0f;
        static constexpr float kNearLimit = kNearSquared * 1.01f + 1.0f;
        static constexpr float kFarLimit = kNearSquared * 0.99f - 1.0f;

        void Invalidate() {
            spatial = valid = frameValid = false;
            limitGrid = nullptr;
            cellLimits.clear();
        }
        bool Matches(size_t records, uint32_t buckets, uint32_t layers, uint32_t solidSlot,
                     bool gridOnly = false) const {
            return valid && spatialBounds == gridOnly && recordCount == records && bounds.size() == buckets &&
                   layerCount == layers && solid == solidSlot;
        }

        // Spatial queries read near/far command limits directly from the grid.
        // Only the outer bounds are needed for camera and shadow rejection.
        template <class Grid>
        void RebuildSpatial(Grid& grid, size_t records, uint32_t buckets, uint32_t layers,
                            uint32_t solidSlot) {
            Invalidate();
            bounds.resize(buckets);
            for (uint32_t b = 0; b < buckets; ++b)
                grid.CopyBounds(b, bounds[b]);
            recordCount = records;
            layerCount = layers;
            solid = solidSlot;
            spatialBounds = valid = true;
        }

        template <class Blocks>
        void Rebuild(const Blocks& blocks, size_t records, uint32_t buckets, uint32_t layers,
                     uint32_t solidSlot) {
            Invalidate();
            spatialBounds = false;
            bounds.resize(buckets);
            for (auto& b : bounds) {
                b.limitValid = false;
                b.count = 0;
                b.finite = true;
                b.streams.clear();
            }
            for (const auto& [key, block] : blocks)
                for (const RecordRun& run : block.runs) {
                    if (!run.count || run.bucket >= buckets)
                        continue;
                    auto& b = bounds[run.bucket];
                    const std::array<float, 3> lo{block.lo[0], run.minLo, block.lo[2]};
                    const std::array<float, 3> hi{block.hi[0], run.maxHi, block.hi[2]};
                    const std::array<float, 3> maxLo{block.lo[0], run.maxLo, block.lo[2]};
                    const std::array<float, 3> minHi{block.hi[0], run.minHi, block.hi[2]};
                    b.finite &= run.finite;
                    if (!b.count) {
                        b.lo = lo;
                        b.hi = hi;
                        b.maxLo = maxLo;
                        b.minHi = minHi;
                    } else {
                        for (size_t axis = 0; axis < 3; ++axis) {
                            b.lo[axis] = std::min(b.lo[axis], lo[axis]);
                            b.hi[axis] = std::max(b.hi[axis], hi[axis]);
                            b.maxLo[axis] = std::max(b.maxLo[axis], maxLo[axis]);
                            b.minHi[axis] = std::min(b.minHi[axis], minHi[axis]);
                        }
                    }
                    b.count += run.count;
                    if (run.bucket % layers == solidSlot)
                        b.streams.push_back({block.start + run.offset, run.count, run.commands, lo, hi});
                }
            recordCount = records;
            layerCount = layers;
            solid = solidSlot;
            valid = true;
        }

        template <class Record>
        void Update(std::span<const Record> records, const float camera[3], bool split,
                    const float (*planes)[4] = nullptr, bool limitCommands = false) {
            cellLimits.clear();
            if (spatial)
                frameValid = spatial = false;
            if (frameValid && lastSplit == split && lastLimitCommands == limitCommands &&
                lastHasPlanes == (planes != nullptr) &&
                std::memcmp(lastCamera.data(), camera, sizeof(float) * 3) == 0 &&
                (!planes || std::memcmp(lastPlanes.data(), planes, sizeof(float) * 24) == 0))
                return;
            std::memcpy(lastCamera.data(), camera, sizeof(float) * 3);
            if (planes)
                std::memcpy(lastPlanes.data(), planes, sizeof(float) * 24);
            lastHasPlanes = planes != nullptr;
            lastLimitCommands = limitCommands;
            lastSplit = split;
            frameValid = true;
            mayNear.assign(bounds.size(), 0);
            mayFar.assign(bounds.size(), 0);
            mayDraw.assign(bounds.size(), 0);
            const bool cameraFinite =
                std::isfinite(camera[0]) && std::isfinite(camera[1]) && std::isfinite(camera[2]);
            for (size_t i = 0; i < bounds.size(); ++i) {
                auto& b = bounds[i];
                b.visibleLimit = UINT32_MAX;
                if (!b.count)
                    continue;
                if (b.finite && planes && OutsideTerrainBounds(b, planes))
                    continue;
                // ExecuteIndirect can reserve work for MaxCommandCount even
                // when the GPU counter is small. A solid run bounds every
                // section of one column. Both passes test these same planes.
                if (limitCommands && planes && b.finite && b.streams.size() >= 2) {
                    uint64_t commands = 0;
                    for (const Stream& stream : b.streams)
                        if (!OutsideTerrainBounds(stream, planes))
                            commands += stream.commands;
                    if (!commands)
                        continue;
                    b.visibleLimit = static_cast<uint32_t>(std::min<uint64_t>(commands, UINT32_MAX));
                }
                mayDraw[i] = 1;
                if (!split || b.streams.empty())
                    continue;
                if (!b.finite || !cameraFinite) {
                    mayNear[i] = mayFar[i] = 1;
                    continue;
                }
                // Distance to the union is a lower bound; maximum of the
                // per-axis distances is an upper bound on every record.
                const float lower = Distance(b.lo, b.hi, camera);
                const float upper = Distance(b.maxLo, b.minHi, camera);
                if (lower > kNearLimit) {
                    mayFar[i] = 1;
                    continue;
                }
                if (upper < kFarLimit) {
                    mayNear[i] = 1;
                    continue;
                }
                // Ambiguous buckets use the original per-record test. Only
                // visit solid records of this bucket; stop once both are possible.
                for (const Stream& stream : b.streams) {
                    if (limitCommands && planes && OutsideTerrainBounds(stream, planes))
                        continue;
                    AddStreams(records.subspan(stream.first, stream.count), static_cast<uint32_t>(i),
                               stream.lo, stream.hi, camera);
                    if (mayNear[i] && mayFar[i])
                        break;
                }
            }
        }

        // ExecuteIndirect takes an upper bound even when a count buffer is
        // provided. Avoid advertising the full page twice for split streams.
        template <class Record> void UpdateCommandBounds(std::span<const Record> records) {
            if (!valid || !frameValid || !lastSplit)
                return;
            for (size_t i = 0; i < bounds.size(); ++i) {
                auto& b = bounds[i];
                if (!mayNear[i] || !mayFar[i] || !b.finite)
                    continue;
                const auto* camera = lastCamera.data();
                if (b.limitValid && Distance(b.anchor, b.anchor, camera) <= 16.f)
                    continue;
                b.limitValid = false;
                if (!std::isfinite(camera[0]) || !std::isfinite(camera[1]) || !std::isfinite(camera[2]))
                    continue;
                uint64_t close = 0, distant = 0;
                for (const Stream& stream : b.streams) {
                    // Distance to a box changes by at most the camera movement.
                    // Allow four blocks of travel plus one for rounding at 40.
                    if (Distance(stream.lo, stream.hi, camera) > 45.f * 45.f) {
                        distant += stream.commands;
                        continue;
                    }
                    for (const auto& r : records.subspan(stream.first, stream.count)) {
                        const float d2 = Distance({r.minX, r.minY, r.minZ}, {r.maxX, r.maxY, r.maxZ}, camera);
                        const auto commands = TerrainRecordCommandBound(r.flags, r.faces);
                        if (d2 <= 45.f * 45.f)
                            close += commands;
                        if (d2 >= 35.f * 35.f)
                            distant += commands;
                    }
                }
                b.nearLimit = static_cast<uint32_t>(std::min<uint64_t>(close, UINT32_MAX));
                b.farLimit = static_cast<uint32_t>(std::min<uint64_t>(distant, UINT32_MAX));
                b.anchor = lastCamera;
                b.limitValid = true;
            }
        }

        // Streaming and large spatial views have no per-column stream list.
        // Apply the same conservative frustum test to groups of columns.
        template <class Grid>
        void LimitByCells(Grid& grid, const float (*planes)[4], uint32_t buckets, bool refine = false) {
            if (refine == refinedLimits && limitGrid == &grid && limitRevision == grid.Revision() && cachedLimits.size() == buckets &&
                std::memcmp(limitPlanes.data(), planes, sizeof(limitPlanes)) == 0) {
                cellLimits = cachedLimits;
                return;
            }
            cellLimits.assign(buckets, 0);
            // Hoist plane-dependent error terms out of the cell loop.
            // max(|cell|) * L1(normal) bounds the sum of absolute products
            // for every point in the cell. Retain ambiguous cells.
            struct Plane {
                double x, y, z, w, norm;
            };
            std::array<Plane, 6> cull;
            constexpr double guard = 33 * std::numeric_limits<float>::epsilon();
            bool safe = true;
            for (size_t i = 0; i < 6; ++i) {
                const auto& p = planes[i];
                const double norm = std::abs(double(p[0])) + std::abs(double(p[1])) + std::abs(double(p[2]));
                safe &= norm < 1e12 && std::abs(p[3]) < 1e20;
                cull[i] = {p[0], p[1], p[2], p[3] + 0.001 + guard * std::abs(p[3]), guard * norm};
            }
            grid.CountCommands(
                [&](const auto& cell) {
                    if (!safe || !(cell.magnitude < 1e20f))
                        return OutsideTerrainBounds(cell, planes);
                    for (const auto& p : cull) {
                        const double support = p.w + p.x * (p.x >= 0 ? cell.hi[0] : cell.lo[0]) +
                                               p.y * (p.y >= 0 ? cell.hi[1] : cell.lo[1]) +
                                               p.z * (p.z >= 0 ? cell.hi[2] : cell.lo[2]);
                        if (support < -p.norm * cell.magnitude)
                            return true;
                    }
                    return false;
                },
                [&](uint32_t bucket, uint64_t count) {
                    if (bucket < buckets) {
                        auto& total = cellLimits[bucket];
                        total = static_cast<uint32_t>(std::min<uint64_t>(UINT32_MAX, total + count));
                    }
                }, refine);
            refinedLimits = refine;
            limitGrid = &grid;
            limitRevision = grid.Revision();
            std::memcpy(limitPlanes.data(), planes, sizeof(limitPlanes));
            cachedLimits = cellLimits;
        }

        uint32_t VisibleLimit(uint32_t bucket, uint32_t full) const {
            if (bucket < cellLimits.size())
                return std::min(full, cellLimits[bucket]);
            if (!valid || !frameValid || spatial || bucket >= bounds.size())
                return full;
            return std::min(full, bounds[bucket].visibleLimit);
        }

        uint32_t CommandLimit(uint32_t bucket, bool nearStream, uint32_t full) const {
            if (spatial && bucket < spatialLimits.size()) {
                const auto& cap = spatialLimits[bucket];
                if (nearStream)
                    return cap.close ? std::min(full, cap.close) : full;
                return cap.onlyClose < full ? full - cap.onlyClose : full;
            }
            if (!valid || !frameValid || !lastSplit || bucket >= bounds.size() || !mayNear[bucket] ||
                !mayFar[bucket])
                return full;
            const auto& b = bounds[bucket];
            const auto limit = nearStream ? b.nearLimit : b.farLimit;
            return b.limitValid && limit ? std::min(limit, full) : full;
        }

        // A streaming frame may replace records again immediately. Do not build
        // and discard the bounds of every bucket on each mesh upload.
        template <class Record, class Blocks>
        void BuildUncached(std::span<const Record> records, const Blocks& blocks, const float camera[3],
                           uint32_t buckets, uint32_t layers, uint32_t solidSlot, bool split) {
            Invalidate();
            mayDraw.assign(buckets, 1);
            mayNear.assign(buckets, 0);
            mayFar.assign(buckets, 0);
            if (!split)
                return;
            for (const auto& [key, block] : blocks)
                for (const RecordRun& run : block.runs) {
                    if (!run.count || run.bucket >= buckets || run.bucket % layers != solidSlot ||
                        (mayNear[run.bucket] && mayFar[run.bucket]))
                        continue;
                    AddStreams(records.subspan(block.start + run.offset, run.count), run.bucket,
                               {block.lo[0], run.minLo, block.lo[2]}, {block.hi[0], run.maxHi, block.hi[2]},
                               camera);
                }
        }

        template <class Record, class Grid>
        void BuildSpatial(std::span<const Record> records, const Grid& grid, const float camera[3],
                          uint32_t buckets, uint32_t layers, uint32_t solidSlot,
                          const float (*planes)[4] = nullptr) {
            cellLimits.clear();
            static_assert(kNearLimit < 64 * 64);
            const bool cached = valid && planes && bounds.size() == buckets;
            const bool samePosition =
                cached && spatial && std::memcmp(lastCamera.data(), camera, 3 * sizeof(float)) == 0;
            if (samePosition && std::memcmp(lastPlanes.data(), planes, 24 * sizeof(float)) == 0)
                return;
            if (cached) {
                std::memcpy(lastPlanes.data(), planes, 24 * sizeof(float));
                mayDraw.resize(buckets);
                for (uint32_t i = 0; i < buckets; ++i) {
                    const auto& b = bounds[i];
                    mayDraw[i] = b.count && (!b.finite || !OutsideTerrainBounds(b, planes));
                }
                if (samePosition)
                    return;
            } else {
                Invalidate();
                mayDraw.assign(buckets, 1);
            }
            spatial = true;
            std::memcpy(lastCamera.data(), camera, 3 * sizeof(float));
            spatialLimits.assign(buckets, {});
            mayNear.assign(buckets, 0);
            mayFar.assign(buckets, 0);
            remaining = grid.Counts();
            remaining.resize(buckets);
            grid.Nearby(camera, [&](const RecordBlock& block) {
                for (const auto& run : block.runs) {
                    const auto b = run.bucket;
                    if (!run.count || b >= buckets || b % layers != solidSlot)
                        continue;
                    --remaining[b];
                    if (Distance({block.lo[0], run.minLo, block.lo[2]}, {block.hi[0], run.maxHi, block.hi[2]},
                                 camera) > kNearLimit) {
                        mayFar[b] = 1;
                        continue;
                    }
                    // The command budget starts with all records in the far stream.
                    // Remove only records guaranteed to be near even under GPU rounding.
                    for (const auto& r : records.subspan(block.start + run.offset, run.count)) {
                        const float d2 = Distance({r.minX, r.minY, r.minZ}, {r.maxX, r.maxY, r.maxZ}, camera);
                        mayFar[b] |= !(d2 < kFarLimit);
                        if (!(d2 > kNearLimit)) {
                            mayNear[b] = 1;
                            auto n = TerrainRecordCommandBound(r.flags, r.faces);
                            spatialLimits[b].close += n;
                            if (d2 < kFarLimit)
                                spatialLimits[b].onlyClose += n;
                        }
                    }
                }
            });
            // Every unvisited run is outside the near radius.
            for (uint32_t b = solidSlot; b < buckets; b += layers)
                mayFar[b] |= remaining[b] != 0;
        }

        bool Near(uint32_t bucket) const {
            return bucket >= mayNear.size() || mayNear[bucket];
        }
        bool Far(uint32_t bucket) const {
            return bucket >= mayFar.size() || mayFar[bucket];
        }
        bool MayDraw(uint32_t bucket) const {
            if (bucket < cellLimits.size() && !cellLimits[bucket])
                return false;
            return bucket >= mayDraw.size() || mayDraw[bucket];
        }
        bool MayDrawInPlanes(uint32_t bucket, const float (*planes)[4]) const {
            if (!valid || bucket >= bounds.size())
                return true;
            const auto& b = bounds[bucket];
            return b.count && (!b.finite || !planes || !OutsideTerrainBounds(b, planes));
        }

    private:
        struct SpatialLimit {
            uint32_t close = 0, onlyClose = 0;
        };
        std::vector<SpatialLimit> spatialLimits;
        std::vector<uint32_t> cellLimits, cachedLimits;
        std::array<float, 24> limitPlanes{};
        bool refinedLimits = false;
        const void* limitGrid = nullptr;
        uint64_t limitRevision = 0;
        bool spatial = false, spatialBounds = false;
        std::vector<uint32_t> remaining;
        struct Stream {
            uint32_t first, count, commands;
            std::array<float, 3> lo, hi;
        };
        struct Bounds {
            std::array<float, 3> lo{}, hi{}, maxLo{}, minHi{};
            std::vector<Stream> streams;
            size_t count = 0;
            std::array<float, 3> anchor{};
            uint32_t nearLimit = 0, farLimit = 0;
            uint32_t visibleLimit = UINT32_MAX;
            bool finite = true, limitValid = false;
        };
        // No record is closer than the box around all of them.
        template <class Record>
        void AddStreams(std::span<const Record> records, uint32_t bucket, const std::array<float, 3>& lo,
                        const std::array<float, 3>& hi, const float camera[3]) {
            if (Distance(lo, hi, camera) > kNearLimit) {
                mayFar[bucket] = 1;
                return;
            }
            for (const auto& r : records) {
                const float d2 = Distance({r.minX, r.minY, r.minZ}, {r.maxX, r.maxY, r.maxZ}, camera);
                mayNear[bucket] |= !(d2 > kNearLimit);
                mayFar[bucket] |= !(d2 < kFarLimit);
                if (mayNear[bucket] && mayFar[bucket])
                    return;
            }
        }
        static float Distance(const std::array<float, 3>& lo, const std::array<float, 3>& hi,
                              const float c[3]) {
            const float dx = std::max({lo[0] - c[0], c[0] - hi[0], 0.0f});
            const float dy = std::max({lo[1] - c[1], c[1] - hi[1], 0.0f});
            const float dz = std::max({lo[2] - c[2], c[2] - hi[2], 0.0f});
            return dx * dx + dy * dy + dz * dz;
        }
        std::vector<Bounds> bounds;
        std::vector<uint8_t> mayNear, mayFar, mayDraw;
        size_t recordCount = 0;
        uint32_t layerCount = 0, solid = 0;
        std::array<float, 3> lastCamera{};
        std::array<float, 24> lastPlanes{};
        bool valid = false, frameValid = false, lastSplit = false, lastHasPlanes = false;
        bool lastLimitCommands = false;
    };
}
