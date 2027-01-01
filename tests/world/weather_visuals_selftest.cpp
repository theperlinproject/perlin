#include "client/systems/renderer/WeatherGeometry.hpp"
#include "client/systems/renderer/WeatherVisuals.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cmath>
using namespace perlin::weather_visuals;

TEST(WeatherVisuals, HidesCoveredRows) {
    // Sweep a slanted clipping plane across both complete and partial groups.
    for (int radius = 3; radius <= MaxRadius; ++radius) {
        for (int offset = -2 * radius; offset <= 2 * radius; ++offset) {
            float planes[6][4] = {{0.5f, -0.25f, 1, static_cast<float>(offset)},
                                  {-0.25f, 0.125f, -1, static_cast<float>(radius)}};
            unsigned mask = 0;
            for (int z = -radius; z <= radius; ++z) {
                if ((z + radius) % RowsPerGroup == 0)
                    mask = RowGroupMask(planes, 0, 0, 0, radius, z);
                for (int x = -radius; x <= radius; ++x) {
                    const float y0 = (x + z) / 2.0f;
                    const float y1 = static_cast<float>(radius);
                    const bool visible =
                        perlin::FrustumVisible(planes, x - .25f, y0, z - .25f, x + 1.25f, y1, z + 1.25f);
                    const bool grouped = mask != perlin::kFrustumOutside &&
                                         perlin::FrustumVisibleMasked(planes, mask, x - .25f, y0, z - .25f,
                                                                      x + 1.25f, y1, z + 1.25f);
                    EXPECT_EQ(visible, grouped);
                }
            }
        }
    }
}

TEST(WeatherVisuals, ColumnsAreReadOnce) {
    for (int centre : {-10000, -32, -1, 0, 31, 10000}) {
        bool used[perlin::weather_visuals::CacheSide * perlin::weather_visuals::CacheSide]{};
        for (int z = -15; z <= 15; ++z)
            for (int x = -15; x <= 15; ++x) {
                const auto slot = perlin::weather_visuals::ColumnIndex(centre + x, -centre + z);
                EXPECT_FALSE(used[slot]);
                used[slot] = true;
            }
    }
}

TEST(WeatherVisuals, OpacityAndFogFollowTheStorm) {
    EXPECT_NEAR(Opacity(false, 0, 10, 1), 1, 0.00001f);
    EXPECT_NEAR(Opacity(true, 0, 10, 1), 0.8f, 0.00001f);
    EXPECT_NEAR(Opacity(false, 100, 10, 1), 0.5f, 0.00001f);
    EXPECT_NEAR(Opacity(false, 200, 10, 1), 0.5f, 0.00001f);
    EXPECT_NEAR(Opacity(true, 200, 10, 1), 0.5f, 0.00001f);
    EXPECT_NEAR(Opacity(false, 100, 10, 0.5f), 0.25f, 0.00001f);
    EXPECT_NEAR(RainFog(1, 15, true), 1, 0.00001f);
    EXPECT_NEAR(RainFog(1, 0, true), 0, 0.00001f);
    EXPECT_NEAR(RainFog(0.5f, 6, true), 0.2f, 0.00001f);
    EXPECT_NEAR(RainFog(1, 15, false), 0, 0.00001f);
}

TEST(WeatherVisuals, RainFallsAtTheKnownSpeed) {
    EXPECT_NEAR(RainScroll(32, 0.5f, 0, 0, 0), -3.046875f, 0.00001f);
    EXPECT_NEAR(RainScroll(64, 0.5f, 0, 0, 0), -6.046875f, 0.00001f);
    EXPECT_NEAR(RainScroll(32, 0, 0, 0, 0.4f) - RainScroll(31, 0, 0, 0, 0.4f), -3.4f / 32, 0.00001f);
    EXPECT_NEAR(RainScroll(131072, 0.5f, 0, 0, 0), RainScroll(0, 0.5f, 0, 0, 0), 0.00001f);
    EXPECT_NEAR(RainScroll(32, 0.5f, 3, -7, 0.25f),
                std::fmod(-(32.5f + static_cast<float>((3u * 3u * 3121u + 3u * 45238971u +
                                                        uint32_t(-7) * uint32_t(-7) * 418711u +
                                                        uint32_t(-7) * 13761u) &
                                                       255u)) /
                              32 * 3.25f,
                          32.0f),
                0.00001f);
}

