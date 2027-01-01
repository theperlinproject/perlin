#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasMipCache.hpp"
#include "client/systems/renderer/SoftwareRayVolume.hpp"
#include "util/ThreadPool.hpp"

#include "../support/ShaderPack.hpp"
#include "../support/TempDirectory.hpp"
#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

using namespace perlin;

namespace {
    struct Pixel {
        int r, g, b;
    };

    Pixel At(const std::vector<uint8_t>& rgba, uint32_t w, uint32_t x, uint32_t y) {
        const uint8_t* p = rgba.data() + (static_cast<size_t>(y) * w + x) * 4;
        return {p[0], p[1], p[2]};
    }

    bool Red(Pixel p) {
        return p.r > 150 && p.g < 90 && p.b < 90;
    }
    bool Background(Pixel p) {
        return p.b > 150 && p.r < 90 && p.g < 90;
    }

    FrameParams MakeFrame(const glm::vec3& eye, const glm::vec3& target, const glm::vec3& up, uint32_t w,
                          uint32_t h) {
        FrameParams f{};
        const glm::mat4 view = glm::lookAt(eye, target, up);
        const glm::mat4 proj = glm::perspectiveRH_ZO(
            glm::radians(70.0f), static_cast<float>(w) / static_cast<float>(h), 0.1f, 200.0f);
        const glm::mat4 vp = proj * view;
        std::memcpy(f.viewProjection, glm::value_ptr(vp), sizeof(f.viewProjection));
        std::memcpy(f.skyViewProjection, glm::value_ptr(vp), sizeof(f.skyViewProjection));
        std::memcpy(f.view, glm::value_ptr(view), sizeof(f.view));
        std::memcpy(f.projection, glm::value_ptr(proj), sizeof(f.projection));
        f.cameraPosition[0] = eye.x;
        f.cameraPosition[1] = eye.y;
        f.cameraPosition[2] = eye.z;
        f.fogColor[2] = 1.0f;
        f.fogColor[3] = 1.0f;
        f.environmentalFogStart = 1000.0f;
        f.environmentalFogEnd = 2000.0f;
        f.renderDistanceFogStart = 1000.0f;
        f.renderDistanceFogEnd = 2000.0f;
        f.skyFogEnd = 2000.0f;
        f.cloudFogEnd = 2000.0f;
        f.renderScale = 1.0f;
        f.frameGen = 0;
        f.timeSeconds = 1.0f;
        std::memset(f.lightmap, 255, sizeof(f.lightmap));
        return f;
    }

    bool Frame(RenderContext_rhi& ctx, const FrameParams& f, std::vector<uint8_t>& rgba, uint32_t& w,
               uint32_t& h) {
        ctx.BeginFrame(f);
        ctx.DrawChunkMeshes(Frustum::FromViewProjection(glm::make_mat4(f.viewProjection)),
                            f.cameraPosition[0], f.cameraPosition[2]);
        ctx.EndFrame();
        return ctx.ReadBackFrame(rgba, w, h);
    }
}

namespace perlin {
    void TestSetBundledPack(bool on);
    void TestSetPathTracing(bool on);
}

namespace {
    void WriteText(const std::filesystem::path& file, const std::string& text) {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    }

    void WriteSyntheticPack(const std::filesystem::path& root) {
        const std::string vertexTerrain =
            "#version 120\nvarying vec2 texcoord;\nvarying vec4 glcolor;\nattribute vec4 mc_Entity;\n"
            "void main() { gl_Position = ftransform(); texcoord = (gl_TextureMatrix[0] * "
            "gl_MultiTexCoord0).xy; glcolor = gl_Color; }\n";
        const std::string fragmentTerrain =
            "#version 120\nuniform sampler2D texture;\nvarying vec2 texcoord;\nvarying vec4 glcolor;\n/* "
            "DRAWBUFFERS:0 */\n"
            "void main() { gl_FragData[0] = texture2D(texture, texcoord) * glcolor; }\n";
        const std::string vertexScreen = "#version 120\nvarying vec2 texcoord;\nvoid main() { gl_Position = "
                                         "ftransform(); texcoord = gl_MultiTexCoord0.xy; }\n";
        const std::string fragmentComposite =
            "#version 120\nuniform sampler2D colortex0;\nuniform sampler2D colortex4;\n"
            "varying vec2 texcoord;\n/* DRAWBUFFERS:04 */\n"
            "void main() { vec4 c = texture2D(colortex0, texcoord); "
            "gl_FragData[0] = vec4(c.g, c.r, c.b, 1.0); "
            "gl_FragData[1] = vec4(0.0, texture2D(colortex4, vec2(0.001)).r, 0.0, 1.0); }\n";
        const std::string fragmentFinal =
            "#version 120\nuniform sampler2D colortex0;\nuniform sampler2D colortex4;\nvarying vec2 texcoord;\n"
            "void main() { vec4 c = texture2D(colortex0, texcoord); "
            "gl_FragColor = vec4(c.r, c.g * texture2D(colortex4, texcoord).g, c.b, 1.0); }\n";
        WriteText(root / "shaders/shaders.properties",
                  "texture.composite.colortex4=minecraft:textures/atlas/blocks.png\n"
                  "flip.composite1.colortex0=true\nclear.colortex4=false\n");
        WriteText(root / "shaders/gbuffers_terrain.vsh", vertexTerrain);
        WriteText(root / "shaders/gbuffers_terrain.fsh", fragmentTerrain);
        WriteText(root / "shaders/composite.vsh", vertexScreen);
        WriteText(root / "shaders/composite.fsh", fragmentComposite);
        WriteText(root / "shaders/composite1.vsh", vertexScreen);
        WriteText(root / "shaders/composite1.fsh",
                  "#version 120\n/* DRAWBUFFERS:0 */\nvoid main() { gl_FragData[0] = vec4(1,0,1,1); }\n");
        WriteText(root / "shaders/final.vsh", vertexScreen);
        WriteText(root / "shaders/final.fsh", fragmentFinal);
    }

    void WriteShadowPack(const std::filesystem::path& root) {
        WriteSyntheticPack(root);
        WriteText(root / "shaders/shadow.vsh",
                  "#version 120\nvarying vec2 texcoord;\nvoid main() { gl_Position = ftransform(); texcoord "
                  "= (gl_TextureMatrix[0] * gl_MultiTexCoord0).xy; }\n");
        WriteText(root / "shaders/shadow.fsh",
                  "#version 120\nuniform sampler2D texture;\nvarying vec2 texcoord;\n"
                  "void main() { gl_FragData[0] = texture2D(texture, texcoord); }\n");
        WriteText(root / "shaders/gbuffers_terrain.vsh",
                  "#version 120\nvarying vec3 viewPos;\nvoid main() { vec4 v = gl_ModelViewMatrix * "
                  "gl_Vertex; viewPos = v.xyz; gl_Position = gl_ProjectionMatrix * v; }\n");
        WriteText(root / "shaders/gbuffers_terrain.fsh",
                  "#version 120\nuniform sampler2DShadow shadowtex0;\nuniform mat4 "
                  "gbufferModelViewInverse;\nuniform mat4 shadowModelView;\n"
                  "uniform mat4 shadowProjection;\nvarying vec3 viewPos;\n/* DRAWBUFFERS:0 */\n"
                  "void main() {\n"
                  "    vec4 feet = gbufferModelViewInverse * vec4(viewPos, 1.0);\n"
                  "    vec4 sp = shadowProjection * (shadowModelView * feet);\n"
                  "    sp.xyz = sp.xyz * 0.5 + 0.5;\n"
                  "    float lit = shadow2D(shadowtex0, vec3(sp.xy, sp.z - 0.003)).r;\n"
                  "    gl_FragData[0] = vec4(0.0, lit, 0.0, 1.0);\n"
                  "}\n");
    }
}

