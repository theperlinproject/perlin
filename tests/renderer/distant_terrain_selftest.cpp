#include "client/systems/renderer/chunk/DistantTerrain.hpp"

#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "world/level/chunk/ViewDistance.hpp"

#include "../support/SavedEnvironment.hpp"
#include "../support/TempDirectory.hpp"
#include "util/EnvVar.hpp"
#include "util/FileIo.hpp"
#include "util/ThreadPool.hpp"
#include <gtest/gtest.h>

namespace {
    using namespace perlin;

    ChunkSurface Plain(float height) {
        ChunkSurface samples;
        samples.fill({height, 0xff80ffff, 0x0013f000});
        return samples;
    }

    TEST(DistantTerrain, OptInDistanceDoesNotChangeTheRequestedChunkRadius) {
        Options options;
        EXPECT_EQ(options.HorizonRadius(), 0);
        const int before = options.renderDistance;
        options.distantTerrain = true;
        options.horizonChunks = 9000;
        EXPECT_EQ(options.HorizonRadius(), 2048);
        EXPECT_EQ(options.renderDistance, before);
        options.horizonChunks = 1;
        EXPECT_EQ(options.HorizonRadius(), before);
        options.savedSceneDistance = before;
        EXPECT_EQ(options.HorizonRadius(), 0);
    }

#ifndef PERLIN_UWP
    TEST(DistantTerrain, SettingsRoundTripSeparatelyFromFullDetail) {
        const test::TempDirectory directory;
        const test::SavedEnvironment environment{"PERLIN_DATA_DIR"};
        ASSERT_TRUE(env::Set("PERLIN_DATA_DIR", directory.Path().string()));
        const auto settings = directory.Path() / "options.json";
        ASSERT_TRUE(file::Write(settings, R"({"renderDistance": 6, "webTuned": true})"));
        Options options = Options::Load();
        EXPECT_FALSE(options.distantTerrain);
        options.distantTerrain = true;
        options.horizonChunks = 2048;
        options.Save();
        const auto loaded = Options::Load();
        EXPECT_TRUE(loaded.distantTerrain);
        EXPECT_EQ(loaded.renderDistance, 6);
        EXPECT_EQ(loaded.HorizonRadius(), 2048);
        ASSERT_TRUE(file::Write(settings,
                                R"({"renderDistance": 6, "distantTerrain": true, "horizonChunks": 100000})"));
        EXPECT_EQ(Options::Load().horizonChunks, 2048);
    }
#endif

