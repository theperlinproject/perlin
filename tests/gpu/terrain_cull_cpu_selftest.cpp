#include "terrain_cull_cpu.cpp"
#include "client/systems/renderer/gpu/terrain/TerrainTiles.hpp"

#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/terrain/GpuTerrain.hpp"

#include "../support/ShaderPack.hpp"
#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>

using namespace perlin;

namespace {

    void Face(Tessellator& t, int d, float x, float y, float z, RenderLayer layer) {
        static const float axes[6][2][3] = {{{0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}},
                                            {{1, 0, 0}, {0, 0, 1}}, {{0, 0, 1}, {1, 0, 0}},
                                            {{0, 1, 0}, {1, 0, 0}}, {{1, 0, 0}, {0, 1, 0}}};
        static const float origin[6][3] = {{1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 0, 0}};
        const float* a = axes[d][0];
        const float* b = axes[d][1];
        const float p[3] = {x + origin[d][0], y + origin[d][1], z + origin[d][2]};
        const float v[4][3] = {{p[0], p[1], p[2]},
                               {p[0] + a[0], p[1] + a[1], p[2] + a[2]},
                               {p[0] + a[0] + b[0], p[1] + a[1] + b[1], p[2] + a[2] + b[2]},
                               {p[0] + b[0], p[1] + b[1], p[2] + b[2]}};
        const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
        t.SetLayer(layer);
        t.AddQuad(v, c, uv, false, 0.0f, 15.0f);
    }

    struct Buffers {
        std::vector<uint32_t> visibility, early, late, shadow, counts, cave;
        float planes[6][4] = {};
        uint32_t sliceFirst = 0, sliceEnd = 0;
        std::vector<float> hiz;
    };

    void Cull(const gpu::GpuTerrain& terrain, Buffers& b, uint32_t mode, uint32_t hizValid,
              int coarseReuse = -1) {
        const gpu::GpuTerrain::DebugView d = terrain.Debug();
        GlobalParams_0 g{};
        static_assert(sizeof(TerrainWire_0) == sizeof(gpu::TerrainWire));
        std::vector<TerrainWire_0> records(terrain.RecordCount());
        for (size_t i = 0; i < records.size(); ++i) {
            const auto packed = gpu::TerrainWire::Pack(terrain.RecordData()[i]);
            std::memcpy(&records[i], &packed, sizeof(packed));
        }
        g.records_0 = {records.data(), records.size()};
        std::vector<TerrainTile_0> tiles;
        static_assert(sizeof(TerrainTile_0) == sizeof(gpu::TerrainTile));
        std::span<const gpu::GpuTerrain::Record> data(terrain.RecordData(), terrain.RecordCount());
        for (size_t i = 0; i < data.size(); i += 32) {
            auto tile = gpu::BuildTerrainTile(data.subspan(i, std::min(size_t(32), data.size() - i)));
            std::memcpy(&tiles.emplace_back(), &tile, sizeof(tile));
        }
        g.tiles_0 = {tiles.data(), tiles.size()};
        std::vector<Vector<uint32_t, 2>> buckets(d.bucketCount);
        for (uint32_t i = 0; i < d.bucketCount; i++)
            buckets[i] = Vector<uint32_t, 2>{d.buckets[i * 2], d.buckets[i * 2 + 1]};
        g.buckets_0 = {buckets.data(), buckets.size()};
        b.cave = *d.caveBits;
        if (b.cave.empty())
            b.cave.push_back(~0u);
        g.caveBits_0 = {b.cave.data(), b.cave.size()};
        const bool indirect = coarseReuse == 2;
        b.visibility.resize(size_t{terrain.RecordCount()} * (indirect ? 2u : 1u), 0);
        g.visibility_0 = {b.visibility.data(), b.visibility.size()};
        b.early.resize(size_t{d.commandCapacity} * 10);
        b.late.resize(size_t{d.commandCapacity} * 5);
        g.commandsEarly_0 = {b.early.data(), b.early.size()};
        g.commandsLate_0 = {b.late.data(), b.late.size()};
        const size_t base = size_t{d.bucketCount} * 4;
        if (indirect && mode == 2)
            std::fill_n(b.counts.begin(), base, 0u);
        else
            b.counts.assign(base + (indirect ? 4 : 0), 0u);
        b.shadow.resize(size_t{d.commandCapacity} * 5);
        g.commandsShadow_0 = {b.shadow.data(), b.shadow.size()};
        g.counts_0 = {b.counts.data(), b.counts.size()};
        std::vector<uint32_t> order(d.recordOrder.begin(), d.recordOrder.end());
        g.recordOrder_0 = {order.data(), order.size()};
        if (b.hiz.empty())
            b.hiz.push_back(0.0f);
        g.hiz_0 = {b.hiz.data(), b.hiz.size()};
        CullParams_0 params;
        std::memcpy(&params, d.params, sizeof(params));
        if (coarseReuse >= 0)
            params.options_0 = (params.options_0 & ~32u) | (coarseReuse ? 32u : 0u);
        g.params_0 = &params;
        PushData_0 push{};
        push.mode_0 = mode;
        push.bucketCount_0 = d.bucketCount;
        push.hizValid_0 = hizValid;
        push.pad0_0 = d.commandCapacity;
        push.pad1_0 = indirect ? terrain.RecordCount() : 0u;
        push.sliceFirst_0 = b.sliceFirst;
        push.sliceEnd_0 = b.sliceEnd;
        for (int i = 0; i < 6; i++)
            push.shadowPlanes_0[i] =
                Vector<float, 4>{b.planes[i][0], b.planes[i][1], b.planes[i][2], b.planes[i][3]};
        g.push_0 = &push;
        ComputeVaryingInput vi{};
        vi.startGroupID = {0, 0, 0};
        vi.endGroupID = {(terrain.RecordCount() + 63) / 64, 1, 1};
        if (indirect && mode == 2)
            vi.endGroupID = {b.counts[base + 1], b.counts[base + 2], b.counts[base + 3]};
        csMain(&vi, nullptr, &g);
        if (indirect && mode == 1 && terrain.RecordCount()) {
            ASSERT_LE(b.counts[base], terrain.RecordCount());
            EXPECT_EQ(b.counts[base + 1], (b.counts[base] + 63) / 64);
            EXPECT_EQ(b.counts[base + 2], 1u);
            EXPECT_EQ(b.counts[base + 3], 1u);
        }
    }