namespace {
    // With a list of required devices a missing feature is a failure.
#ifdef PERLIN_REQUIRE_INDEXED_ATLAS_TEST
    constexpr bool indexedAtlasRequired = true;
#else
    constexpr bool indexedAtlasRequired = false;
#endif

    void IndexedAtlasRegression(RenderContext_rhi& ctx) {
        auto& gpu = ctx.Gpu();
        const int referenceProgram = gpu.Program("terrain_solid");
        const int indexedProgram = gpu.IndexedAtlasProgram(referenceProgram);
        if (gpu.Caps().limits.max_texture_layers < 2048 ||
            !gpu::IndexedAtlasSupported(gpu.Api(), gpu.Caps(), gpu.Library().texture_slots().size())) {
            ASSERT_FALSE(indexedAtlasRequired) << "the device cannot index textures";
            GTEST_SKIP() << "indexed atlas requires native descriptor indexing and sufficient device limits";
        }
        ASSERT_GE(indexedProgram, 0) << "supported device did not create indexed shader variant/layout";
        // Use four different atlas pages and several nonconstant texels per
        // page. Exercise both filtering modes, reload the atlas, and compare
        // the actual rendered bytes rather than a CPU model of the shader.
        constexpr int tilePx = 4, tileCount = 6145;
        constexpr uint32_t pageTiles = 2048;
        constexpr float grid = static_cast<float>(BlockLibrary::kAtlasTiles);
        BlockLibrary::SetLiveTilePx(tilePx);
        std::vector<uint8_t> pixels(static_cast<size_t>(tileCount) * tilePx * tilePx * 4, 255);
        Tessellator tess;
        tess.Begin();
        tess.EnterSection(0);
        const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        for (uint32_t page = 0; page < 4; ++page) {
            const float x = (page & 1u) ? 0.0f : -2.0f;
            const float z = (page & 2u) ? 0.0f : -2.0f;
            const float quad[4][3] = {{x, 0, z}, {x + 2, 0, z}, {x + 2, 0, z + 2}, {x, 0, z + 2}};
            const uint32_t tile = page * pageTiles;
            const float u = (float(tile % BlockLibrary::kAtlasTiles) + 0.125f) / grid;
            const float v = (float(tile / BlockLibrary::kAtlasTiles) + 0.125f) / grid;
            constexpr float span = 0.75f / grid;
            const float uv[4][2] = {{u, v}, {u + span, v}, {u + span, v + span}, {u, v + span}};
            tess.AddQuad(quad, colors, uv, false, 15.0f, 15.0f);
        }
        tess.End();
        ctx.UpdateChunkMesh(0, 0, tess, 1);
        for (unsigned pass = 0; pass < 2; ++pass) {
            for (unsigned page = 0; page < 4; ++page)
                for (unsigned pixel = 0; pixel < tilePx * tilePx; ++pixel) {
                    auto* rgba = pixels.data() + (page * pageTiles * tilePx * tilePx + pixel) * 4;
                    rgba[0] = static_cast<uint8_t>(35 + 60 * page + 7 * (pixel % 4));
                    rgba[1] = static_cast<uint8_t>(210 - 50 * page + 8 * pass);
                    rgba[2] = static_cast<uint8_t>(35 + 8 * pixel);
                }
            ctx.UploadAtlas(pixels.data(), tilePx, tileCount);
            for (bool minifying : {false, true})
                for (bool rgss : {false, true}) {
                    auto f = MakeFrame({0, minifying ? 80.0f : 3.0f, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
                    f.rgss = rgss;
                    std::vector<uint8_t> reference, candidate;
                    uint32_t rw = 0, rh = 0, cw = 0, ch = 0;
                    EXPECT_TRUE(Frame(ctx, f, candidate, cw, ch))
                        << "automatic indexed atlas framebuffer readback";
                    EXPECT_TRUE(ctx.IndexedAtlasPrepared())
                        << "automatic draw selected indexed pipeline and descriptor group";
                    gpu.SetIndexedAtlasEnabled(false);
                    EXPECT_TRUE(Frame(ctx, f, reference, rw, rh)) << "legacy atlas framebuffer readback";
                    EXPECT_FALSE(ctx.IndexedAtlasPrepared()) << "reference draw used legacy bindings";
                    gpu.SetIndexedAtlasEnabled(true);
                    EXPECT_EQ(rw, cw) << "four-page atlas framebuffer is byte-identical";
                    EXPECT_EQ(rh, ch);
                    EXPECT_FALSE(reference.empty());
                    EXPECT_EQ(reference, candidate);
                    if (!minifying && rw >= 64 && rh >= 64 &&
                        reference.size() == static_cast<size_t>(rw) * rh * 4) {
                        std::array<int, 4> reds{};
                        for (unsigned i = 0; i < 4; ++i)
                            reds[i] = At(reference, rw, (i & 1) ? rw / 2 + 16 : rw / 2 - 16,
                                         (i & 2) ? rh / 2 + 16 : rh / 2 - 16)
                                          .r;
                        std::ranges::sort(reds);
                        EXPECT_EQ(std::adjacent_find(reds.begin(), reds.end()), reds.end())
                            << "all four material pages contributed distinct colors";
                        EXPECT_GT(reds.front(), 10);
                    }
                }
        }
        const auto keys = gpu.PipelineKeys();
        EXPECT_TRUE(std::ranges::any_of(keys, [&](const auto& k) {
            return k.program == indexedProgram && gpu.PipelineReady(k);
        })) << "native indexed terrain pipeline is ready";
        BlockLibrary::SetLiveTilePx(16);
    }
}

namespace {
    // The packed layout must sample the same texels as one tile per layer: across tile edges,
    // for repeated coordinates, in every mip and after an animated tile is replaced.
    void PackedAtlasRegression(RenderContext_rhi& ctx) {
        constexpr int tilePx = 16, tileCount = 1400;
        ThreadPool workers(2);
        constexpr float grid = static_cast<float>(BlockLibrary::kAtlasTiles);
        BlockLibrary::SetLiveTilePx(tilePx);
        std::vector<uint8_t> pixels(static_cast<size_t>(tileCount) * tilePx * tilePx * 4, 255);
        for (size_t i = 0; i < pixels.size(); i += 4) {
            const size_t tile = i / 4 / (tilePx * tilePx), pixel = i / 4 % (tilePx * tilePx);
            pixels[i] = static_cast<uint8_t>(tile * 37 + pixel % tilePx * 11);
            pixels[i + 1] = static_cast<uint8_t>(tile * 91 + pixel / tilePx * 13);
            pixels[i + 2] = static_cast<uint8_t>(tile * 5 + pixel * 3);
        }
        const std::vector<uint8_t> replacement(static_cast<size_t>(tilePx) * tilePx * 4, 200);
        const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        Tessellator tess;
        tess.Begin();
        tess.EnterSection(0);
        const int shown[4] = {0, 250, 487, 1399};
        for (int i = 0; i < 4; ++i) {
            const float x = (i & 1) ? 0.0f : -2.0f, z = (i & 2) ? 0.0f : -2.0f;
            const float quad[4][3] = {{x, 0, z}, {x + 2, 0, z}, {x + 2, 0, z + 2}, {x, 0, z + 2}};
            const float u = static_cast<float>(shown[i] % BlockLibrary::kAtlasTiles) / grid;
            const float v = static_cast<float>(shown[i] / BlockLibrary::kAtlasTiles) / grid;
            constexpr float span = 1.0f / grid;
            const float uv[4][2] = {{u, v}, {u + span, v}, {u + span, v + span}, {u, v + span}};
            tess.AddQuad(quad, colors, uv, false, 15.0f, 15.0f);
        }
        tess.End();
        ctx.UpdateChunkMesh(0, 0, tess, 1);
        for (const float height : {3.0f, 24.0f, 90.0f})
            for (const bool rgss : {false, true}) {
                std::array<std::vector<uint8_t>, 2> image;
                for (const int packed : {0, 1}) {
                    ctx.LimitAtlasLayers(packed ? 256 : 0);
                    // Upload in two steps, as a phone does, and then animate one of the visible tiles.
                    ctx.UploadAtlasPrefix(pixels.data(), tilePx, 700, tileCount);
                    EXPECT_TRUE(ctx.AppendAtlasTiles(pixels.data(), tilePx, 700, tileCount))
                        << "the second atlas batch is appended";
                    if (packed) {
                        // Prime the previous base, then replace it in a worker batch.
                        // Subsequent updates must compare against the pre-write pixels.
                        constexpr size_t tileBytes = tilePx * tilePx * 4;
                        ctx.UpdateAtlasRegion(shown[1], pixels.data() + tileBytes * shown[1]);
                        std::vector<RenderContext::AtlasUpdate> updates;
                        for (int i = 0; i < 128; ++i)
                            updates.push_back({i, pixels.data() + tileBytes * i});
                        updates.push_back({shown[1], replacement.data()});
                        ctx.UpdateAtlasRegions(updates, workers);
                        ctx.UpdateAtlasRegions(updates, workers);
                    } else {
                        ctx.UpdateAtlasRegion(shown[1], replacement.data());
                    }
                    auto frame = MakeFrame({0, height, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
                    frame.rgss = rgss;
                    uint32_t w = 0, h = 0;
                    EXPECT_TRUE(Frame(ctx, frame, image[packed], w, h))
                        << "atlas layout framebuffer readback";
                }
                EXPECT_FALSE(image[0].empty()) << "a device with 256 texture layers draws the same blocks";
                EXPECT_EQ(image[0], image[1]);
            }
        ctx.LimitAtlasLayers(0);
    }
}

class GpuContextTest : public testing::Test {
protected:
    void SetUp() override {
        start(true);
        if (IsSkipped())
            return;
        for (size_t i = 0; i < tile.size(); i += 4) {
            tile[i] = 255;
            tile[i + 3] = 255;
        }
        ctx.UploadAtlas(tile.data(), 16, 1);
    }
    void TearDown() override {
        ctx.Shutdown();
    }
    void start(bool asyncPipelines) {
        const char* api = std::getenv("PERLIN_TEST_GPU");
        settings.api = api ? conduit::api_from_id(api) : conduit::api::vulkan;
        settings.width = 128;
        settings.height = 96;
        settings.offscreen = true;
        settings.validation = true;
        settings.asyncPipelines = asyncPipelines;
        std::string error;
        if (!ctx.InitializeOffscreen(settings, perlin::test::shaderPack(), &error))
            GTEST_SKIP() << "no device: " << error;
    }

    gpu::GpuSettings settings;
    RenderContext_rhi ctx;
    std::vector<uint8_t> tile = std::vector<uint8_t>(16 * 16 * 4);
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
};

// Runs once per api, which the environment names.
class IndexedAtlasPixels : public GpuContextTest {
protected:
    void SetUp() override {
        if (!std::getenv("PERLIN_TEST_GPU"))
            GTEST_SKIP() << "set PERLIN_TEST_GPU to vulkan or d3d12";
        start(false);
    }
};

TEST_F(IndexedAtlasPixels, MatchTheReferenceDraw) {
    IndexedAtlasRegression(ctx);
}

TEST(MetalSkinning, MixedMeshesAndOffsetFallbackMatchSeparateDispatches) {
    if (!std::ranges::contains(conduit::compiled_apis(), conduit::api::metal))
        GTEST_SKIP() << "Metal unavailable";
    gpu::GpuSettings settings;
    settings.api = conduit::api::metal;
    settings.width = 128;
    settings.height = 96;
    settings.validation = true;
    settings.asyncPipelines = false;
    RenderContext_rhi ctx;
    std::string error;
    if (!ctx.InitializeOffscreen(settings, perlin::test::shaderPack(), &error))
        GTEST_SKIP() << "no Metal device: " << error;
    const auto frame = MakeFrame({0, 0, 3}, {0, 0, 0}, {0, 1, 0}, settings.width, settings.height);
    ctx.BeginFrame(frame);
    std::array<uint32_t, 2> pooled{}, separate{};
    for (uint32_t i = 0; i < 2; ++i) {
        std::vector<SkinVertex> vertices;
        const float left = i ? 0.25f : -1.25f;
        for (uint32_t q = 0; q <= i; ++q) {
            const float x = left + q * 0.5f;
            vertices.push_back({x, -0.5f, 0, 0, 0, 0, 1, 0, 0});
            vertices.push_back({x + 0.5f, -0.5f, 0, 1, 0, 0, 1, 0, 0});
            vertices.push_back({x + 0.5f, 0.5f, 0, 1, 1, 0, 1, 0, 0});
            vertices.push_back({x, 0.5f, 0, 0, 1, 0, 1, 0, 0});
        }
        const auto count = static_cast<uint32_t>(vertices.size());
        pooled[i] = ctx.UiCreateSkin(vertices.data(), count);
        if (!pooled[i])
            GTEST_SKIP() << "GPU skinning disabled";
        // Bone 1 has the same transform but forces the ordinary per-vertex shader.
        vertices[0].bone = 1;
        separate[i] = ctx.UiCreateSkin(vertices.data(), count);
        ASSERT_NE(separate[i], 0u);
    }
    const auto pose = [&](uint32_t skin, uint32_t i) {
        const auto transform = glm::translate(glm::mat4(1), glm::vec3(i ? 0.25f : -0.25f, 0, 0));
        const std::array bones{transform, transform};
        SkinDraw draw;
        draw.bones = glm::value_ptr(bones[0]);
        draw.boneCount = 2;
        draw.shading = FaceShading::Bedrock;
        draw.flat = i == 0;
        draw.light[0] = draw.light[2] = 0;
        if (draw.flat)
            draw.tint[1] = draw.tint[2] = 0;
        return ctx.UiCreateSkinnedFrameMesh(skin, draw);
    };
    // The first request sizes the output buffer for the next frame.
    pose(pooled[0], 0);
    ASSERT_TRUE(ctx.EndFrame());
    // Alternate what occupies output offset zero so stale vertices cannot pass.
    std::array<std::vector<uint8_t>, 2> reference;
    for (const auto& skins : {separate, pooled}) {
        for (uint32_t start : {0u, 1u}) {
            ctx.BeginFrame(frame);
            for (uint32_t i = start; i < 2; ++i) {
                UiDraw draw;
                draw.material = DrawMaterial::Entity;
                draw.depth = true;
                draw.premultiplied = false;
                draw.mesh = pose(skins[i], i);
                ASSERT_NE(draw.mesh, 0u);
                ctx.UiSubmit(UiLayer::World, draw);
                if (i == 0) {
                    ctx.UiDestroySkin(skins[i]);
                    EXPECT_FALSE(ctx.UiSkinValid(skins[i]));
                }
            }
            ASSERT_TRUE(ctx.EndFrame());
            std::vector<uint8_t> pixels;
            uint32_t width = 0, height = 0;
            ASSERT_TRUE(ctx.ReadBackFrame(pixels, width, height));
            ASSERT_EQ(width, settings.width);
            ASSERT_EQ(height, settings.height);
            if (!start)
                EXPECT_TRUE(Red(At(pixels, width, width / 2 - 23, height / 2)));
            EXPECT_GT(At(pixels, width, width / 2 + 23, height / 2).g, 150);
            if (reference[start].empty())
                reference[start] = std::move(pixels);
            else
                EXPECT_EQ(pixels, reference[start]);
        }
    }
}

TEST(AtlasAnimation, CacheBorrowsOnlyUnmodifiedBasePixels) {
    using namespace perlin::gpu;
    std::vector<uint8_t> pixels(64 * 64 * 4, 255);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i] = static_cast<uint8_t>(i / 4);
        pixels[i + 3] = static_cast<uint8_t>(1 + i % 255);
    }
    const auto full = BuildTileMips(64, pixels.data(), TileBase::Copy);
    auto compact = BuildTileMips(64, pixels.data(), TileBase::BorrowUnchanged);
    ASSERT_EQ(compact.size(), 7u);
    EXPECT_TRUE(compact.front().empty());
    EXPECT_LE(AnimatedMipCache::Payload(compact) + pixels.size(), AnimatedMipCache::Payload(full));
    compact.front() = pixels;
    EXPECT_EQ(compact, full);

    // The transparent corner picks up colour from all three neighbours. Only two
    // neighbours have enough coverage to contribute RGB to the smaller mip.
    const std::vector<uint8_t> cutout{255, 0, 0, 0, 0, 30, 0, 128, 0, 0, 80, 129, 60, 0, 0, 255};
    const auto bled = BuildTileMips(2, cutout.data(), TileBase::BorrowUnchanged);
    ASSERT_EQ(bled.size(), 2u);
    EXPECT_EQ(bled.front(),
              (std::vector<uint8_t>{20, 10, 26, 0, 0, 30, 0, 128, 0, 0, 80, 129, 60, 0, 0, 255}));
    EXPECT_EQ(bled.back(), (std::vector<uint8_t>{30, 0, 40, 128}));
    EXPECT_EQ(bled, BuildTileMips(2, cutout.data(), TileBase::Copy));
}

TEST(GpuContext, TopFacesPointUp) {
    for (bool diagonal : {false, true}) {
        Tessellator tess;
        const float top[4][3] = {{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}};
        const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
        tess.Begin();
        tess.AddQuad(top, colors, uv, diagonal, 0, 15);
        tess.End();
        SCOPED_TRACE(testing::Message() << (diagonal ? "alternate triangle diagonal preserves upward normals"
                                                     : "top face normal points upward"));

        for (const Vertex& vertex : tess.Vertices())
            EXPECT_EQ(((vertex.normal >> 8) & 255), 255);
    }
}

TEST_F(GpuContextTest, FailedChunkUploadKeepsTheLastPublishedMesh) {
    Tessellator mesh;
    mesh.Begin();
    const float top[4][3] = {{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}};
    const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
    mesh.AddQuad(top, colors, uv, false, 15, 15);
    mesh.End();

    gpu::ChunkMeshStore store;
    store.Init(ctx.Gpu());
    ctx.BeginFrame(MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96));
    ASSERT_TRUE(store.Update(false, 0, 0, 16, mesh, 1));
    ctx.EndFrame();
    auto backup = store.Save();
    ctx.Gpu().Dev().wait_idle();
    store.ReleaseGpu();

    EXPECT_FALSE(store.Update(false, 0, 0, 16, mesh, 2));
    EXPECT_EQ(store.Chunks(), 1u) << "a failed replacement keeps the last published column";
    EXPECT_TRUE(store.Load(std::move(backup)));
    EXPECT_TRUE(store.Update(false, 0, 0, 16, mesh, 2));
    store.Shutdown();
}

TEST_F(GpuContextTest, UiTextureBecomesReadyAfterUpload) {
    using Status = RenderContext::UiTextureStatus;
    const auto id = ctx.UiCreateTexture(16, 16, tile.data(), true);
    ASSERT_NE(id, 0u);
    EXPECT_EQ(ctx.UiTextureState(id), Status::Pending);
    ctx.BeginFrame(MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96));
    ctx.EndFrame();
    EXPECT_EQ(ctx.UiTextureState(id), Status::Ready);
    ctx.UiDestroyTexture(id);
    EXPECT_EQ(ctx.UiTextureState(id), Status::Missing);
}