TEST(WeatherVisuals, FallbackTilesTileSeamlessly) {
    // An offline fallback must be sparse and have finite drops, not opaque
    // columns or stretched strips. Check across the repeating seam as well.
    for (bool snow : {false, true}) {
        const auto pixels = FallbackTile(snow);
        ASSERT_EQ(pixels.size(), TileWidth * TileHeight * 4);
        EXPECT_EQ(pixels, FallbackTile(snow));
        int active = 0, largestRun = 0;
        for (size_t i = 3; i < pixels.size(); i += 4)
            active += pixels[i] >= 26;
        for (int x = 0; x < TileWidth; ++x) {
            int run = 0;
            for (int y = 0; y < 2 * TileHeight; ++y) {
                if (pixels[((y % TileHeight) * TileWidth + x) * 4 + 3] >= 26)
                    largestRun = std::max(largestRun, ++run);
                else
                    run = 0;
            }
        }
        EXPECT_GT(active, 0);
        EXPECT_LT(active, TileWidth * TileHeight * (snow ? 0.015f : 0.035f));
        EXPECT_LE(largestRun, (snow ? 3 : 40));
    }
}

TEST(WeatherVisuals, ColumnsMoveIndependently) {
    EXPECT_EQ(ColumnSeed(0, 0), 0);
    EXPECT_EQ(ColumnSeed(-30000000, 30000000), 0xf1fcd200u);
    JavaRandom random;
    random.SetSeed(-17);
    const double first = random.NextGaussian();
    random.SetSeed(-17);
    EXPECT_EQ(random.NextGaussian(), first);
    for (bool snow : {false, true}) {
        const auto initial = SampleMotion(-117, 567, snow);
        const auto repeated = SampleMotion(-117, 567, snow);
        EXPECT_EQ(initial.rainSpeed, repeated.rainSpeed);
        EXPECT_EQ(initial.rainPhase, snow ? 0u : RainPhase(-117, 567));
        EXPECT_EQ(initial.u, repeated.u);
        EXPECT_EQ(initial.uDrift, repeated.uDrift);
        EXPECT_EQ(initial.v, repeated.v);
        EXPECT_EQ(initial.vDrift, repeated.vDrift);
    }
}

namespace {
    using Grid = std::vector<Column>;

    void SetColumn(Grid& columns, int x, int z, int top, int8_t kind) {
        columns[ColumnIndex(x, z)] = {x, z, top, true, kind, 0, SampleMotion(x, z, kind == Column::Snow)};
    }

