#include <slang-cpp-prelude.h>

namespace vv {
#include "vv_fast_paths_cpu.cpp"
}

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace {
    // Reads single texels and counts how often.
    struct Texels final : ITexture {
        int size = 256;
        bool repeat = false;
        std::vector<Vector<float, 4>> data = std::vector<Vector<float, 4>>(size_t{256} * 256);
        uint64_t reads = 0;

        TextureDimensions GetDimensions(int) override {
            TextureDimensions d;
            d.reset();
            d.width = d.height = static_cast<uint32_t>(size);
            return d;
        }
        void Load(const int32_t*, void*, size_t) override {
            std::abort();
        }
        void Sample(SamplerState, const float*, void*, size_t) override {
            std::abort();
        }
        void SampleLevel(SamplerState, const float* uv, float, void* out, size_t bytes) override {
            reads++;
            int at[2];
            for (int i = 0; i < 2; i++) {
                const int texel = static_cast<int>(std::floor(uv[i] * static_cast<float>(size)));
                at[i] = repeat ? ((texel % size) + size) % size : std::clamp(texel, 0, size - 1);
            }
            std::memcpy(out, &data[static_cast<size_t>(at[1] * size + at[0])], bytes);
        }
        void Fill(const std::function<Vector<float, 4>(int, int)>& texel) {
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    data[static_cast<size_t>(y * size + x)] = texel(x, y);
        }
    };

    struct World {
        vv::SLANG_ParameterGroup_Uniforms_natural_0 uniforms{};
        Texels clouds, shadow, shadowB, entities, tint, other;
        std::vector<vv::Query_0> queries;

        std::vector<Vector<float, 4>> Run(uint32_t plain) {
            vv::GlobalParams_0 g{};
            g.Uniforms_0 = &uniforms;
            g.s_clouds_0.texture = &clouds;
            g.s_shadow_0.texture = &shadow;
            g.s_shadowB_0.texture = &shadowB;
            g.s_shadowEnt_0.texture = &entities;
            g.s_shadowTint_0.texture = g.s_shadowTintB_0.texture = &tint;
            std::vector<Vector<float, 4>> out(queries.size());
            g.queries_0 = {queries.data(), queries.size()};
            g.results_0 = {out.data(), out.size()};
            g.plain_0 = {&plain, 1};
            ComputeVaryingInput vi{};
            vi.endGroupID = {static_cast<uint32_t>(queries.size()), 1, 1};
            clouds.reads = shadow.reads = shadowB.reads = entities.reads = 0;
            vv::csMain(&vi, nullptr, &g);
            return out;
        }

        // Returns how many results are unlike the plain version, which skips nothing.
        size_t Differences(Texels& counted, uint64_t& plainReads, uint64_t& reads) {
            const auto expected = Run(1);
            plainReads += counted.reads;
            const auto actual = Run(0);
            reads += counted.reads;
            size_t wrong = 0;
            for (size_t i = 0; i < actual.size(); i++)
                for (int c = 0; c < 4; c++)
                    if (std::memcmp(&expected[i][c], &actual[i][c], sizeof(float)) &&
                        expected[i][c] != actual[i][c]) {
                        wrong++;
                        break;
                    }
            return wrong;
        }
    };

    using Random = std::mt19937;
    float Between(Random& random, float a, float b) {
        return std::uniform_real_distribution<float>(a, b)(random);
    }

    void CloudsAndSun(World& world, Random& random, int variant) {
        auto& u = world.uniforms;
        world.clouds.repeat = true;
        const uint32_t density = 2 + random() % 4;
        world.clouds.Fill([&](int x, int y) {
            const bool cloud = ((x / 7 + y / 5) * 2654435761u >> 16) % density == 0;
            const float v = cloud ? 1.0f : 0.0f;
            return Vector<float, 4>{v, v, v, v};
        });
        const float cell = variant % 2 ? 12.0f : 16.0f;
        u.u_cloudOffset_0 = {0, 0, 0, cell};
        u.u_cloudMap_0 = {Between(random, 0, 3000), 3.96f, 1.0f / (cell * 256.0f), 1.0f / (cell * 256.0f)};
        u.u_skyParams_0 = {192.33f, 0, 1, 0};
        const float height = variant % 5 == 0 ? 0.03f : Between(random, -0.9f, 0.99f);
        const float flat = std::sqrt(1 - height * height);
        u.u_sunDir_0 = {flat * 0.8f, height, flat * 0.6f, 0};
        u.u_time_0 = {Between(random, 0, 100), variant % 3 ? 1.0f : 0.6f, 0, 0};
        u.u_packSettings_0[1] = {1, 1, 1, 1};
        u.u_packSettings_0[2] = {2, 1, variant % 4 == 1 ? 0.0f : 1.0f, 1};
        u.u_packSettings_0[3] = {static_cast<float>(variant % 4), 1, 0.9f, 2};
        u.u_packSettings_0[4] = {1, variant % 3 == 2 ? 12.0f : 4.0f, 1.2f, 1};
        u.u_packSettings_0[6] = {1, 1, 1, 1};
        u.u_packSettings_0[7] = {0, 0, 1, 1};
    }
}

