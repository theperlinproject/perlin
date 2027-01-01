#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/renderer/chunk/BlockPicture.hpp"
#include "world/level/block/Blocks.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

using namespace perlin;

namespace {
    using Alpha = BlockSheet::Alpha;

    // A face with the tile 0 that looks to the west or to the east.
    void AddSide(Tessellator& mesh, RenderLayer layer, float x, bool west) {
        const float corners[4][3] = {{x, 0, 0}, {x, 1, 0}, {x, 1, 1}, {x, 0, 1}};
        float v[4][3];
        for (int i = 0; i < 4; ++i)
            std::copy_n(corners[west ? i : 3 - i], 3, v[i]);
        const float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        float u0, v0, u1, v1;
        BlockLibrary::TileUV(0, u0, v0, u1, v1);
        const float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
        mesh.SetLayer(layer);
        mesh.AddQuad(v, c, uv, false, 0.0f, 15.0f);
    }

    float NormalX(const Tessellator& mesh, size_t quad) {
        return static_cast<float>(mesh.Vertices()[quad * 4].normal & 255u) / 127.5f - 1.0f;
    }

    std::vector<uint8_t> Flat(int side, std::array<uint8_t, 4> color) {
        std::vector<uint8_t> pixels;
        for (int i = 0; i < side * side; ++i)
            pixels.insert(pixels.end(), color.begin(), color.end());
        return pixels;
    }

    const uint8_t* PixelAt(const BlockSheet& sheet, std::array<float, 2> uv) {
        const int x = std::min(static_cast<int>(uv[0] * static_cast<float>(sheet.side)), sheet.side - 1);
        const int y = std::min(static_cast<int>(uv[1] * static_cast<float>(sheet.side)), sheet.side - 1);
        return &sheet.pixels[static_cast<size_t>(y * sheet.side + x) * 4];
    }
}

TEST(BlockPicture, LeavesOutTheFacesThatLookAway) {
    std::vector<Tessellator> meshes(1);
    auto& mesh = meshes.front();
    mesh.Begin();
    mesh.KeepFacesApart();
    AddSide(mesh, RenderLayer::Solid, 0, true);
    AddSide(mesh, RenderLayer::Solid, 1, false);
    AddSide(mesh, RenderLayer::Cutout, 0.5f, false);
    mesh.End();
    ASSERT_EQ(mesh.Vertices().size(), 12u);
    ASSERT_LT(NormalX(mesh, 0), 0.0f);
    ASSERT_GT(NormalX(mesh, 1), 0.0f);

    const auto picture = BlockPicture::Arrange(meshes, {0, 0, 0}, {-1, 0, 0});
    const auto solid = picture.ranges[static_cast<size_t>(Alpha::Opaque)];
    const auto cutout = picture.ranges[static_cast<size_t>(Alpha::Cutout)];
    EXPECT_EQ(solid.count, 6u);
    EXPECT_EQ(cutout.count, 6u) << "both sides of a plant are drawn";
    EXPECT_EQ(picture.ranges[static_cast<size_t>(Alpha::Blended)].count, 0u);
    ASSERT_EQ(picture.corners.size(), 8u);
    for (uint32_t i = solid.first; i < solid.first + solid.count; ++i)
        EXPECT_FLOAT_EQ(picture.corners[picture.indices[i]].at.x, 0.0f);
    EXPECT_EQ(picture.tiles.size(), 2u) << "the same tile, once opaque and once with holes";
}

TEST(BlockPicture, BlendedFacesGoFromTheBackToTheFront) {
    std::vector<Tessellator> meshes(2);
    for (size_t i = 0; i < meshes.size(); ++i) {
        meshes[i].Begin();
        meshes[i].KeepFacesApart();
        AddSide(meshes[i], RenderLayer::Translucent, i ? 14.0f : 10.0f, true);
        AddSide(meshes[i], RenderLayer::Translucent, i ? 12.0f : 16.0f, true);
        meshes[i].End();
    }
    const auto picture = BlockPicture::Arrange(meshes, {10, 0, 0}, {-1, 0, 0});
    std::vector<float> order;
    for (size_t i = 0; i < picture.indices.size(); i += 6)
        order.push_back(picture.corners[picture.indices[i]].at.x);
    EXPECT_EQ(order, (std::vector<float>{6, 4, 2, 0}));
}