    TEST(DistantTerrain, GreedyTopFacesPreserveTheirAtlasTintAndLightAtNegativeCoordinates) {
        Tessellator mesh;
        mesh.Begin();
        const float colors[4][3] = {{1, 1, 0}, {1, 1, 0}, {1, 1, 0}, {1, 1, 0}};
        float u0, v0, u1, v1;
        BlockLibrary::TileUV(13, u0, v0, u1, v1);
        const float uv[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
        const float top[4][3] = {{-16, -60, 32}, {0, -60, 32}, {0, -60, 48}, {-16, -60, 48}};
        const float ceiling[4][3] = {{-16, 70, 32}, {-16, 70, 48}, {0, 70, 48}, {0, 70, 32}};
        mesh.AddQuad(top, colors, uv, false, 3, 14);
        mesh.AddQuad(ceiling, colors, uv, false, 7, 9);
        mesh.End();
        for (const auto& cell : SampleTerrain({-1, 2}, mesh)) {
            EXPECT_FLOAT_EQ(cell.height, -60);
            EXPECT_EQ(cell.color, 0xff00ffffu);
            EXPECT_EQ(cell.light, (13u << 16) | PackLight(3, 14));
        }
        EXPECT_EQ(SampleTerrain({0, 2}, mesh), ChunkSurface{});
    }

    TEST(DistantTerrain, GreedyCliffPreservesOnlyTheExposedTopBlocksSideTile) {
        Tessellator mesh;
        mesh.Begin();
        const float colors[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const auto quad = [&](int tile, const float positions[4][3]) {
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(tile, u0, v0, u1, v1);
            const float uv[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
            mesh.AddQuad(positions, colors, uv, false, 0, 15);
        };
        const float top[4][3] = {{-16, 64, 32}, {0, 64, 32}, {0, 64, 48}, {-16, 64, 48}};
        const float wall[4][3] = {{-16, 64, 32}, {-16, 63, 32}, {0, 63, 32}, {0, 64, 32}};
        const float lower[4][3] = {{-16, 63, 32}, {-16, 62, 32}, {0, 62, 32}, {0, 63, 32}};
        quad(7, lower);
        quad(9, wall);
        quad(13, top);
        mesh.End();
        const auto surface = SampleTerrainGrid({-1, 2}, mesh);
        for (size_t i = 0; i < surface.size(); ++i) {
            EXPECT_EQ(surface[i].light >> 16, 13u);
            EXPECT_EQ(surface[i].sideTile, i < 16 ? 9 : 0);
        }
    }

    TEST(DistantTerrain, NearRingRetainsOriginalWaterFacesAndSkipsBuriedGeometry) {
        Tessellator source;
        source.Begin();
        const float colors[4][3] = {{1, 1, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        float u0, v0, u1, v1;
        BlockLibrary::TileUV(13, u0, v0, u1, v1);
        const float uv[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
        const float top[4][3] = {{160, 62, 0}, {161, 62.5f, 0}, {161, 62.5f, 1}, {160, 62, 1}};
        source.SetLayer(RenderLayer::Translucent);
        source.SetMaterial(0.7f, false);
        source.AddQuad(top, colors, uv, true, 3, 14);
        source.SetLayer(RenderLayer::Solid);
        source.SetMaterial(1, false);
        const float cave[4][3] = {{160, 0, 0}, {161, 0, 0}, {161, 0, 1}, {160, 0, 1}};
        source.AddQuad(cave, colors, uv, false, 1, 0);
        source.End();

        DistantTerrain cache;
        cache.Record({10, 0}, SampleTerrain({10, 0}, source));
        cache.Select({}, 8, 128);
        DistantTerrain::Draw draw;
        Tessellator mesh;
        ASSERT_TRUE(cache.Next(draw, mesh));
        ASSERT_EQ(draw.level, 0);
        ASSERT_EQ(mesh.Vertices().size(), 4u);
        EXPECT_TRUE(mesh.Indices(RenderLayer::Solid).empty());
        EXPECT_EQ(mesh.Indices(RenderLayer::Translucent), source.Indices(RenderLayer::Translucent));
        for (size_t i = 0; i < 4; ++i) {
            const Vertex& v = mesh.Vertices()[i];
            const Vertex& expected = source.Vertices()[i];
            EXPECT_EQ(v.rgba, expected.rgba);
            EXPECT_EQ(v.light, expected.light);
            EXPECT_EQ(v.normal, expected.normal);
            EXPECT_EQ(v.y, expected.y);
            EXPECT_EQ(v.u, expected.u);
            EXPECT_EQ(v.v, expected.v);
        }
    }

    TEST(DistantTerrain, DistantMajorityMaterialWinsOverOneHighOutlier) {
        auto samples = Plain(64);
        samples[0] = {75, 0xffffffff, 0x001af000};
        DistantTerrain cache;
        cache.Record({18, 0}, samples);
        cache.Select({}, 8, 128);
        DistantTerrain::Draw draw;
        Tessellator mesh;
        ASSERT_TRUE(cache.Next(draw, mesh));
        ASSERT_EQ(draw.level, 1);
        EXPECT_EQ(mesh.boundsHi, 64);
        ASSERT_FALSE(mesh.Vertices().empty());
        for (const auto& v : mesh.Vertices())
            EXPECT_EQ(v.light >> 16, 19u);
        EXPECT_FLOAT_EQ(mesh.Vertices()[1].u - mesh.Vertices()[0].u, 16.0f);
        EXPECT_LT(mesh.Vertices().size(), 8u * 8 * 4);
    }

    TEST(DistantTerrain, PreviewCoversUnvisitedLandAndYieldsToRealBlocks) {
        ThreadPool workers(2);
        DistantTerrain cache;
        cache.SetSampler([](int, int, int) {
            return SurfaceSample{68, 0xffffffff, 0x0013f000};
        });
        cache.Select({}, 24, 32);
        Tessellator mesh;
        DistantTerrain::Draw draw;
        const auto drain = [&] {
            for (int step = 0; step < DistantTerrain::kMaxVisible + 2; ++step) {
                cache.SchedulePreviews(workers);
                workers.WaitIdle();
                cache.SchedulePreviews(workers);
                if (!cache.Next(draw, mesh))
                    break;
            }
        };
        drain();
        ASSERT_FALSE(cache.Resident().empty());
        EXPECT_FLOAT_EQ(mesh.boundsHi, 68);
        cache.Record({26, 0}, Plain(119));
        cache.Select({}, 24, 32);
        drain();
        EXPECT_FLOAT_EQ(mesh.boundsHi, 119);
        cache.Select({-500, 300}, 24, 32);
        EXPECT_TRUE(cache.Resident().empty());
        drain();
        EXPECT_FALSE(cache.Resident().empty());
        EXPECT_FLOAT_EQ(mesh.boundsHi, 68);
    }

    TEST(DistantTerrain, CoarseCoastUsesTheLowerNeighborAcrossATileBoundary) {
        ThreadPool workers(4);
        DistantTerrain cache;
        constexpr int shore = 192 * 16;
        cache.SetSampler([](int x, int, int) {
            return SurfaceSample{x < shore ? 63.0f : 135.0f, 0xffffffff, 0x0013f000};
        });
        cache.Select({}, 40, 240);
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int step = 0; step < 2 * DistantTerrain::kMaxVisible; ++step) {
            cache.SchedulePreviews(workers);
            workers.WaitIdle();
            cache.SchedulePreviews(workers);
            if (!cache.Next(draw, mesh))
                break;
            if (draw.origin != ChunkPos{192, 0})
                continue;
            float edge = 0, inland = 0;
            for (const auto& v : mesh.Vertices()) {
                if (v.x == shore)
                    edge = std::max(edge, v.y);
                inland = std::max(inland, v.y);
            }
            EXPECT_GT(edge, 63);
            EXPECT_LT(edge, 90);
            EXPECT_FLOAT_EQ(inland, 135);
            return;
        }
        FAIL() << "Missing tile on the far shore";
    }

    TEST(DistantTerrain, MaximumHorizonKeepsAllFourDirectionsWithoutExploration) {
        ThreadPool workers(4);
        DistantTerrain cache;
        cache.SetSampler([](int, int, int) {
            return SurfaceSample{64, 0xffffffff, 0x0013f000};
        });
        const ChunkPos camera{79, -288};
        cache.Select(camera, 24, 2048);
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int step = 0; step < 2 * DistantTerrain::kMaxVisible; ++step) {
            cache.SchedulePreviews(workers);
            workers.WaitIdle();
            cache.SchedulePreviews(workers);
            if (!cache.Next(draw, mesh))
                break;
        }
        EXPECT_LT(cache.Resident().size(), static_cast<size_t>(2 * DistantTerrain::kMaxVisible));
        for (const ChunkPos offset : {ChunkPos{2000, 0}, {0, 2000}, {-2000, 0}, {0, -2000}}) {
            bool covered = false;
            for (const auto& [pos, tile] : cache.Resident()) {
                const int dx = camera.x + offset.x - pos.x, dz = camera.z + offset.z - pos.z;
                const int width = tile.WidthChunks();
                if (dx >= 0 && dz >= 0 && dx < width && dz < width)
                    covered |= tile.mask[(dz * 32 / width) * 32 + dx * 32 / width];
            }
            EXPECT_TRUE(covered);
        }
    }

    TEST(DistantTerrain, ReusesStableMeshesAndReplacesEditedHeights) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        const ChunkPos pos{-14, -4};
        cache.Record(pos, Plain(90));
        cache.Select({}, 8, 2048);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 90);
        ASSERT_FALSE(mesh.Vertices().empty());
        EXPECT_EQ((mesh.Vertices().front().normal >> 8) & 255, 255u);
        const int previousLevel = draw.level;
        EXPECT_FALSE(cache.Next(draw, mesh));
        cache.Record(pos, Plain(90));
        cache.Select({}, 8, 2048);
        EXPECT_FALSE(cache.Next(draw, mesh));
        cache.Record(pos, Plain(60));
        cache.Select({}, 8, 2048);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 60);
        cache.Select({1400, 0}, 8, 2048);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_GT(draw.level, previousLevel);
        EXPECT_FLOAT_EQ(mesh.boundsHi, 60);
        EXPECT_LT(mesh.Vertices().size(), 21u);
        cache.Record(pos, {});
        cache.Select({1400, 0}, 8, 2048);
        EXPECT_FALSE(cache.Next(draw, mesh));
        EXPECT_EQ(cache.Removed().size(), 1u);
        EXPECT_TRUE(cache.Resident().empty());
    }

    TEST(DistantTerrain, ExcludesFullDetailAndRemovesTilesAfterTeleport) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int x = -24; x <= 24; ++x)
            cache.Record({x, 0}, Plain(64));
        cache.Select({}, 8, 128);
        int draws = 0;
        while (cache.Next(draw, mesh)) {
            ++draws;
            for (const auto& vertex : mesh.Vertices())
                EXPECT_TRUE(vertex.x <= -8 * 16 || vertex.x >= 9 * 16);
        }
        EXPECT_GT(draws, 0);
        cache.Select({3000, 0}, 8, 2048);
        EXPECT_EQ(cache.Removed().size(), static_cast<size_t>(draws));
        EXPECT_FALSE(cache.Next(draw, mesh));
        EXPECT_TRUE(cache.Resident().empty());
    }

    TEST(DistantTerrain, UniformTileDropsTheWallFacingAwayFromTheCamera) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int z = 0; z < 2; ++z)
            for (int x = 4; x < 6; ++x)
                cache.Record({x, z}, Plain(64));
        cache.Select({}, 2, 64);
        ASSERT_TRUE(cache.Next(draw, mesh));
        ASSERT_EQ(draw.level, 0);
        ASSERT_EQ(mesh.Vertices().size(), 16u);
        EXPECT_FLOAT_EQ(mesh.Vertices()[2].x, 96.0f);
        EXPECT_FLOAT_EQ(mesh.Vertices()[2].z, 32.0f);
        EXPECT_FLOAT_EQ(mesh.Vertices()[2].u, 32.0f);
        EXPECT_FLOAT_EQ(mesh.Vertices()[2].v, 32.0f);
        EXPECT_EQ((mesh.Vertices()[4].normal >> 16) & 255, 0u);
        EXPECT_EQ((mesh.Vertices()[8].normal >> 16) & 255, 255u);
        EXPECT_EQ(mesh.Vertices()[12].normal & 255, 0u);
    }

    TEST(DistantTerrain, WallsUseUprightSideTexturesWithoutGrassTopTint) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        auto surface = Plain(64);
        for (auto& sample : surface) {
            sample.sideTile = 27;
            sample.untintedSide = true;
        }
        for (int z = 0; z < 2; ++z)
            for (int x = 4; x < 6; ++x)
                cache.Record({x, z}, surface);
        cache.Select({}, 2, 64);
        ASSERT_TRUE(cache.Next(draw, mesh));
        const auto& vertices = mesh.Vertices();
        ASSERT_EQ(vertices.size(), 16u);
        EXPECT_EQ(vertices[0].light >> 16, 19u);
        EXPECT_EQ(vertices[0].rgba, surface[0].color);
        for (size_t i = 4; i < vertices.size(); i += 4) {
            const auto& top = vertices[i];
            const auto& bottom = vertices[i + 1];
            EXPECT_EQ(top.light >> 16, 27u);
            EXPECT_EQ(top.rgba & 255, (top.rgba >> 16) & 255);
            EXPECT_FLOAT_EQ(top.u, bottom.u);
            EXPECT_FLOAT_EQ(bottom.v - top.v, top.y - bottom.y);
            EXPECT_FLOAT_EQ(vertices[i + 3].u - top.u, 32.0f);
        }
    }

    TEST(DistantTerrain, NeighboringTilesCullSharedWallsAndRefreshAfterCameraCrosses) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int z = 4; z < 6; ++z)
            for (int x = 4; x < 8; ++x)
                cache.Record({x, z}, Plain(64));
        cache.Select({}, 2, 128);
        size_t triangles = 0;
        while (cache.Next(draw, mesh)) {
            triangles += mesh.Indices(RenderLayer::Solid).size() / 3;
            for (const auto& v : mesh.Vertices()) {
                const auto nx = v.normal & 255;
                if (nx == 0 || nx == 255)
                    EXPECT_EQ(v.x, 64);
            }
        }
        // Two tops, two north walls and one west wall. Without culling the
        // pair would have ten quads, including the two shared interior walls.
        EXPECT_EQ(triangles, 10u);
        cache.Select({11, 0}, 2, 128);
        size_t reverse = 0;
        while (cache.Next(draw, mesh)) {
            reverse += mesh.Indices(RenderLayer::Solid).size() / 3;
            for (const auto& v : mesh.Vertices()) {
                const auto nx = v.normal & 255;
                if (nx == 0 || nx == 255)
                    EXPECT_EQ(v.x, 128);
            }
        }
        EXPECT_EQ(reverse, 10u);
    }

    TEST(DistantTerrain, RequestedColumnsStayCoveredUntilTheirMeshIsShown) {
        ThreadPool workers(2);
        DistantTerrain cache;
        cache.SetSampler([](int, int, int) {
            return SurfaceSample{64, 0xffffffff, 0x0013f000};
        });
        DistantTerrain::Columns shown;
        const auto covered = [&] {
            cache.Select({}, 8, 12, &shown);
            DistantTerrain::Draw draw;
            Tessellator mesh;
            for (int i = 0; i < 128; ++i) {
                cache.SchedulePreviews(workers);
                workers.WaitIdle();
                cache.SchedulePreviews(workers);
                if (!cache.Next(draw, mesh))
                    break;
            }
            const auto it = cache.Resident().find({0, 0});
            return it != cache.Resident().end() && it->second.mask[0];
        };
        ASSERT_TRUE(covered());
        cache.Record({0, 0}, Plain(77));
        shown.insert({0, 0});
        EXPECT_FALSE(covered());
    }

    TEST(DistantTerrain, RadiusChangesClipACoarseTileWithoutMovingTheCamera) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        cache.Record({2048, 0}, Plain(70));
        cache.Select({}, 8, 2048);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_EQ(draw.origin.x, 2048);
        cache.Select({}, 8, 2047);
        EXPECT_EQ(cache.Removed().size(), 1u);
        EXPECT_FALSE(cache.Next(draw, mesh));
        cache.Select({}, 8, 2048);
        ASSERT_TRUE(cache.Next(draw, mesh));
        cache.Select({}, 8, 8);
        EXPECT_TRUE(cache.Resident().empty());
    }

    TEST(DistantTerrain, RetiresStaleCellsBeforeTheReplacementCanBeUploaded) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        cache.Record({4, 0}, Plain(90));
        cache.Record({5, 0}, Plain(64));
        cache.Select({}, 2, 64);
        ASSERT_TRUE(cache.Next(draw, mesh));
        ASSERT_EQ(cache.Resident().size(), 1u);
        cache.Select({2, 0}, 2, 64);
        // The tall column is now in full detail, but a tight frame can defer the replacement.
        EXPECT_TRUE(cache.Resident().empty());
        ASSERT_EQ(cache.Removed().size(), 1u);
        EXPECT_EQ(cache.Removed().front(), draw.origin);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 64);
        for (const auto& vertex : mesh.Vertices())
            EXPECT_GE(vertex.x, 5 * 16);
    }

    TEST(DistantTerrain, RevisitingAnEvictedDetailTileUsesItsCoarserSurface) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        cache.Record({6, 0}, Plain(70));
        // Exceed the first layer's capacity while the parent still has space.
        for (int i = 0; i < DistantTerrain::kMaxCachedPerLevel; ++i)
            cache.Record({4096 + i * 2, 0}, Plain(51));
        cache.Select({}, 2, 64);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 70);
        EXPECT_EQ(draw.level, 1);
    }

    TEST(DistantTerrain, ReloadingOneChunkPreservesItsEvictedNeighbor) {
        DistantTerrain cache;
        cache.Record({6, 0}, Plain(70));
        for (int i = 0; i < DistantTerrain::kMaxCachedPerLevel; ++i)
            cache.Record({4096 + i * 2, 0}, Plain(51));

        cache.Record({7, 0}, Plain(50));
        cache.Select({}, 2, 64);
        Tessellator mesh;
        DistantTerrain::Draw draw;
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 70);

        // A fresh empty column still supersedes the older coarse surface.
        cache.Record({6, 0}, {});
        cache.Select({}, 2, 64);
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 50);
    }

    TEST(DistantTerrain, RepeatedVisitsKeepUnchangedTerrainReachableFromTheRoot) {
        DistantTerrain cache;
        for (int i = 0; i <= DistantTerrain::kMaxCachedPerLevel; ++i) {
            cache.Record({6, 0}, Plain(70));
            cache.Record({4096 + i * (1 << DistantTerrain::kLevels), 0}, Plain(51));
        }
        cache.Select({}, 2, 64);
        Tessellator mesh;
        DistantTerrain::Draw draw;
        ASSERT_TRUE(cache.Next(draw, mesh));
        EXPECT_FLOAT_EQ(mesh.boundsHi, 70);
    }

    TEST(DistantTerrain, TravelHasBoundedStorageAndDrawWork) {
        DistantTerrain cache;
        Tessellator mesh;
        DistantTerrain::Draw draw;
        for (int x = -12000; x <= 12000; ++x)
            cache.Record({x, 0}, Plain(static_cast<float>(x % 60)));
        EXPECT_LE(cache.CachedTiles(),
                  static_cast<size_t>(DistantTerrain::kMaxCachedPerLevel * DistantTerrain::kLevels));
        cache.Select({12000, 0}, 8, 2048);
        bool hasDistant = false;
        while (cache.Next(draw, mesh)) {
            hasDistant |= draw.distanceSquared >= 1500 * 1500;
            EXPECT_LE(mesh.Vertices().size(),
                      DistantTerrain::kTileSide * DistantTerrain::kTileSide * 5u * 4u);
        }
        EXPECT_TRUE(hasDistant);
        EXPECT_LE(cache.Resident().size(), static_cast<size_t>(DistantTerrain::kMaxVisible));
    }

    TEST(DistantTerrain, WideDetailRadiiKeepTheBoundaryAtChunkPrecision) {
        for (int radius : {32, 64, 128}) {
            DistantTerrain cache;
            for (int dx = -8; dx <= 8; ++dx)
                cache.Record({radius + dx, 0}, Plain(64));
            cache.Record({1800, 0}, Plain(80));
            cache.Select({}, radius, 2048);
            DistantTerrain::Draw draw;
            Tessellator mesh;
            bool boundary = false, distant = false;
            while (cache.Next(draw, mesh)) {
                for (const auto& vertex : mesh.Vertices()) {
                    EXPECT_GE(vertex.x, (radius + 1) * 16);
                    boundary |= vertex.x == (radius + 1) * 16;
                    distant |= vertex.x >= 1700 * 16;
                }
            }
            EXPECT_TRUE(boundary);
            EXPECT_TRUE(distant);
            cache.Select({}, radius, 2048);
            EXPECT_FALSE(cache.Next(draw, mesh));
            EXPECT_TRUE(cache.Removed().empty());
        }
    }
}