TEST(VibrantFastPaths, CloudsMatchTheMarchThatReadsEveryStep) {
    Random random(11);
    World world;
    uint64_t plain = 0, reads = 0;
    for (int variant = 0; variant < 24; variant++) {
        CloudsAndSun(world, random, variant);
        world.queries.clear();
        for (int i = 0; i < 3000; i++) {
            const float y = Between(random, i % 3 ? -0.05f : -1.0f, 1.0f), turn = Between(random, 0, 6.2831f);
            const float flat = std::sqrt(std::max(0.0f, 1 - y * y));
            const float eye = i % 7 ? Between(random, 40, 150) : Between(random, 185, 215);
            world.queries.push_back(
                {{Between(random, -4000, 4000), eye, Between(random, -4000, 4000), 0.0f},
                 {std::cos(turn) * flat, y, std::sin(turn) * flat, i % 2 ? 14.0f : 4.0f}});
        }
        EXPECT_EQ(world.Differences(world.clouds, plain, reads), 0u) << "variant " << variant;
    }
    EXPECT_LT(reads * 2, plain);
    RecordProperty("plain_reads", std::to_string(plain));
    RecordProperty("reads", std::to_string(reads));
}

TEST(VibrantFastPaths, CloudShadowsMatch) {
    Random random(12);
    World world;
    uint64_t plain = 0, reads = 0;
    for (int variant = 0; variant < 24; variant++) {
        CloudsAndSun(world, random, variant);
        world.queries.clear();
        for (int i = 0; i < 2000; i++)
            world.queries.push_back(
                {{Between(random, -4000, 4000), Between(random, -60, 260), Between(random, -4000, 4000), 1.0f},
                 {0, 1, 0, 1}});
        EXPECT_EQ(world.Differences(world.clouds, plain, reads), 0u) << "variant " << variant;
    }
    EXPECT_LT(reads, plain);
}

TEST(VibrantFastPaths, MobShadowsAreOnlyReadWhereTheSunShines) {
    Random random(13);
    World world;
    uint64_t plain = 0, reads = 0;
    for (int variant = 0; variant < 24; variant++) {
        CloudsAndSun(world, random, variant);
        auto& u = world.uniforms;
        const auto blocks = [&](uint32_t salt, uint32_t every) {
            return [salt, every](int x, int y) {
                const bool solid = ((x / 9 * 31 + y / 6 + salt) * 2654435761u >> 15) % every == 0;
                const float depth = solid ? 0.35f : 1.0f;
                return Vector<float, 4>{depth, 0, 0, 1};
            };
        };
        world.shadow.Fill(blocks(random(), 2));
        world.shadowB.Fill(blocks(random(), 2));
        world.entities.Fill(blocks(random(), 5));
        world.tint.Fill([](int x, int y) {
            return Vector<float, 4>{0.9f, x % 5 * 0.2f, 0.5f, y % 3 ? 1.0f : 0.4f};
        });
        for (auto* matrix : {&u.u_shadowMtx_0, &u.u_shadowMtxB_0, &u.u_shadowMtxE_0}) {
            matrix->data_0[0] = {1.0f / 64, 0, 0, 0};
            matrix->data_0[1] = {0.002f, 0.001f, -1.0f / 128, 0};
            matrix->data_0[2] = {0, 1.0f / 64, 0, 0};
            matrix->data_0[3] = {0.5f, 0.5f, 0.5f, 1};
        }
        u.u_shadowInfo_0 = {1.0f / 256, 64, 128, 1};
        u.u_shadowInfoB_0 = {1.0f / 256, 64, 128, variant % 3 == 0 ? 0.4f : 0.0f};
        u.u_shadowInfoE_0 = {1.0f / 256, 64, 128, variant % 6 == 5 ? 0.0f : 1.0f};
        u.u_packEffects_0 = {variant % 2 ? 1.0f : 0.0f, 0, 0, 0};
        world.queries.clear();
        for (int i = 0; i < 2000; i++)
            world.queries.push_back(
                {{Between(random, -34, 34), Between(random, -30, 30), Between(random, -34, 34), 2.0f},
                 {0, 1, 0, Between(random, 0, 1)}});
        EXPECT_EQ(world.Differences(world.entities, plain, reads), 0u) << "variant " << variant;
    }
    EXPECT_LT(reads, plain);
    RecordProperty("plain_reads", std::to_string(plain));
    RecordProperty("reads", std::to_string(reads));
}