TEST_F(GpuContextTest, StationaryTerrainPreservesPixelsAndRespondsToEdits) {
    if (settings.api != conduit::api::vulkan && settings.api != conduit::api::d3d11 &&
        settings.api != conduit::api::d3d12)
        GTEST_SKIP() << "desktop terrain replay";
    Tessellator plane;
    plane.Begin();
    plane.EnterSection(0);
    const float v[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    // AddQuad selects a tile from the quad's center in atlas coordinates.
    constexpr float span = 1.0f / BlockLibrary::kAtlasTiles;
    const float uv[4][2] = {{0, 0}, {span, 0}, {span, span}, {0, span}};
    plane.AddQuad(v, c, uv, false, 15.0f, 15.0f);
    plane.End();
    // Keep the other columns outside the view and above the culling
    // crossover's trial range. Only the center quad covers the target.
    ASSERT_TRUE(ctx.UpdateChunkMesh(0, 0, plane, 1));
    for (int i = 0; i < 1024; ++i)
        ASSERT_TRUE(ctx.UpdateChunkMesh(32 + i % 32, 32 + i / 32, plane, 1));
    auto f = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
    ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    ASSERT_TRUE(Red(At(rgba, w, w / 2, h / 2)));
    ASSERT_TRUE(Background(At(rgba, w, 1, 1)));
    const auto expected = rgba;
    for (int i = 0; i < 32 && !ctx.LastGpuWork().replayedTerrain; ++i) {
        ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
        ASSERT_EQ(rgba, expected) << "frame " << i;
    }
    if (!ctx.LastGpuWork().replayedTerrain)
        GTEST_SKIP() << "cached terrain unavailable on this device or shader pack";
    for (size_t i = 0; i < tile.size(); i += 4)
        std::swap(tile[i], tile[i + 1]);
    ctx.UpdateAtlasRegion(0, tile.data());
    ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    ASSERT_FALSE(ctx.LastGpuWork().replayedTerrain);
    EXPECT_GT(At(rgba, w, w / 2, h / 2).g, 150);
    for (int i = 0; i < 8 && !ctx.LastGpuWork().replayedTerrain; ++i)
        ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    ASSERT_TRUE(ctx.LastGpuWork().replayedTerrain);
    EXPECT_GT(At(rgba, w, w / 2, h / 2).g, 150);
    // The usual full-resolution bloom pass still runs after terrain, including
    // on frames that restore opaque color and depth from the previous view.
    f.bloom = 0.5f;
    for (size_t i = 0; i < tile.size(); i += 4)
        std::swap(tile[i], tile[i + 1]);
    ctx.UpdateAtlasRegion(0, tile.data());
    ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    ASSERT_FALSE(ctx.LastGpuWork().replayedTerrain);
    ASSERT_TRUE(Red(At(rgba, w, w / 2, h / 2)));
    const auto withBloom = rgba;
    for (int i = 0; i < 32 && !ctx.LastGpuWork().replayedTerrain; ++i)
        ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    ASSERT_TRUE(ctx.LastGpuWork().replayedTerrain);
    EXPECT_EQ(rgba, withBloom);
    ctx.RemoveChunkMesh(0, 0);
    ASSERT_TRUE(Frame(ctx, f, rgba, w, h));
    EXPECT_FALSE(ctx.LastGpuWork().replayedTerrain);
    EXPECT_TRUE(Background(At(rgba, w, w / 2, h / 2)));
}

TEST_F(GpuContextTest, DrawsRebuildsAndPostProcesses) {
    Tessellator tess;
    tess.Begin();
    tess.EnterSection(0);
    const float v[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
    tess.AddQuad(v, c, uv, false, 15.0f, 15.0f);
    tess.End();
    ctx.UpdateChunkMesh(0, 0, tess, 1);

    EXPECT_TRUE(Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h))
        << "frame read back from above";
    if (!rgba.empty()) {
        EXPECT_TRUE(Red(At(rgba, w, w / 2, h / 2))) << "front face visible from above";
        EXPECT_TRUE(Background(At(rgba, w, 1, 1))) << "corner shows the clear colour";
    }
    EXPECT_TRUE(Frame(ctx, MakeFrame({0, -3, 0}, {0, 0, 0}, {0, 0, 1}, 128, 96), rgba, w, h))
        << "frame read back from below";
    if (!rgba.empty())
        EXPECT_FALSE(Red(At(rgba, w, w / 2, h / 2))) << "back face culled from below";

    for (int order = 0; order < 2; order++) {
        Tessellator stack;
        stack.Begin();
        stack.EnterSection(0);
        const float nearV[4][3] = {{-2, 1, -2}, {2, 1, -2}, {2, 1, 2}, {-2, 1, 2}};
        const float farV[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
        const float bright[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float dim[4][3] = {
            {0.4f, 0.4f, 0.4f}, {0.4f, 0.4f, 0.4f}, {0.4f, 0.4f, 0.4f}, {0.4f, 0.4f, 0.4f}};
        if (order == 0) {
            stack.AddQuad(farV, dim, uv, false, 15.0f, 15.0f);
            stack.AddQuad(nearV, bright, uv, false, 15.0f, 15.0f);
        } else {
            stack.AddQuad(nearV, bright, uv, false, 15.0f, 15.0f);
            stack.AddQuad(farV, dim, uv, false, 15.0f, 15.0f);
        }
        stack.End();
        ctx.UpdateChunkMesh(0, 0, stack, 10 + order);
        EXPECT_TRUE(Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h))
            << "frame with stacked quads";
        if (!rgba.empty()) {
            const Pixel p = At(rgba, w, w / 2, h / 2);
            EXPECT_GT(p.r, 200) << (order == 0 ? "near quad wins (far drawn first)"
                                               : "near quad wins (near drawn first)");
        }
    }

    Tessellator right;
    right.Begin();
    right.EnterSection(0);
    const float vr[4][3] = {{0.5f, 0, -2}, {2, 0, -2}, {2, 0, 2}, {0.5f, 0, 2}};
    right.AddQuad(vr, c, uv, false, 15.0f, 15.0f);
    right.End();
    ctx.UpdateChunkMesh(0, 0, right, 2);
    EXPECT_TRUE(Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h))
        << "frame with the right-hand quad";
    if (!rgba.empty()) {
        EXPECT_TRUE(Red(At(rgba, w, w - 20, h / 2))) << "+x lands on the right";
        EXPECT_TRUE(Background(At(rgba, w, 20, h / 2))) << "-x stays background";
    }

    const char* switchTo = std::getenv("PERLIN_TEST_SWITCH_TO");
    EXPECT_TRUE(ctx.RebuildDevice(switchTo ? switchTo : conduit::api_id(settings.api))) << "device rebuilt";
    EXPECT_TRUE(Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h))
        << "frame after rebuild";
    if (!rgba.empty()) {
        EXPECT_TRUE(Red(At(rgba, w, w - 20, h / 2))) << "mesh and atlas restored";
        EXPECT_TRUE(Background(At(rgba, w, 20, h / 2))) << "layout unchanged after rebuild";
    }

    struct PostCase {
        const char* name;
        float scale;
        int upscaler;
        float bloom, blur, sharp;
    };
    const PostCase cases[] = {
        PostCase{"scaled bilinear", 0.5f, 1, 0, 0, 0},
        PostCase{"scaled spatial sharpened", 0.5f, 2, 0, 0, 0.5f}, PostCase{"bloom", 1.0f, 0, 0.6f, 0, 0},
        PostCase{"motion blur", 1.0f, 0, 0, 0.5f, 0}, PostCase{"temporal", 0.5f, 3, 0.4f, 0.3f, 0.3f}};
    for (const PostCase& pc : cases) {

        ctx.RemoveChunkMesh(0, 0);
        Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h);
        ctx.UpdateChunkMesh(0, 0, right, 20 + static_cast<uint64_t>(&pc - cases));
        bool got = true;
        for (int i = 0; i < 4 && got; i++) {
            FrameParams f = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
            f.renderScale = pc.scale;
            f.upscaler = pc.upscaler;
            f.bloom = pc.bloom;
            f.motionBlur = pc.blur;
            f.upscaleSharpness = pc.sharp;
            f.timeSeconds = 0.02f * static_cast<float>(i);
            got = Frame(ctx, f, rgba, w, h);
        }
        EXPECT_TRUE(got) << (std::string("post frame: ") + pc.name).c_str();
        if (got && !rgba.empty()) {
            EXPECT_EQ(w, 128) << (std::string("post size: ") + pc.name).c_str();
            EXPECT_EQ(h, 96) << (std::string("post size: ") + pc.name).c_str();
            EXPECT_TRUE(Red(At(rgba, w, w - 36, h / 2)))
                << (std::string("post right quad: ") + pc.name).c_str();
            EXPECT_FALSE(Red(At(rgba, w, 20, h / 2))) << (std::string("post left empty: ") + pc.name).c_str();
        }
    }
    {
        FrameParams f = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
        EXPECT_TRUE(Frame(ctx, f, rgba, w, h)) << "direct frame after post";
        if (!rgba.empty())
            EXPECT_TRUE(Red(At(rgba, w, w - 36, h / 2))) << "direct path restored";
    }

    ctx.RemoveChunkMesh(0, 0);
    EXPECT_TRUE(Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h))
        << "frame after removal";
    if (!rgba.empty())
        EXPECT_TRUE(Background(At(rgba, w, w / 2, h / 2))) << "removed mesh is gone";
}

