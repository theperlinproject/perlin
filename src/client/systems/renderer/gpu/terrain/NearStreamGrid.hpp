#pragma once
#include "client/systems/gfx/FrustumPlanes.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace perlin::gpu {
    // Entries live in node-based storage. Compaction changes their record
    // offsets in place, so the grid never needs a second set of offsets.
    template <class Block> class NearStreamGrid {
        struct Cell {
            std::vector<const Block*> blocks;
            float lo[3]{}, hi[3]{};
            struct Total {
                uint32_t bucket;
                uint64_t commands;
                float lo[3], hi[3];
                float magnitude;
            };
            std::vector<Total> totals;
            bool finite = true;
            float magnitude = 0;

            // Populated only for counted draws on drivers that benefit from
            // a tight upper bound. Compaction never changes a run's count.
            void RefreshTotals() {
                if (!totals.empty())
                    return;
                finite = true;
                for (const auto* block : blocks) {
                    for (const auto& run : block->runs) {
                        if (!run.count)
                            continue;
                        finite &= run.finite;
                        auto it = std::ranges::find(totals, run.bucket, &Total::bucket);
                        const float a[]{block->lo[0], run.minLo, block->lo[2]};
                        const float b[]{block->hi[0], run.maxHi, block->hi[2]};
                        if (it == totals.end()) {
                            totals.push_back({run.bucket, run.commands, {a[0], a[1], a[2]},
                                              {b[0], b[1], b[2]}, magnitude});
                        } else {
                            it->commands += run.commands;
                            for (int axis = 0; axis < 3; ++axis) {
                                it->lo[axis] = std::min(it->lo[axis], a[axis]);
                                it->hi[axis] = std::max(it->hi[axis], b[axis]);
                            }
                        }
                    }
                }
            }
            void Add(const Block& b) {
                totals.clear();
                // Removals can leave a larger box until the last block exits.
                // This conservatively retains work and avoids rescanning the cell.
                for (int i = 0; i < 3; ++i) {
                    lo[i] = blocks.empty() ? b.lo[i] : std::min(lo[i], b.lo[i]);
                    hi[i] = blocks.empty() ? b.hi[i] : std::max(hi[i], b.hi[i]);
                    magnitude = std::max(magnitude, std::max(std::abs(lo[i]), std::abs(hi[i])));
                }
                blocks.push_back(&b);
            }
        };
        std::unordered_map<uint64_t, Cell> cells;
        Cell spanning;
        uint64_t revision = 0;
        std::vector<uint32_t> counts;
        // Only edited buckets need new unions after a streaming frame. A slot
        // on each run makes deletion independent of the bucket population.
        struct Member {
            Block* block;
            uint32_t index;
        };
        struct Bucket {
            std::vector<Member> members;
            std::array<float, 3> lo{}, hi{};
            bool dirty = false, finite = true;

            void IncludeBounds(const Block& block, const auto& run, bool first) {
                finite &= run.finite;
                const std::array<float, 3> a{block.lo[0], run.minLo, block.lo[2]};
                const std::array<float, 3> b{block.hi[0], run.maxHi, block.hi[2]};
                for (size_t axis = 0; axis < 3; ++axis) {
                    lo[axis] = first ? a[axis] : std::min(lo[axis], a[axis]);
                    hi[axis] = first ? b[axis] : std::max(hi[axis], b[axis]);
                }
            }

            void RemoveBounds(const Block& block, const auto& run, Member moved) {
                if (dirty)
                    return;
                if (!finite) {
                    dirty = true;
                    return;
                }
                const std::array<float, 3> a{block.lo[0], run.minLo, block.lo[2]};
                const std::array<float, 3> b{block.hi[0], run.maxHi, block.hi[2]};
                // A swap often keeps an extremum (especially a common floor)
                // in the same slot. A lost extremum needs a full rescan.
                const bool distinct = run.member != members.size() - 1;
                const auto& movedRun = moved.block->runs[moved.index];
                const std::array<float, 3> c{moved.block->lo[0], movedRun.minLo, moved.block->lo[2]};
                const std::array<float, 3> d{moved.block->hi[0], movedRun.maxHi, moved.block->hi[2]};
                const auto changes = [distinct](float bound, float removed, float replacement) {
                    if (distinct && std::bit_cast<uint32_t>(bound) == std::bit_cast<uint32_t>(replacement))
                        return false;
                    // Only signed zeros can change a finite tied value's representation.
                    return bound == removed || (distinct && bound == 0.f && replacement == 0.f);
                };
                for (size_t axis = 0; axis < 3; ++axis) {
                    if (changes(lo[axis], a[axis], c[axis]) || changes(hi[axis], b[axis], d[axis])) {
                        dirty = true;
                        return;
                    }
                }
            }

            void Refresh() {
                if (!dirty)
                    return;
                dirty = false;
                finite = true;
                bool first = true;
                for (auto [block, i] : members) {
                    IncludeBounds(*block, block->runs[i], first);
                    first = false;
                }
            }
        };
        std::vector<Bucket> buckets;
        static constexpr float width = 128;
        static uint64_t Key(int x, int z) {
            return (uint64_t(uint32_t(x)) << 32) | uint32_t(z);
        }
        static bool Axis(float v) {
            return std::abs(v) <= 67108864.0f;
        }
        static int Coord(float v) {
            return static_cast<int>(std::floor(v / width));
        }
        static bool Local(const Block& b) {
            if (!(b.lo[1] <= b.hi[1]))
                return false;
            for (int i : {0, 2}) {
                if (!Axis(b.lo[i]) || !Axis(b.hi[i]) || !(b.lo[i] <= b.hi[i]) ||
                    b.hi[i] > (Coord(b.lo[i]) + 1) * width)
                    return false;
            }
            return true;
        }
        static uint64_t Id(const Block& b) {
            return Key(Coord(b.lo[0]), Coord(b.lo[2]));
        }

    public:
        uint64_t Revision() const {
            return revision;
        }
        void Clear() {
            ++revision;
            cells.clear();
            spanning = {};
            counts.clear();
            buckets.clear();
        }
        void Add(Block& b) {
            if (!b.size)
                return;
            ++revision;
            (Local(b) ? cells[Id(b)] : spanning).Add(b);
            for (uint32_t i = 0; i < b.runs.size(); ++i) {
                auto& r = b.runs[i];
                if (!r.count)
                    continue;
                if (counts.size() <= r.bucket) {
                    counts.resize(size_t(r.bucket) + 1);
                    buckets.resize(counts.size());
                }
                auto& bucket = buckets[r.bucket];
                r.member = counts[r.bucket]++;
                bucket.members.push_back({&b, i});
                // Defer the initial union so bulk loads still make one pass.
                if (bucket.members.size() == 1)
                    bucket.dirty = true;
                else if (!bucket.dirty)
                    bucket.IncludeBounds(b, r, false);
            }
        }
        void Remove(const Block& b) {
            if (!b.size)
                return;
            ++revision;
            const bool local = Local(b);
            auto& cell = local ? cells.at(Id(b)) : spanning;
            cell.totals.clear();
            auto it = std::find(cell.blocks.begin(), cell.blocks.end(), &b);
            *it = cell.blocks.back();
            cell.blocks.pop_back();
            if (local && cell.blocks.empty())
                cells.erase(Id(b));
            for (const auto& r : b.runs) {
                if (!r.count)
                    continue;
                auto& bucket = buckets[r.bucket];
                const auto last = bucket.members.back();
                bucket.RemoveBounds(b, r, last);
                bucket.members[r.member] = last;
                last.block->runs[last.index].member = r.member;
                bucket.members.pop_back();
                --counts[r.bucket];
            }
        }
        template <class Bounds> void CopyBounds(uint32_t index, Bounds& out) {
            out.count = index < counts.size() ? counts[index] : 0;
            if (!out.count)
                return;
            auto& bucket = buckets[index];
            bucket.Refresh();
            out.lo = bucket.lo;
            out.hi = bucket.hi;
            out.finite = bucket.finite;
        }
        const auto& Counts() const {
            return counts;
        }
        template <class Reject, class Add> void CountCommands(Reject reject, Add add, bool refine) {
            for (auto& [key, cell] : cells) {
                cell.RefreshTotals();
                if (cell.finite && reject(cell))
                    continue;
                // A visible cell can contain pages from opposite sides of the
                // frustum or separate vertical layers. Test each live union once.
                const bool mixed = refine && cell.finite && cell.totals.size() > 1;
                for (const auto& total : cell.totals)
                    if (!mixed || !reject(total))
                        add(total.bucket, total.commands);
            }
            // Spanning LODs and malformed bounds always retain their full budget.
            for (const auto* block : spanning.blocks)
                for (const auto& run : block->runs)
                    if (run.count)
                        add(run.bucket, run.commands);
        }
        template <class Visit> void Visible(const float (&planes)[6][4], Visit visit) const {
            const FrustumMaskBatch masks(planes);
            for (const auto& [key, c] : cells) {
                auto mask = masks.Mask(c.lo[0], c.lo[1], c.lo[2], c.hi[0], c.hi[1], c.hi[2]);
                if (mask != kFrustumOutside)
                    for (auto b : c.blocks)
                        visit(*b, mask);
            }
            for (auto b : spanning.blocks)
                visit(*b, kAllFrustumPlanes);
        }
        template <class Visit> void Nearby(const float camera[3], Visit visit) const {
            // 64 blocks covers sqrt(kNearLimit), with slack for rounding.
            if (Axis(camera[0]) && Axis(camera[2])) {
                for (int x = Coord(camera[0] - 64); x <= Coord(camera[0] + 64); ++x)
                    for (int z = Coord(camera[2] - 64); z <= Coord(camera[2] + 64); ++z) {
                        auto it = cells.find(Key(x, z));
                        if (it != cells.end())
                            for (auto b : it->second.blocks)
                                visit(*b);
                    }
            } else {
                for (const auto& [key, cell] : cells)
                    for (auto b : cell.blocks)
                        visit(*b);
            }
            for (auto b : spanning.blocks)
                visit(*b);
        }
    };
}