    // Evaluate each sheet directly so the checks cover both a cold build and later cached frames.
    void ExpectSheets(const WeatherGeometry& geometry, const Grid& columns, const WeatherGeometry::View& view,
                      const perlin::FrustumSoa* frustum, double ticks) {
        size_t rainCount = 0, snowCount = 0;
        const int radius = view.radius;
        const auto tick = static_cast<int64_t>(std::floor(ticks));
        const float partial = static_cast<float>(ticks - static_cast<double>(tick));
        const float time = static_cast<float>(tick & ScrollTickMask) + partial;
        for (int dz = -radius; dz <= radius; ++dz) {
            for (int dx = -radius; dx <= radius; ++dx) {
                if (!dx && !dz)
                    continue;
                const int x = view.cell.x + dx, z = view.cell.z + dz;
                const auto& column = columns[ColumnIndex(x, z)];
                if (!column.assigned || column.x != x || column.z != z || !column.kind)
                    continue;
                const float y0 = static_cast<float>(std::max(view.cell.y - radius, column.top));
                const float y1 = static_cast<float>(std::max(view.cell.y + radius, column.top));
                if (y0 == y1 || (frustum && !perlin::FrustumVisible(*frustum, x - .25f, y0, z - .25f,
                                                                    x + 1.25f, y1, z + 1.25f)))
                    continue;
                const bool snow = column.kind == Column::Snow;
                const float px = static_cast<float>(x + 0.5 - view.cameraX);
                const float pz = static_cast<float>(z + 0.5 - view.cameraZ);
                const float alpha = Opacity(snow, px * px + pz * pz, radius, view.rain);
                if (alpha < 0.01f)
                    continue;
                const uint32_t color = (snow ? view.snowRGB : view.rainRGB) |
                                       (static_cast<uint32_t>(alpha * 255.0f + 0.5f) << 24);
                const auto& motion = column.motion;
                const float u = snow ? static_cast<float>(motion.u + time * 0.01 * motion.uDrift) : 0.0f;
                const float v = snow ? -(static_cast<float>(tick & 511) + partial) / 512.0f +
                                           static_cast<float>(motion.v + time * 0.001 * motion.vDrift)
                                     : RainScroll(tick, partial, x, z, motion.rainSpeed);
                const float length = std::sqrt(static_cast<float>(dx * dx + dz * dz));
                const auto axis = glm::vec2(-dz, dx) / length * 0.5f;
                const auto& vertices = snow ? geometry.Snow() : geometry.Rain();
                auto& index = snow ? snowCount : rainCount;
                ASSERT_LE(index + 4, vertices.size());
                for (int corner = 0; corner < 4; ++corner) {
                    const bool upper = corner < 2;
                    const bool right = corner == 1 || corner == 2;
                    const auto& vertex = vertices[index++];
                    EXPECT_EQ(vertex.x, static_cast<float>(x + 0.5) + (right ? axis.x : -axis.x));
                    EXPECT_EQ(vertex.y, upper ? y1 : y0);
                    EXPECT_EQ(vertex.z, static_cast<float>(z + 0.5) + (right ? axis.y : -axis.y));
                    EXPECT_EQ(vertex.abgr, color);
                    EXPECT_EQ(vertex.u, right ? u + 1.0f : u);
                    EXPECT_EQ(vertex.v, (upper ? y0 : y1) * 0.25f + v);
                }
            }
        }
        EXPECT_EQ(geometry.Rain().size(), rainCount);
        EXPECT_EQ(geometry.Snow().size(), snowCount);
    }
}

TEST(WeatherVisuals, ReusesPositionsAcrossAnimationLightAndSubBlockMotion) {
    WeatherGeometry geometry;
    Grid columns(CacheSide * CacheSide);
    WeatherGeometry::View view{{-32, 71, 31}, 5, -31.5, 31.5, 1, 0x112233, 0x445566};
    for (int dz = -MaxRadius; dz <= MaxRadius; ++dz)
        for (int dx = -MaxRadius; dx <= MaxRadius; ++dx)
            SetColumn(columns, view.cell.x + dx, view.cell.z + dz, 60 + (dx + dz) % 4,
                      (dx + dz) % 2 == 0 ? Column::Snow : Column::Rain);
    for (int radius : {5, 10, MaxRadius, 5}) {
        view.radius = radius;
        EXPECT_TRUE(geometry.Update(columns, view, nullptr, 31.75));
        EXPECT_EQ(geometry.Snow().size() + geometry.Rain().size(),
                  static_cast<size_t>(((2 * radius + 1) * (2 * radius + 1) - 1) * 4));
        ExpectSheets(geometry, columns, view, nullptr, 31.75);
        for (double ticks : {31.75, 31.875, 32.0, 511.9, 512.25, 131071.75, 131072.0, 8.125}) {
            EXPECT_FALSE(geometry.Update(columns, view, nullptr, ticks));
            ExpectSheets(geometry, columns, view, nullptr, ticks);
        }
        view.rainRGB ^= 0x001122;
        view.snowRGB ^= 0x334400;
        EXPECT_FALSE(geometry.Update(columns, view, nullptr, 8.125));
        ExpectSheets(geometry, columns, view, nullptr, 8.125);
        view.cameraX += 0.0625;
        view.cameraZ -= 0.0625;
        view.rain -= 0.125f;
        EXPECT_FALSE(geometry.Update(columns, view, nullptr, 8.25));
        ExpectSheets(geometry, columns, view, nullptr, 8.25);
    }
}