TEST(BlockPicture, KeepsOnlyTheBlocksOfItsArea) {
    Level level;
    // Across the border of two chunks, with neighbours on every side.
    for (int x = -3; x <= 3; ++x)
        level.EnsureChunk(x, 0);
    const uint16_t stone = BlockRegistry::Instance().Intern("minecraft:netherrack");
    for (int y = 60; y < 68; ++y)
        for (int z = 2; z < 10; ++z)
            for (int x = -5; x < 5; ++x)
                level.SetBlock(x, y, z, stone);

    const MeshArea area{{-1, 62, 4}, {1, 64, 6}};
    std::vector<Tessellator> meshes(2);
    for (size_t i = 0; i < meshes.size(); ++i) {
        meshes[i].Begin();
        meshes[i].KeepFacesApart();
        BuildChunkMesh(level, {static_cast<int32_t>(i) - 1, 0}, meshes[i], nullptr, nullptr, nullptr,
                       TerrainLighting::Java, nullptr, false, &area);
        meshes[i].End();
    }
    // The outside of a cube of two blocks: the border of the chunks is inside of it.
    size_t faces = 0;
    for (const auto& mesh : meshes) {
        faces += mesh.QuadCount();
        for (const Vertex& v : mesh.Vertices()) {
            EXPECT_GE(v.x, -1.0f);
            EXPECT_LE(v.x, 1.0f);
            EXPECT_GE(v.y, 62.0f);
            EXPECT_LE(v.y, 64.0f);
            EXPECT_GE(v.z, 4.0f);
            EXPECT_LE(v.z, 6.0f);
        }
    }
    EXPECT_EQ(faces, 24u);
    const auto picture = BlockPicture::Arrange(meshes, area.lo, {-1, 0, 0});
    EXPECT_EQ(picture.indices.size(), 4u * 6u) << "only its west side is seen from the west";
}

TEST(BlockPicture, AnAreaWithoutBlocksIsEmpty) {
    Level level;
    level.EnsureChunk(0, 0);
    level.SetBlock(4, 10, 4, BlockRegistry::Instance().Intern("minecraft:netherrack"));
    for (const MeshArea area : {MeshArea{{0, 200, 0}, {4, 204, 4}}, MeshArea{{8, 8, 8}, {12, 12, 12}},
                                MeshArea{{0, -500, 0}, {4, -496, 4}}, MeshArea{{0, 5000, 0}, {4, 5004, 4}}}) {
        Tessellator mesh;
        mesh.Begin();
        BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, nullptr, TerrainLighting::Java, nullptr, false,
                       &area);
        mesh.End();
        EXPECT_TRUE(mesh.Empty());
    }
}

TEST(BlockSheet, TilesStayApart) {
    BlockSheet sheet(5, 16, 100.0f);
    EXPECT_EQ(sheet.cell, 16);
    EXPECT_EQ(sheet.columns, 3);
    ASSERT_EQ(sheet.pixels.size(), static_cast<size_t>(sheet.side) * static_cast<size_t>(sheet.side) * 4);
    for (uint8_t i = 0; i < 5; ++i)
        sheet.Draw(i, Flat(16, {static_cast<uint8_t>(i + 1), 0, 0, 255}), 16, Alpha::Opaque);
    for (size_t i = 0; i < 5; ++i)
        for (const float u : {-1.0f, 0.0f, 0.5f, 1.0f, 7.0f})
            for (const float v : {0.0f, 1.0f})
                EXPECT_EQ(PixelAt(sheet, sheet.Place(i, u, v))[0], i + 1);
}