TEST_F(GpuContextTest, BundledPackAndLevelUnload) {
    Tessellator tess;
    tess.Begin();
    tess.EnterSection(0);
    const float v[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
    const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
    tess.AddQuad(v, c, uv, false, 15.0f, 15.0f);
    tess.End();
    ctx.UpdateChunkMesh(0, 0, tess, 1);

    perlin::TestSetBundledPack(true);
    EXPECT_TRUE(ctx.ReloadShaders()) << "bundled variant resolves";
    {
        Tessellator scene;
        scene.Begin();
        scene.EnterSection(0);
        const float ground[4][3] = {{-3, 0, -3}, {3, 0, -3}, {3, 0, 3}, {-3, 0, 3}};
        const float occl[4][3] = {{-1, 1.5f, -1}, {0.2f, 1.5f, -1}, {0.2f, 1.5f, 1}, {-1, 1.5f, 1}};
        scene.AddQuad(ground, c, uv, false, 0.0f, 15.0f);
        scene.AddQuad(occl, c, uv, false, 0.0f, 15.0f);
        scene.End();
        ctx.UpdateChunkMesh(0, 0, scene, 7);
        std::vector<uint8_t> lit, dark;
        const auto shot = [&](int quality, std::vector<uint8_t>& out) {
            bool ok = true;
            for (int i = 0; i < 3 && ok; i++) {
                FrameParams f = MakeFrame({0.5f, 5, 5}, {0.5f, 0, 0}, {0, 1, 0}, 128, 96);
                f.shadowQuality = quality;
                f.shadowEntities = false;
                f.sky.enabled = true;
                f.waterTile = f.lavaTile = f.waterFlowTile = -1.0f;
                f.sky.sunAngle = 0.6f;

                for (float& v : f.packSettings)
                    v = 0.5f;
                f.timeSeconds = 2.0f + 0.5f * static_cast<float>(i);
                ok = Frame(ctx, f, out, w, h);
            }
            return ok;
        };
        EXPECT_TRUE(shot(0, lit)) << "frame without shadows";
        EXPECT_TRUE(shot(2, dark)) << "frame with shadows";
        if (!lit.empty() && lit.size() == dark.size()) {
            int darker = 0, brighter = 0;
            for (size_t i = 0; i + 3 < lit.size(); i += 4) {
                const int a = lit[i] + lit[i + 1] + lit[i + 2], b = dark[i] + dark[i + 1] + dark[i + 2];
                darker += b < a - 6;
                brighter += b > a + 6;
            }
            if (const char* dump = std::getenv("PERLIN_TEST_DUMP"))
                for (int k = 0; k < 2; k++) {
                    const std::string path = std::string(dump) + (k ? "_dark.ppm" : "_lit.ppm");
                    if (FILE* fp = std::fopen(path.c_str(), "wb")) {
                        std::fprintf(fp, "P6\n%u %u\n255\n", w, h);
                        const std::vector<uint8_t>& img = k ? dark : lit;
                        for (size_t i = 0; i + 3 < img.size(); i += 4)
                            std::fwrite(&img[i], 1, 3, fp);
                        std::fclose(fp);
                    }
                }

            EXPECT_GT(darker, 40) << "the occluder darkens the ground";
        }

        {
            bool ok = true;
            for (int i = 0; i < 3 && ok; i++) {
                FrameParams f = MakeFrame({0.5f, 5, 5}, {0.5f, 0, 0}, {0, 1, 0}, 128, 96);
                f.shadowQuality = 2;
                f.shadowEntities = false;
                f.sky.enabled = true;
                f.sky.sunAngle = 0.6f;
                f.waterTile = f.lavaTile = f.waterFlowTile = -1.0f;
                for (float& v : f.packSettings)
                    v = 0.5f;
                f.timeSeconds = 5.0f + static_cast<float>(i);
                ok = Frame(ctx, f, rgba, w, h);
            }
            EXPECT_TRUE(ok) << "frame with the scene copy";
            if (ok && !rgba.empty())
                EXPECT_FALSE(Background(At(rgba, w, w / 2, h / 2))) << "scene copy keeps the ground";
        }
    }

    TestSetPathTracing(true);
    EXPECT_TRUE(ctx.ReloadShaders()) << "experimental path tracing resolves";
    if (ctx.ShaderStatus().starts_with("RTX software:")) {
        using namespace perlin::rayvolume;
        std::vector<Cell> volume(kPixels);
        const std::array<int, 3> origin{-32, -32, -32};
        FrameParams f = MakeFrame({0.5f, 5, 5}, {0.5f, 0, 0}, {0, 1, 0}, 128, 96);
        f.sky.enabled = true;
        f.sky.sunAngle = 0.6f;
        f.waterTile = f.lavaTile = f.waterFlowTile = -1.0f;
        f.packSettings[4] = 0.25f;
        f.packSettings[5] = 1.0f;
        f.packSettings[32] = 1.0f;
        f.packSettings[34] = 1.0f;
        f.packSettings[35] = 2.0f;
        raymaterials::Atlas maps;
        const auto shot = [&](uint64_t revision, std::vector<uint8_t>& image,
                              const Changes* changes = nullptr) {
            for (int i = 0; i < 3; ++i) {
                ctx.BeginFrame(f);
                EXPECT_TRUE(ctx.WantsRayVolume()) << "renderer requests a voxel snapshot";
                ctx.SetRayMaterials(1, maps.Count(), maps.Bytes());
                ctx.SetRayVolume(origin, revision, {reinterpret_cast<const uint8_t*>(volume.data()), kBytes},
                                 changes);
                ctx.DrawChunkMeshes(Frustum::FromViewProjection(glm::make_mat4(f.viewProjection)),
                                    f.cameraPosition[0], f.cameraPosition[2]);
                ctx.EndFrame();
                if (!ctx.ReadBackFrame(image, w, h))
                    return false;
            }
            return true;
        };
        std::vector<uint8_t> unlit, lit, repeated;
        EXPECT_TRUE(shot(1, unlit)) << "path tracing with an empty voxel volume";
        for (int z = 0; z < kSide; ++z)
            for (int x = 0; x < kSide; ++x)
                volume[Index(x, 35, z)] = Encode(CellKind::Solid, 0, 15);
        Changes changes;
        changes.geometry.Include(Index(0, 35, 0), kSide * kSide);
        EXPECT_TRUE(shot(2, lit, &changes))
            << "path tracing with a partial upload of an offscreen voxel emitter";
        EXPECT_TRUE(shot(2, repeated)) << "repeat the path tracing frame";
        if (!unlit.empty() && lit.size() == unlit.size()) {
            const Pixel before = At(unlit, w, w / 2, h / 2);
            const Pixel after = At(lit, w, w / 2, h / 2);
            EXPECT_GT(after.r, before.r + 10) << "offscreen emission reaches the rasterized surface";
            EXPECT_EQ(repeated, lit) << "static scene path samples are stable";
        }

        Tessellator floor;
        floor.Begin();
        floor.EnterSection(0);
        floor.AddQuad(v, c, uv, false, 0.0f, 0.0f);
        floor.End();
        ctx.UpdateChunkMesh(0, 0, floor, 8);
        f = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
        f.sky.enabled = true;
        f.sky.sunAngle = 0.6f;
        f.waterTile = f.lavaTile = f.waterFlowTile = f.lavaFlowTile = -1.0f;
        f.packSettings[3] = f.packSettings[4] = f.packSettings[5] = 1.0f;
        f.packSettings[32] = f.packSettings[34] = 1.0f;
        // The distant luminous ceiling must not create isolated hot pixels
        // in an unlit area with no local light candidate.
        std::vector<uint8_t> cave, emissive, restored;
        EXPECT_TRUE(shot(2, cave)) << "unlit cave at the lowest ray budget";
        if (!cave.empty()) {
            int low = 255, high = 0;
            for (uint32_t y = h / 2 - 12; y < h / 2 + 12; ++y)
                for (uint32_t x = w / 2 - 12; x < w / 2 + 12; ++x) {
                    const auto red = At(cave, w, x, y).r;
                    low = std::min(low, red);
                    high = std::max(high, red);
                }

            EXPECT_GT(low, 5) << "cave detail is visible without fireflies";
            EXPECT_LT(high, 90);
            EXPECT_LE(high - low, 2);
        }
        raymaterials::Maps material;
        material.mer = {1, 1, {0, 255, 255, 255}};
        maps.Add(0, material);
        EXPECT_TRUE(shot(2, emissive)) << "authored emission illuminates a zero-light tile";
        EXPECT_FALSE(emissive.empty());
        EXPECT_TRUE(Red(At(emissive, w, w / 2, h / 2)));
        maps = {};
        EXPECT_TRUE(shot(2, restored)) << "removing material maps restores ordinary shading";
        EXPECT_EQ(restored, cave);
    }
    TestSetPathTracing(false);

    TestSetBundledPack(false);
    ctx.ReloadShaders();
    ctx.UnloadLevelResources();
    ctx.UnloadLevelResources();
    const auto afterLeave = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
    EXPECT_TRUE(Frame(ctx, afterLeave, rgba, w, h)) << "frame after leaving the level";
    if (!rgba.empty())
        EXPECT_TRUE(Background(At(rgba, w, w / 2, h / 2))) << "previous level mesh is gone";
    ctx.UploadAtlas(tile.data(), 16, 1);
    ctx.UpdateChunkMesh(0, 0, tess, 100);
    EXPECT_TRUE(Frame(ctx, afterLeave, rgba, w, h)) << "frame after loading the next level";
    if (!rgba.empty())
        EXPECT_TRUE(Red(At(rgba, w, w / 2, h / 2))) << "next level atlas and mesh draw correctly";
    // The texture is kept between worlds, and only tiles that differ are sent.
    ctx.UnloadLevelResources();
    std::vector<uint8_t> green = tile;
    for (size_t at = 0; at < green.size(); at += 4) {
        green[at] = green[at + 2] = 0;
        green[at + 1] = 255;
    }
    ctx.UploadAtlas(green.data(), 16, 1);
    ctx.UpdateChunkMesh(0, 0, tess, 100);
    EXPECT_TRUE(Frame(ctx, afterLeave, rgba, w, h));
    if (!rgba.empty()) {
        const auto seen = At(rgba, w, w / 2, h / 2);
        EXPECT_GT(seen.g, seen.r) << "a changed tile replaces the one of the last world";
    }
    ctx.UnloadLevelResources();
    ctx.UploadAtlas(green.data(), 16, 1);
    ctx.UpdateChunkMesh(0, 0, tess, 100);
    EXPECT_TRUE(Frame(ctx, afterLeave, rgba, w, h));
    if (!rgba.empty()) {
        const auto seen = At(rgba, w, w / 2, h / 2);
        EXPECT_GT(seen.g, seen.r) << "an equal tile is still there without being sent";
    }
}

TEST_F(GpuContextTest, JavaPack) {
    const test::TempDirectory pack;
    WriteSyntheticPack(pack.Path());
    ctx.SetBlockNameLookup([](uint16_t) {
        return std::string("stone");
    });
    std::string why;
    if (!ctx.SetJavaShaderPack(pack.Path().string(), {}, why))
        GTEST_SKIP() << "java pack: " << why;
    {
        EXPECT_TRUE(ctx.JavaShaderPackActive()) << "java pack loaded";
        Tessellator packTess;
        packTess.Begin();
        packTess.EnterSection(0);
        const float pv[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
        const float pc[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float puv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
        packTess.AddQuad(pv, pc, puv, false, 15.0f, 15.0f);
        packTess.End();
        ctx.UpdateChunkMesh(0, 0, packTess, 1);
        bool ready = false;
        for (int i = 0; i < 400 && !ready; i++) {
            ready = Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h) &&
                    ctx.JavaPackReady();
            if (!ready)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        EXPECT_TRUE(ready) << "java pack programs compiled";
        if (ready) {
            bool drawn = false;
            for (int i = 0; i < 3; i++)
                drawn = Frame(ctx, MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96), rgba, w, h);
            EXPECT_TRUE(drawn) << "frame through the java pack";
            if (!rgba.empty()) {
                const Pixel mid = At(rgba, w, w / 2, h / 2), corner = At(rgba, w, 1, 1);

                EXPECT_GT(mid.g, 150) << "composite ran (red tile comes out green)";
                EXPECT_LT(mid.r, 90);
                EXPECT_LT(mid.b, 90);
                EXPECT_TRUE(Background(corner)) << "clear colour survives the pack";
                if (const char* dump = std::getenv("PERLIN_TEST_DUMP"))
                    if (FILE* fp = std::fopen((std::string(dump) + "_pack.ppm").c_str(), "wb")) {

                        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
                            std::fwrite(&rgba[i], 1, 3, fp);
                        std::fclose(fp);
                    }
            }
        }
        ctx.ClearJavaShaderPack();
        EXPECT_FALSE(ctx.JavaShaderPackActive()) << "java pack cleared";
    }
}

TEST_F(GpuContextTest, JavaPackDrawsInEveryDimension) {
    const test::TempDirectory pack;
    WriteSyntheticPack(pack.Path());
    ctx.SetBlockNameLookup([](uint16_t) {
        return std::string("stone");
    });
    std::string why;
    if (!ctx.SetJavaShaderPack(pack.Path().string(), {}, why))
        GTEST_SKIP() << "java pack: " << why;
    Tessellator ground;
    ground.Begin();
    ground.EnterSection(0);
    const float corners[4][3] = {{-2, 0, -2}, {2, 0, -2}, {2, 0, 2}, {-2, 0, 2}};
    const float white[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
    const float uv[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
    ground.AddQuad(corners, white, uv, false, 15.0f, 15.0f);
    ground.End();
    const FrameParams frame = MakeFrame({0, 3, 0}, {0, 0, 0}, {0, 0, -1}, 128, 96);
    uint64_t version = 0;
    for (const char* dimension : {"world0", "world-1", "world1", "world0"}) {
        SCOPED_TRACE(dimension);
        ctx.SetJavaShaderPackDimension(dimension);
        ctx.ClearChunkMeshes();
        ctx.UpdateChunkMesh(0, 0, ground, ++version);
        ASSERT_TRUE(ctx.JavaShaderPackActive());
        ASSERT_TRUE(ctx.JavaShaderPackInstance()) << "the options stay readable while the pack loads";
        for (int i = 0; i < 400 && !ctx.JavaPackReady(); i++) {
            Frame(ctx, frame, rgba, w, h);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        ASSERT_TRUE(ctx.JavaPackReady()) << ctx.JavaShaderPackError();
        for (int i = 0; i < 3; i++)
            ASSERT_TRUE(Frame(ctx, frame, rgba, w, h));
        const Pixel middle = At(rgba, w, w / 2, h / 2);
        EXPECT_GT(middle.g, 150) << "the passes and the block atlas are in use";
        EXPECT_LT(middle.r, 90);
        EXPECT_LT(middle.b, 90);
    }
    ctx.ClearJavaShaderPack();
}

TEST_F(GpuContextTest, RealJavaPack) {
    const char* packPath = std::getenv("PERLIN_TEST_PACK");
    if (!packPath)
        GTEST_SKIP() << "set PERLIN_TEST_PACK to a java shader pack";
    {
        std::string why;
        const bool loadedPack = ctx.SetJavaShaderPack(packPath, {}, why);

        if (!loadedPack) {
            ADD_FAILURE() << "real pack load: " << why;
        } else {
            Tessellator scene;
            scene.Begin();
            scene.EnterSection(0);
            const float white[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
            const float uvs[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
            const float ground[4][3] = {{-6, 0, -6}, {6, 0, -6}, {6, 0, 6}, {-6, 0, 6}};
            const float roof[4][3] = {{-1.5f, 2, -1.5f}, {1.5f, 2, -1.5f}, {1.5f, 2, 1.5f}, {-1.5f, 2, 1.5f}};
            scene.AddQuad(ground, white, uvs, false, 15.0f, 15.0f);
            scene.AddQuad(roof, white, uvs, false, 15.0f, 15.0f);
            scene.End();
            ctx.UpdateChunkMesh(0, 0, scene, 1);
            bool ready = false;
            for (int i = 0; i < 1200 && !ready; i++) {
                FrameParams f = MakeFrame({0, 3, 9}, {0, 1, 0}, {0, 1, 0}, 128, 96);
                f.sky.enabled = true;
                ready = Frame(ctx, f, rgba, w, h) && ctx.JavaPackReady();
                if (!ready)
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            EXPECT_TRUE(ready) << "real pack compiled";
            if (ready) {
                for (int i = 0; i < 3; i++) {
                    FrameParams f = MakeFrame({0, 3, 9}, {0, 1, 0}, {0, 1, 0}, 128, 96);
                    f.sky.enabled = true;
                    Frame(ctx, f, rgba, w, h);
                }
                if (const char* dump = std::getenv("PERLIN_TEST_DUMP"))
                    if (FILE* fp = std::fopen((std::string(dump) + "_realpack.ppm").c_str(), "wb")) {

                        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
                            std::fwrite(&rgba[i], 1, 3, fp);
                        std::fclose(fp);
                    }
            }
            ctx.ClearJavaShaderPack();
        }
    }
}

TEST_F(GpuContextTest, JavaPackShadows) {
    const test::TempDirectory pack;
    WriteShadowPack(pack.Path());
    std::string why;
    if (!ctx.SetJavaShaderPack(pack.Path().string(), {}, why))
        GTEST_SKIP() << "java pack: " << why;
    {
        Tessellator scene;
        scene.Begin();
        scene.EnterSection(0);
        const float white[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float uvs[4][2] = {{0, 0}, {0.01f, 0}, {0.01f, 0.01f}, {0, 0.01f}};
        const float ground[4][3] = {{-6, 0, -6}, {6, 0, -6}, {6, 0, 6}, {-6, 0, 6}};
        const float roof[4][3] = {{-1.5f, 2, -1.5f}, {1.5f, 2, -1.5f}, {1.5f, 2, 1.5f}, {-1.5f, 2, 1.5f}};
        scene.AddQuad(ground, white, uvs, false, 15.0f, 15.0f);
        scene.AddQuad(roof, white, uvs, false, 15.0f, 15.0f);
        scene.End();
        ctx.UpdateChunkMesh(0, 0, scene, 1);
        bool ready = false;
        for (int i = 0; i < 400 && !ready; i++) {
            ready =
                Frame(ctx,
                      MakeFrame(std::getenv("PERLIN_TEST_TOP") ? glm::vec3(0, 6, 7) : glm::vec3(0, 1.2f, 9),
                                std::getenv("PERLIN_TEST_TOP") ? glm::vec3(0, 0, 0) : glm::vec3(0, 0.4f, 0),
                                {0, 1, 0}, 128, 96),
                      rgba, w, h) &&
                ctx.JavaPackReady();
            if (!ready)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        EXPECT_TRUE(ready) << "java pack with shadows compiled";
        if (ready) {
            bool drawn = false;
            for (int i = 0; i < 3; i++) {
                FrameParams f =
                    MakeFrame(std::getenv("PERLIN_TEST_TOP") ? glm::vec3(0, 6, 7) : glm::vec3(0, 1.2f, 9),
                              std::getenv("PERLIN_TEST_TOP") ? glm::vec3(0, 0, 0) : glm::vec3(0, 0.4f, 0),
                              {0, 1, 0}, 128, 96);
                f.sky.enabled = true;
                f.sky.sunAngle = 0.0f;
                drawn = Frame(ctx, f, rgba, w, h);
            }
            EXPECT_TRUE(drawn) << "frame through the java pack with shadows";
            int lit = 0, dark = 0;
            for (uint32_t y = 0; y < h && !rgba.empty(); y++)
                for (uint32_t x = 0; x < w; x++) {
                    const Pixel px = At(rgba, w, x, y);
                    if (Background(px))
                        continue;

                    if (px.r > 200)
                        lit++;
                    else if (px.r < 40 && px.g < 40)
                        dark++;
                }

            EXPECT_GT(lit, 300) << "pack terrain is lit by the sun";
            EXPECT_GT(dark, 30) << "the occluder casts a shadow in the pack";
            if (const char* dump = std::getenv("PERLIN_TEST_DUMP"))
                if (FILE* fp = std::fopen((std::string(dump) + "_packshadow.ppm").c_str(), "wb")) {

                    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
                        std::fwrite(&rgba[i], 1, 3, fp);
                    std::fclose(fp);
                }
        }
        ctx.ClearJavaShaderPack();
    }
}

TEST_F(GpuContextTest, PackedAtlas) {
    if (ctx.Gpu().Caps().limits.max_texture_layers < kAtlasPageTiles)
        GTEST_SKIP() << "the device has too few texture layers";
    PackedAtlasRegression(ctx);
}