TEST(WeatherVisuals, RechecksClippingAndRebuildsForChangedRoofsAndCameraCells) {
    Grid columns(CacheSide * CacheSide);
    WeatherGeometry geometry;
    WeatherGeometry::View view{{0, 64, 0}, 5, 0.5, 0.5, 1, 0xFFFFFF, 0xABCDEF};
    SetColumn(columns, -2, 0, 64, Column::Rain);
    SetColumn(columns, 2, 0, 63, Column::Snow);
    SetColumn(columns, 3, 1, 69, Column::Snow);
    perlin::FrustumSoa frustum{};
    frustum.x[0] = 1;
    EXPECT_TRUE(geometry.Update(columns, view, &frustum, 1.25));
    EXPECT_EQ(geometry.Snow().size(), 4u);
    EXPECT_TRUE(geometry.Rain().empty());
    frustum.w[0] = 0.125f;
    EXPECT_FALSE(geometry.Update(columns, view, &frustum, 1.5));
    frustum.x[0] = -1;
    EXPECT_TRUE(geometry.Update(columns, view, &frustum, 1.75));
    ExpectSheets(geometry, columns, view, &frustum, 1.75);
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 2.0));
    columns[ColumnIndex(2, 0)].top = 67;
    geometry.Invalidate();
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 2.0));
    ExpectSheets(geometry, columns, view, nullptr, 2.0);
    SetColumn(columns, 2, 0, 67, Column::Rain);
    geometry.Invalidate();
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 2.0));
    ExpectSheets(geometry, columns, view, nullptr, 2.0);
    ++view.cell.y;
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 2.0));
    ExpectSheets(geometry, columns, view, nullptr, 2.0);
    ++view.cell.z;
    ++view.cameraZ;
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 2.0));
    ExpectSheets(geometry, columns, view, nullptr, 2.0);
}

TEST(WeatherVisuals, AnimationAtTheSameTickIsIndependentOfFrameHistory) {
    Grid columns(CacheSide * CacheSide);
    SetColumn(columns, 1, 0, 60, Column::Rain);
    SetColumn(columns, -1, 1, 65, Column::Snow);
    const WeatherGeometry::View view{{0, 64, 0}, 5, 0.5, 0.5, 1, 0xFFFFFF, 0xFFFFFF};
    for (int fps : {30, 60, 144}) {
        WeatherGeometry geometry;
        EXPECT_TRUE(geometry.Update(columns, view, nullptr, 0));
        for (int frame = 1; frame <= fps; ++frame)
            EXPECT_FALSE(geometry.Update(columns, view, nullptr, frame * 20.0 / fps));
        ExpectSheets(geometry, columns, view, nullptr, 20.0);
        for (double ticks : {20.0, 38.25, 4.875}) {
            EXPECT_FALSE(geometry.Update(columns, view, nullptr, ticks));
            ExpectSheets(geometry, columns, view, nullptr, ticks);
        }
    }
}

TEST(WeatherVisuals, FadingStormCrossesVisibilityCutoffWithinOneCameraCell) {
    Grid columns(CacheSide * CacheSide);
    WeatherGeometry geometry;
    WeatherGeometry::View view{{0, 64, 0}, 5, 0.1, 0.5, 0.02f, 0xFFFFFF, 0xFFFFFF};
    SetColumn(columns, 4, 0, 61, Column::Rain);
    SetColumn(columns, 5, 5, 62, Column::Snow);
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 0.0));
    ExpectSheets(geometry, columns, view, nullptr, 0.0);
    view.rain = 0.015f;
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 0.25));
    EXPECT_TRUE(geometry.Rain().empty());
    EXPECT_TRUE(geometry.Snow().empty());
    view.cameraX = 0.9;
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 0.5));
    EXPECT_EQ(geometry.Rain().size(), 4u);
    EXPECT_TRUE(geometry.Snow().empty());
    view.rain = 0.02f;
    EXPECT_TRUE(geometry.Update(columns, view, nullptr, 0.75));
    ExpectSheets(geometry, columns, view, nullptr, 0.75);
}