    struct Tally {
        uint64_t indices = 0;
        uint32_t commands = 0;
        bool inside = true;
    };
    Tally Count(const gpu::GpuTerrain& terrain, const Buffers& b, bool late) {
        const gpu::GpuTerrain::DebugView d = terrain.Debug();
        Tally t;
        for (uint32_t k = 0; k < d.bucketCount; k++) {
            const auto tally = [&](bool nearStream) {
                const uint32_t n = b.counts[(nearStream ? 3u * d.bucketCount
                                             : late     ? d.bucketCount
                                                        : 0u) +
                                            k];
                const uint32_t base = d.buckets[k * 2] + (nearStream ? d.commandCapacity : 0u),
                               cap = d.buckets[k * 2 + 1];
                if (n > cap)
                    t.inside = false;
                for (uint32_t i = 0; i < std::min(n, cap); i++) {
                    const uint32_t* c = (late ? b.late.data() : b.early.data()) + size_t{base + i} * 5;
                    t.indices += c[0];
                    t.commands++;
                    t.inside &= c[1] == 1;
                }
            };
            tally(false);
            if (!late)
                tally(true);
        }
        return t;
    }
}

// Execute the generated Slang kernel directly. Test every occupancy mask
// against all 27 camera regions, including sparse and subdivided runs.
TEST(TerrainCullCpu, SectionCommands) {
    GlobalParams_0 g{};
    TerrainWire_0 r{};
    r.first_0 = 36;
    r.side_0 = r.maxY_0 = 16;
    r.cave_0 = ~0u;
    g.records_0 = {&r, 1};
    Vector<uint32_t, 2> bucket{0, 32};
    g.buckets_0 = {&bucket, 1};
    uint32_t counts[4]{}, words[160]{};
    g.counts_0 = {counts, 4};
    g.commandsEarly_0 = {words, 160};
    CullParams_0 params{};
    params.recordCount_0 = 1;
    g.params_0 = &params;
    PushData_0 push{};
    push.bucketCount_0 = 1;
    g.push_0 = &push;
    ComputeVaryingInput vi{};
    vi.endGroupID = {1, 1, 1};
    for (unsigned region = 0; region < 27; ++region) {
        unsigned mask = 8;
        for (unsigned axis = 0, value = region; axis < 3; ++axis, value /= 3) {
            const unsigned side = value % 3;
            params.camera_0[axis] = 24.0f * side - 16.0f;
            if (side != 0)
                mask |= 1u << axis;
            if (side != 2)
                mask |= 1u << (6 - axis);
        }
        for (unsigned occupied = 0; occupied < 128; ++occupied) {
            for (unsigned mode = 0; mode < 8; ++mode) {
                const bool local = mode & 1;
                params.options_0 = 1u | (local ? 8u : 0u);
                unsigned total = 0;
                for (unsigned i = 0; i < 7; ++i) {
                    const unsigned size = 6 * (i + 1) + ((mode & 2) ? 98298 : 0);
                    r.faces_0[i] = (occupied & (1u << i)) ? size : 0;
                    total += r.faces_0[i];
                }
                r.flags_0 = (mode & 4) ? 0u : (total << 8) | (occupied << 1);
                counts[0] = 0;
                csMain(&vi, nullptr, &g);
                unsigned offset = r.first_0, run = 0, draws = 0;
                for (unsigned i = 0; i <= 7; ++i) {
                    const unsigned n = i < 7 ? r.faces_0[i] : 0;
                    if (mask & (1u << i))
                        run += n;
                    else if (n || i == 7) {
                        while (run) {
                            const unsigned count = local && run > 98298 ? 98298 : run;
                            const unsigned first = offset - run;
                            const auto* command = words + draws * 5;
                            ASSERT_LT(draws, counts[0]);
                            ASSERT_EQ(command[0], count);
                            ASSERT_EQ(command[1], 1);
                            ASSERT_EQ(command[2], (local ? 0 : first));
                            ASSERT_EQ(command[3], (local ? first / 6 * 4 : 0));
                            ASSERT_EQ(command[4], 0);
                            ++draws;
                            run -= count;
                        }
                    }
                    offset += n;
                }
                ASSERT_EQ(draws, counts[0]);
            }
        }
    }
}

