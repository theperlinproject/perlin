#pragma once
// CPU-side bound on which early opaque terrain streams can receive commands.
//
// With near-first ordering, the cull shader sends each solid record to the
// "near" stream of its bucket when its box is within 40 blocks of the camera,
// and to the regular stream otherwise (terrain_cull.slang, reserveCommands).
// Buckets whose records all lie on one side of that boundary would still get
// an ExecuteIndirect for the other, always-empty stream. The test below is
// the shader's test with a margin on both sides, so float rounding differences
// between the CPU and GPU can only keep a submission, never drop one.

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {
    struct NearStreamPlan {
        static constexpr float kNearSquared = 1600.0f; // matches terrain_cull.slang
        std::vector<uint8_t> mayNear, mayFar;

        // `records` expose minX..maxZ and bucket; solid buckets are b % layers == solidSlot.
        template <class Record>
        void Build(std::span<const Record> records, const float camera[3], uint32_t buckets, uint32_t layers,
                   uint32_t solidSlot) {
            mayNear.assign(buckets, 0);
            mayFar.assign(buckets, 0);
            for (const Record& r : records) {
                if (r.bucket >= buckets || r.bucket % layers != solidSlot)
                    continue;
                // Once both streams can receive commands, later records cannot
                // change this conservative answer. Avoid extra per-section math.
                if (mayNear[r.bucket] && mayFar[r.bucket])
                    continue;
                const float dx = std::max({r.minX - camera[0], camera[0] - r.maxX, 0.0f});
                const float dy = std::max({r.minY - camera[1], camera[1] - r.maxY, 0.0f});
                const float dz = std::max({r.minZ - camera[2], camera[2] - r.maxZ, 0.0f});
                const float d2 = dx * dx + dy * dy + dz * dz;
                // Generous relative and absolute margins around the boundary.
                if (d2 <= kNearSquared * 1.01f + 1.0f)
                    mayNear[r.bucket] = 1;
                if (d2 >= kNearSquared * 0.99f - 1.0f)
                    mayFar[r.bucket] = 1;
            }
        }
        bool Near(uint32_t bucket) const {
            return bucket >= mayNear.size() || mayNear[bucket];
        }
        bool Far(uint32_t bucket) const {
            return bucket >= mayFar.size() || mayFar[bucket];
        }
    };
}