TEST(WeatherVisuals, PiecesHoldEveryTexelOnce) {
    for (const bool snow : {false, true}) {
        const auto tile = FallbackTile(snow);
        // Flakes lie too far apart to share a few pieces.
        const size_t most = snow ? 128 : 24;
        const auto pieces = VisiblePieces(tile, TileWidth, TileHeight, most);
        ASSERT_FALSE(pieces.empty());
        EXPECT_LE(pieces.size(), most);
        std::vector<int> hits(TileWidth * TileHeight);
        for (const auto& piece : pieces)
            for (int y = std::lround(piece.v0 * TileHeight); y < std::lround(piece.v1 * TileHeight); ++y)
                for (int x = std::lround(piece.u0 * TileWidth); x < std::lround(piece.u1 * TileWidth); ++x)
                    ++hits[y * TileWidth + x];
        size_t drawn = 0;
        for (size_t i = 0; i < hits.size(); ++i) {
            const bool seen = static_cast<float>(tile[i * 4 + 3]) / 255.0f >= AlphaCutoff;
            EXPECT_LE(hits[i], 1);
            EXPECT_TRUE(!seen || hits[i]) << i;
            drawn += hits[i];
        }
        EXPECT_LT(drawn, hits.size() / 3);
    }
    EXPECT_TRUE(VisiblePieces(std::vector<uint8_t>(16 * 16 * 4, 255), 16, 16, 24).empty())
        << "a full texture is drawn whole";
    EXPECT_TRUE(VisiblePieces(std::vector<uint8_t>(16 * 16 * 4, 0), 16, 16, 24).empty());
}

TEST(WeatherVisuals, ClipsSheetsToTheScreen) {
    // Looks along z from the height of 64, with a view that opens by half a block for each block.
    const float planes[6][4] = {{1, 0, .5f, 0},   {-1, 0, .5f, 0}, {0, 1, .5f, -64},
                                {0, -1, .5f, 64}, {0, 0, 1, 0},    {0, 0, -1, 100}};
    const auto sheet = [](float z, float top, float v) {
        const float low = 54;
        return std::vector<perlin::UiVertex>{{-.5f, top, z, 7, 0, v},
                                             {.5f, top, z, 7, 1, v},
                                             {.5f, low, z, 7, 1, v + (top - low) / 4},
                                             {-.5f, low, z, 7, 0, v + (top - low) / 4}};
    };
    std::vector<perlin::UiVertex> quads;
    for (const float z : {2.0f, 8.0f, 40.0f, -3.0f})
        for (const auto& corner : sheet(z, 74, 3.25f))
            quads.push_back(corner);
    const auto whole = quads;
    ClipSheets(quads, planes);
    ASSERT_EQ(quads.size(), 12u) << "the one behind the camera is gone";
    for (size_t i = 0; i < quads.size(); i += 4) {
        const float half = quads[i].z / 2;
        EXPECT_LE(quads[i + 2].y, std::max(54.0f, 64 - half)) << "the visible part stays";
        EXPECT_GE(quads[i].y, std::min(74.0f, 64 + half));
        EXPECT_LE(quads[i].y - quads[i + 2].y, 2 * half + 1.5f) << "and little more";
        for (int corner = 0; corner < 4; ++corner)
            EXPECT_NEAR(quads[i + corner].v, 3.25f + (74 - quads[i + corner].y) / 4, 1e-5f)
                << "the drops stay where they were";
        EXPECT_EQ(quads[i + 1].x, whole[i + 1].x);
    }
}

TEST(WeatherVisuals, RunsHoldThePiecesOfTheirSheet) {
    const auto pieces = VisiblePieces(FallbackTile(false), TileWidth, TileHeight, 48);
    ASSERT_FALSE(pieces.empty());
    EXPECT_TRUE(std::ranges::is_sorted(pieces, {}, &perlin::SheetPiece::v0));
    for (float top = 0; top < 1; top += 0.07f)
        for (const float height : {0.1f, 0.5f, 0.93f, 1.0f, 2.4f, 5.0f}) {
            const auto run = PiecesOf(pieces, top, height);
            for (uint32_t i = 0; i < 7 * pieces.size(); ++i) {
                const float row = static_cast<float>(i / pieces.size());
                const auto& piece = pieces[i % pieces.size()];
                if (row + piece.v1 > top && row + piece.v0 < top + height)
                    EXPECT_TRUE(i >= run.first && i < run.end) << top << " " << height << " " << i;
            }
            EXPECT_LE(run.end - run.first, (height + 1.25f) * static_cast<float>(pieces.size()));
        }
}