TEST(TerrainCullCpu, ShaderMatchesTheReference) {
    const std::vector<uint8_t> pack = perlin::test::shaderPack();
    gpu::GpuSettings settings;
    settings.api = conduit::api_from_id("null");
    settings.width = settings.height = 64;
    settings.offscreen = true;
    gpu::Gpu g;
    std::string error;
    ASSERT_TRUE(g.Init(settings, pack, &error)) << error;
    gpu::ChunkMeshStore meshes;
    meshes.Init(g);
    gpu::GpuTerrain terrain;
    ASSERT_TRUE(terrain.Init(g, meshes));
    std::mt19937 rng(11);
    uint64_t version = 1;
    for (int cz = -6; cz <= 6; cz++)
        for (int cx = -6; cx <= 6; cx++) {
            Tessellator t;
            t.Begin();
            for (int sy = -2; sy < 4; sy++) {
                t.EnterSection(sy);
                const int n = static_cast<int>(rng() % 30);
                for (int i = 0; i < n; i++) {
                    const RenderLayer layer = rng() % 4 == 0   ? RenderLayer::Cutout
                                              : rng() % 3 == 0 ? RenderLayer::CutoutCull
                                                               : RenderLayer::Solid;
                    Face(t, static_cast<int>(rng() % 6),
                         static_cast<float>(cx * 16 + static_cast<int>(rng() % 16)),
                         static_cast<float>(sy * 16 + static_cast<int>(rng() % 16)),
                         static_cast<float>(cz * 16 + static_cast<int>(rng() % 16)), layer);
                }
            }
            t.End();
            meshes.Update(false, cx, cz, 16, t, version++);
        }

    for (int trial = 0; trial < 25; trial++) {
        const glm::vec3 eye(static_cast<float>(static_cast<int>(rng() % 160) - 80),
                            static_cast<float>(rng() % 60),
                            static_cast<float>(static_cast<int>(rng() % 160) - 80));
        const glm::vec3 at(static_cast<float>(static_cast<int>(rng() % 40) - 20), 0.0f,
                           static_cast<float>(static_cast<int>(rng() % 40) - 20));
        const glm::mat4 vp = glm::perspectiveRH_ZO(glm::radians(80.0f), 1.0f, 0.05f, 500.0f) *
                             glm::lookAt(eye, at, glm::vec3(0, 1, 0));
        gpu::GpuTerrain::FrameInput fi;
        fi.frustum = Frustum::FromViewProjection(vp);
        fi.clipFromWorld = vp;
        fi.camera[0] = eye.x;
        fi.camera[1] = eye.y;
        fi.camera[2] = eye.z;
        fi.cullRadius = trial % 3 == 0 ? 4 : 0;
        fi.caveCulling = false;
        g.BeginFrame();
        if (!terrain.Prepare(fi))
            continue;
        Buffers b;
        Cull(terrain, b, 0, 0);
        const Tally t = Count(terrain, b, false);
        const auto ref = terrain.RunReference(fi, true);
        EXPECT_EQ(t.indices, ref.indices) << "the shader draws exactly what the cpu reference draws";
        EXPECT_EQ(t.commands, ref.commands);
        EXPECT_TRUE(t.inside) << "draws stay inside their bucket and are single instance";
    }

    {
        const glm::vec3 eye(0, 30, -100);
        const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(80.0f), 1.0f, 0.05f, 500.0f);
        const glm::mat4 vp = proj * glm::lookAt(eye, glm::vec3(0, 0, 0), glm::vec3(0, 1, 0));
        glm::mat4 rev = vp;
        for (int c = 0; c < 4; c++)
            rev[c][2] = vp[c][3] - vp[c][2];
        gpu::GpuTerrain::FrameInput fi;
        fi.frustum = Frustum::FromViewProjection(vp);
        fi.clipFromWorld = rev;
        fi.camera[0] = eye.x;
        fi.camera[1] = eye.y;
        fi.camera[2] = eye.z;
        fi.caveCulling = false;
        fi.occlusion = true;
        fi.depthWidth = fi.depthHeight = 256;
        g.BeginFrame();
        EXPECT_TRUE(terrain.Prepare(fi)) << "prepare with occlusion";
        EXPECT_TRUE(terrain.Occluding());
        const gpu::GpuTerrain::DebugView d = terrain.Debug();
        Buffers b;
        std::vector<float> depth(256 * 256);
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++)
                depth[y * 256 + x] = x < 128 ? 0.95f : 0.0f;
        uint32_t total = d.hizOffsets[d.hizLevels - 1] + 1;
        b.hiz.assign(total + 16, 0.0f);
        const bool packed = d.hizOffsets[1] == 9;
        uint32_t sw = 256, sh = 256;
        for (uint32_t level = 0; level < d.hizLevels; level++) {
            const uint32_t dw = std::max(1u, (sw + 1) / 2), dh = std::max(1u, (sh + 1) / 2);
            for (uint32_t y = 0; y < dh; y++)
                for (uint32_t x = 0; x < dw; x++) {
                    float m = 1.0f;
                    for (uint32_t k = 0; k < 4; k++) {
                        const uint32_t sx = std::min(x * 2 + (k & 1), sw - 1),
                                       sy = std::min(y * 2 + (k >> 1), sh - 1);
                        m = std::min(m, depth[sy * sw + sx]);
                    }
                    // Build the full next level in place. Keep only the addressable
                    // corner values in the shader buffer for a packed first mip.
                    depth[y * dw + x] = m;
                    if (!level && packed) {
                        if ((x == 0 || x + 2 >= dw) && (y == 0 || y + 2 >= dh))
                            b.hiz[(y ? y + 3 - dh : 0) * 3 + (x ? x + 3 - dw : 0)] = m;
                    } else {
                        b.hiz[d.hizOffsets[level] + y * dw + x] = m;
                    }
                }
            sw = dw;
            sh = dh;
        }
        Cull(terrain, b, 1, 0);
        EXPECT_EQ(Count(terrain, b, false).commands, 0) << "early pass draws nothing on the first frame";
        Cull(terrain, b, 2, 1);
        const Tally late = Count(terrain, b, true);
        Buffers all;
        Cull(terrain, all, 0, 0);
        const Tally every = Count(terrain, all, false);

        EXPECT_LT(late.commands, every.commands) << "the wall hides some sections, not all";
        EXPECT_GT(late.commands, 0);
        const auto* recs = terrain.RecordData();
        for (uint32_t i = 0; i < terrain.RecordCount(); i++) {
            const auto& r = recs[i];
            if (r.bucket == ~0u)
                continue;
            // A certified empty face set must never enter the depth worklist.
            const auto occupied = (r.flags >> 1) & 0x7fu;
            if (fi.faceCull && (r.flags >> 8) && !(occupied & gpu::GpuTerrain::VisibleFaces(r, fi.camera, 0.5f))) {
                EXPECT_EQ(b.visibility[i], 0u);
                continue;
            }
            if (b.visibility[i])
                continue;
            if (fi.frustum.Test(r.minX, r.minY, r.minZ, r.maxX, r.maxY, r.maxZ) == Frustum::Result::Outside)
                continue;
            for (int k = 0; k < 8; k++) {
                const glm::vec4 p = rev * glm::vec4(k & 1 ? r.maxX : r.minX, k & 2 ? r.maxY : r.minY,
                                                    k & 4 ? r.maxZ : r.minZ, 1.0f);
                ASSERT_GT(p.w, 0.0f);
                const float u = p.x / p.w * 0.5f + 0.5f, z = p.z / p.w;
                ASSERT_LT(u * 256.0f, 128.0f) << "every occluded section is fully behind the wall";
                ASSERT_LT(z, 0.95f);
            }
        }
        Cull(terrain, b, 1, 0);
        const Tally early = Count(terrain, b, false);
        EXPECT_EQ(early.commands, late.commands) << "visible sections move to the early pass next frame";

        // Run the generated shader with and without the optimization on the
        // same inputs. Include records rejected by the coarse predicate and
        // records that were not visible in the previous frame.
        for (int trial = 0; trial < 12; ++trial) {
            Buffers baseline = b;
            for (auto& history : baseline.visibility)
                history = trial == 0 ? 1u : trial == 1 ? 0u : rng() % 2u;
            Buffers optimized = baseline;
            Buffers compact = baseline;
            Cull(terrain, compact, 1, 0, 2);
            Cull(terrain, baseline, 1, 0, 0);
            Cull(terrain, optimized, 1, 0, 1);
            EXPECT_EQ(baseline.early, optimized.early);
            EXPECT_EQ(baseline.early, compact.early);
            EXPECT_TRUE(std::equal(baseline.counts.begin(), baseline.counts.end(), compact.counts.begin()));
            EXPECT_EQ(baseline.counts, optimized.counts);
            Cull(terrain, baseline, 2, trial % 2, 0);
            Cull(terrain, optimized, 2, trial % 2, 1);
            EXPECT_EQ(baseline.late, optimized.late);
            EXPECT_EQ(baseline.counts, optimized.counts);
            EXPECT_EQ(baseline.visibility, optimized.visibility);
            Cull(terrain, compact, 2, trial % 2, 2);
            EXPECT_EQ(baseline.late, compact.late);
            EXPECT_TRUE(std::equal(baseline.counts.begin(), baseline.counts.end(), compact.counts.begin()));
            EXPECT_TRUE(std::equal(baseline.visibility.begin(), baseline.visibility.end(), compact.visibility.begin()));
        }
    }

    {
        Buffers b;
        const float box[6][4] = {{1, 0, 0, 40},  {-1, 0, 0, 40}, {0, 1, 0, 40},
                                 {0, -1, 0, 40}, {0, 0, 1, 40},  {0, 0, -1, 40}};
        std::memcpy(b.planes, box, sizeof(box));
        uint64_t expected = 0;
        for (uint32_t i = 0; i < terrain.RecordCount(); i++) {
            const auto& r = terrain.RecordData()[i];
            if (r.bucket != ~0u && r.maxX >= -40 && r.minX <= 40 && r.maxY >= -40 && r.minY <= 40 &&
                r.maxZ >= -40 && r.minZ <= 40)
                expected++;
        }
        const gpu::GpuTerrain::DebugView d = terrain.Debug();
        uint64_t got = 0;
        for (uint32_t slice = 0; slice < 2; slice++) {
            b.sliceFirst = terrain.RecordCount() * slice / 2;
            b.sliceEnd = terrain.RecordCount() * (slice + 1) / 2;
            Cull(terrain, b, 3, 0);
            for (uint32_t k = 0; k < d.bucketCount; k++) {
                const uint32_t n = b.counts[d.bucketCount * 2 + k];
                got += n;
                for (uint32_t i = 0; i < n; i++)
                    EXPECT_EQ(b.shadow[size_t{d.buckets[k * 2] + i} * 5 + 1], 1);
            }
        }

        EXPECT_EQ(got, expected) << "shadow caster culling keeps exactly the sections in the light box";
    }

    terrain.Shutdown();
    meshes.Shutdown();
    g.Shutdown();
}