TEST(BlockSheet, LargeTilesShrinkToWhatTheScreenShows) {
    EXPECT_EQ(BlockSheet(1, 128, 32.0f).cell, 32);
    EXPECT_EQ(BlockSheet(1, 128, 33.0f).cell, 64);
    EXPECT_EQ(BlockSheet(1, 128, 0.5f).cell, 4);
    EXPECT_EQ(BlockSheet(1, 16, 500.0f).cell, 16);
    EXPECT_EQ(BlockSheet(1, 24, 1.0f).cell, 6);
    EXPECT_LE(BlockSheet(400, 512, 1000.0f).side, BlockSheet::kMaxSide);
}

TEST(BlockSheet, HolesStayHoles) {
    // Each half of the tile has one kind of pixel: red ones, and green ones that nobody sees.
    std::vector<uint8_t> tile;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const std::array<uint8_t, 4> color =
                x < 8 ? std::array<uint8_t, 4>{200, 0, 0, 200} : std::array<uint8_t, 4>{0, 200, 0, 0};
            tile.insert(tile.end(), color.begin(), color.end());
        }
    BlockSheet sheet(3, 16, 8.0f);
    ASSERT_EQ(sheet.cell, 8);
    sheet.Draw(0, tile, 16, Alpha::Opaque);
    sheet.Draw(1, tile, 16, Alpha::Cutout);
    sheet.Draw(2, tile, 16, Alpha::Blended);
    const auto pixel = [&](size_t index, float u) {
        return PixelAt(sheet, sheet.Place(index, u, 0.5f));
    };
    EXPECT_EQ(pixel(0, 0.1f)[3], 255);
    EXPECT_EQ(pixel(0, 0.9f)[1], 200);
    EXPECT_EQ(pixel(0, 0.9f)[3], 255);
    EXPECT_EQ(pixel(1, 0.1f)[3], 255);
    EXPECT_EQ(pixel(1, 0.9f)[3], 0);
    EXPECT_EQ(pixel(2, 0.1f)[3], 200);
    EXPECT_EQ(pixel(2, 0.1f)[0], 200);
}

TEST(BlockSheet, BrokenTilesAreLeftOut) {
    BlockSheet sheet(1, 16, 16.0f);
    const auto before = sheet.pixels;
    sheet.Draw(0, Flat(8, {9, 9, 9, 255}), 16, Alpha::Opaque);
    sheet.Draw(0, Flat(8, {9, 9, 9, 255}), 8, Alpha::Opaque);
    sheet.Draw(0, {}, 0, Alpha::Opaque);
    sheet.Draw(1, Flat(16, {9, 9, 9, 255}), 16, Alpha::Opaque);
    EXPECT_EQ(sheet.pixels, before);
}

TEST(BlockPicture, TheLightmapColorsTheCorners) {
    std::vector<uint8_t> lightmap(kLightmapBytes);
    for (int sky = 0; sky < kLightmapSize; ++sky)
        for (int block = 0; block < kLightmapSize; ++block) {
            uint8_t* texel = &lightmap[static_cast<size_t>((sky * kLightmapSize + block) * 4)];
            texel[0] = static_cast<uint8_t>(block * 17);
            texel[1] = static_cast<uint8_t>(sky * 17);
            texel[2] = 255;
            texel[3] = 255;
        }
    BlockPicture picture;
    picture.tiles.push_back({0, Alpha::Opaque});
    BlockPicture::Corner corner;
    corner.color = 0x80FFFFFFu;
    corner.skyLight = 15 * 16;
    picture.corners.push_back(corner);
    corner.blockLight = 10 * 16 + 8;
    corner.skyLight = 0;
    picture.corners.push_back(corner);
    const auto vertices = picture.Vertices(BlockSheet(1, 16, 16.0f), lightmap.data());
    ASSERT_EQ(vertices.size(), 2u);
    EXPECT_EQ(vertices[0].abgr, 0x80FFFF00u);
    // Halfway between two levels: 10.5 * 17 is 178.5.
    EXPECT_NEAR(static_cast<int>(vertices[1].abgr & 255u), 178, 1);
    EXPECT_EQ(vertices[1].abgr >> 8, 0x80FF00u);
}
