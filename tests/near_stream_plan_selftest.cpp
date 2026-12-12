// NearStreamPlan never skips a near/far terrain stream the cull shader could write.
#include "client/systems/renderer/gpu/NearStreamPlan.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace {
    struct Rec {
        float minX, minY, minZ, maxX, maxY, maxZ;
        uint32_t bucket;
    };
    // terrain_cull.slang reserveCommands, evaluated two ways (plain and fused)
    // to model compiler differences on the GPU.
    bool ShaderNear(const Rec& r, const float c[3], bool fused) {
        const float dx = std::max(std::max(r.minX - c[0], c[0] - r.maxX), 0.0f);
        const float dy = std::max(std::max(r.minY - c[1], c[1] - r.maxY), 0.0f);
        const float dz = std::max(std::max(r.minZ - c[2], c[2] - r.maxZ), 0.0f);
        const float d2 = fused ? std::fma(dz, dz, std::fma(dy, dy, dx * dx)) : dx * dx + dy * dy + dz * dz;
        return d2 <= 1600.0f;
    }
}

int main() {
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> pos(-200.0f, 200.0f);
    int failures = 0, skippedNear = 0, skippedFar = 0;
    for (int trial = 0; trial < 300; trial++) {
        const float cam[3] = {pos(rng) + 12345.6f, pos(rng) * 0.2f + 64.0f, pos(rng) - 7654.3f};
        const uint32_t buckets = 3 * 6;
        std::vector<Rec> recs;
        for (int i = 0; i < 400; i++) {
            Rec r;
            // Sections near the 40-block boundary on purpose, plus far ones.
            const float dist = (i % 3 == 0) ? 40.0f + (pos(rng) / 400.0f) : std::fabs(pos(rng));
            const float ang = pos(rng);
            r.minX = std::floor((cam[0] + dist * std::cos(ang)) / 16.0f) * 16.0f;
            r.minZ = std::floor((cam[2] + dist * std::sin(ang)) / 16.0f) * 16.0f;
            r.minY = std::floor((cam[1] + pos(rng) * 0.1f) / 16.0f) * 16.0f;
            r.maxX = r.minX + 16;
            r.maxY = r.minY + 16;
            r.maxZ = r.minZ + 16;
            r.bucket = static_cast<uint32_t>(rng() % buckets);
            recs.push_back(r);
        }
        // Group by bucket: only some buckets get records at all.
        for (auto& r : recs)
            if (r.bucket % 3 == 0 && r.bucket / 3 >= 3)
                r.bucket = (r.bucket / 3 % 3) * 3;
        perlin::gpu::NearStreamPlan plan;
        plan.Build(std::span<const Rec>(recs), cam, buckets, 3, 0);
        for (const Rec& r : recs) {
            if (r.bucket % 3 != 0)
                continue;
            for (bool fused : {false, true}) {
                const bool nearSide = ShaderNear(r, cam, fused);
                if (nearSide && !plan.Near(r.bucket)) {
                    std::fprintf(stderr, "FAIL near stream skipped\n");
                    ++failures;
                }
                if (!nearSide && !plan.Far(r.bucket)) {
                    std::fprintf(stderr, "FAIL far stream skipped\n");
                    ++failures;
                }
            }
        }
        for (uint32_t b = 0; b < buckets; b += 3) {
            skippedNear += !plan.Near(b);
            skippedFar += !plan.Far(b);
        }
    }
    std::printf("     skipped %d near and %d far submissions across 300 frames\n", skippedNear, skippedFar);
    if (failures || skippedNear == 0)
        return EXIT_FAILURE;
    std::puts("near_stream_plan_selftest: ok");
    return 0;
}
