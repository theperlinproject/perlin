#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "world/level/block/Blocks.hpp"

#include "../support/TempDirectory.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <miniz.h>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using namespace perlin;

namespace {
    void Write(const fs::path& path, std::string_view contents) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        ASSERT_TRUE(out.good()) << path;
    }

    void WritePack(const fs::path& root) {
        const fs::path pack = root / "resource_pack";
        Write(root / "metadata/vanilladata_modules/mojang-blocks.json", R"({
                    "block_properties":[
                        {"name":"wall_connection_type_east","type":"string","values":[{"value":"none"},{"value":"short"},{"value":"tall"}]},
                        {"name":"wall_connection_type_north","type":"string","values":[{"value":"none"},{"value":"short"},{"value":"tall"}]},
                        {"name":"wall_connection_type_south","type":"string","values":[{"value":"none"},{"value":"short"},{"value":"tall"}]},
                        {"name":"wall_connection_type_west","type":"string","values":[{"value":"none"},{"value":"short"},{"value":"tall"}]},
                        {"name":"wall_post_bit","type":"bool","values":[{"value":false},{"value":true}]},
                        {"name":"age","type":"int","values":[{"value":0}]},
                        {"name":"minecraft:connection_north","type":"bool","values":[{"value":true}]}],
                    "data_items":[
                    {"name":"minecraft:test_rotating"},{"name":"minecraft:test_top"},{"name":"minecraft:test_fixed"},
                    {"name":"minecraft:test_wall","properties":[{"name":"wall_connection_type_east"},
                    {"name":"wall_connection_type_north"},{"name":"wall_connection_type_south"},
                    {"name":"wall_connection_type_west"},{"name":"wall_post_bit"}]},
                    {"name":"minecraft:end_gateway"},{"name":"minecraft:end_portal"},{"name":"minecraft:portal"},
                    {"name":"minecraft:redstone_wire"},
                    {"name":"minecraft:netherrack"},{"name":"minecraft:soul_sand"},{"name":"minecraft:soul_soil"},
                    {"name":"minecraft:fire","properties":[{"name":"age"},{"name":"minecraft:connection_north"}]},
                    {"name":"minecraft:soul_fire","properties":[{"name":"age"}]}]})");
        Write(pack / "blocks.json", R"({
                    "test_rotating":{"textures":"ground","isotropic":true},
                    "test_top":{"textures":"ground","isotropic":{"up":true}},
                    "test_fixed":{"textures":"ground","isotropic":false},
                    "test_wall":{"textures":"ground"},
                    "end_gateway":{"textures":"soul_fire_0"},
                    "end_portal":{"textures":"end_portal"},
                    "portal":{"textures":"fire_1"},
                    "netherrack":{"textures":"ground"},
                    "redstone_wire":{"textures":{"up":"dust_cross","side":"dust_line","down":"dust_line"}},
                    "soul_sand":{"textures":"ground"},
                    "soul_soil":{"textures":"ground"},
                    "fire":{"textures":{"up":"fire_0","side":"fire_0","down":"fire_1"}},
                    "soul_fire":{"textures":{"up":"soul_fire_0","side":"soul_fire_0","down":"soul_fire_1"}}})");
        Write(pack / "textures/terrain_texture.json", R"({"texture_data":{
                    "ground":{"textures":"textures/blocks/ground"},
                    "end_portal":{"textures":"textures/blocks/end_portal"},
                    "dust_cross":{"textures":"textures/blocks/redstone_dust_cross"},
                    "dust_line":{"textures":"textures/blocks/redstone_dust_line"},
                    "fire_0":{"textures":"textures/blocks/fire_0"},
                    "fire_1":{"textures":"textures/blocks/fire_1"},
                    "soul_fire_0":{"textures":"textures/blocks/soul_fire_0"},
                    "soul_fire_1":{"textures":"textures/blocks/soul_fire_1"}}})");
        std::array<unsigned char, 16 * 16 * 4> pixels;
        pixels.fill(255);
        unsigned char red = 0;
        for (const char* name : {"ground", "fire_0", "fire_1", "soul_fire_0", "soul_fire_1",
                                 "redstone_dust_cross", "redstone_dust_line", "end_portal"}) {
            if (std::string_view(name) == "end_portal")
                pixels[3] = 0;
            pixels[0] = red++;
            size_t size = 0;
            void* png = tdefl_write_image_to_png_file_in_memory(pixels.data(), 16, 16, 4, &size);
            ASSERT_TRUE(png);
            Write(pack / "textures/blocks" / (std::string(name) + ".png"),
                  {static_cast<const char*>(png), size});
            mz_free(png);
        }
    }

    uint16_t BlockId(const char* name) {
        return BlockRegistry::Instance().Intern(name);
    }

    // A synthetic wall has no bundled model, forcing the procedural mesh path.
    testing::AssertionResult HasWall(const Tessellator& mesh, int x, std::array<float, 3> min,
                                     std::array<float, 3> max) {
        std::array<float, 3> lo{16, 16, 16}, hi{};
        for (size_t i = 0; i < mesh.Quads().size(); ++i) {
            const QuadInfo& quad = mesh.Quads()[i];
            if (quad.bx != x || quad.by != 1 || quad.bz != 8)
                continue;
            const Vertex* face = &mesh.Vertices()[4 * i];
            for (int j = 0; j < 4; ++j) {
                const auto& a = face[j];
                const auto& b = face[(j + 1) % 4];
                const std::array<float, 3> pos{16 * (a.x - x), 16 * (a.y - 1), 16 * (a.z - 8)};
                for (int k = 0; k < 3; ++k) {
                    lo[k] = std::min(lo[k], pos[k]);
                    hi[k] = std::max(hi[k], pos[k]);
                }
                // Each edge must span exactly its own length on the tile.
                const float length = std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
                if (length == 0 || std::abs(length - std::hypot(a.u - b.u, a.v - b.v)) > 0.0001f)
                    return testing::AssertionFailure() << "quad " << i << " has a wrong texture scale";
                if (a.y != b.y && std::abs(a.v - (2 - a.y)) > 0.0001f)
                    return testing::AssertionFailure() << "quad " << i << " has a wrong texture height";
            }
        }
        if (lo != min || hi != max)
            return testing::AssertionFailure()
                   << "bounds are " << testing::PrintToString(lo) << " to " << testing::PrintToString(hi);
        return testing::AssertionSuccess();
    }

    testing::AssertionResult HasFire(const Tessellator& mesh, const BlockLibrary& blocks, uint16_t fire,
                                     int x, int y, int z) {
        const auto& appearance = blocks.Look(fire);
        if (appearance.top <= 0 || appearance.bottom <= 0 || appearance.top == appearance.bottom)
            return testing::AssertionFailure() << "fire needs two textures";

        // The narrow axis identifies each strip, including its base and top offsets.
        struct Strip {
            bool spansZ;
            float base;
            float top;
            bool startsAtFarEdge;
            bool bottomTexture;
            bool mirrored;
        };
        constexpr std::array<Strip, 8> expected = {{
            {true, 0.7f, 0.2f, true, false, true},
            {true, 0.3f, 0.8f, false, false, true},
            {false, 0.3f, 0.8f, true, true, true},
            {false, 0.7f, 0.2f, false, true, true},
            {true, 0.0f, 0.1f, false, true, false},
            {true, 1.0f, 0.9f, true, true, false},
            {false, 1.0f, 0.9f, false, false, false},
            {false, 0.0f, 0.1f, true, false, false},
        }};
        auto approxEqual = [](float a, float b) {
            return std::abs(a - b) < 0.0001f;
        };
        size_t found = 0;
        for (size_t i = 0; i < mesh.Quads().size(); ++i) {
            const QuadInfo& quad = mesh.Quads()[i];
            if (quad.block != fire || quad.bx != x || quad.by != y || quad.bz != z)
                continue;
            if (found == expected.size() || quad.layer != static_cast<uint8_t>(RenderLayer::Cutout))
                return testing::AssertionFailure() << "quad " << i << " is not an expected cutout quad";
            const Strip& strip = expected[found++];
            const auto tile = static_cast<uint32_t>(strip.bottomTexture ? appearance.bottom : appearance.top);
            for (int corner = 0; corner < 4; ++corner) {
                const Vertex& v = mesh.Vertices()[i * 4 + corner];
                const bool tip = corner == 0 || corner == 3;
                const bool atFarEdge = (corner < 2) == strip.startsAtFarEdge;
                const bool highU = (corner < 2) == strip.mirrored;
                const float along = strip.spansZ ? v.z - z : v.x - x;
                const float across = strip.spansZ ? v.x - x : v.z - z;
                if (!approxEqual(v.y - y, tip ? 1.4f : 0.0f) ||
                    !approxEqual(along, atFarEdge ? 1.0f : 0.0f) ||
                    !approxEqual(across, tip ? strip.top : strip.base) ||
                    !approxEqual(v.u, highU ? 1.0f : 0.0f) || !approxEqual(v.v, tip ? 0.0f : 1.0f) ||
                    (v.light >> 16) != tile)
                    return testing::AssertionFailure()
                           << "strip " << found - 1 << " corner " << corner << " at " << v.x << "," << v.y
                           << "," << v.z << " uv " << v.u << "," << v.v;
            }
        }
        if (found != expected.size())
            return testing::AssertionFailure() << "found " << found << " strips";
        return testing::AssertionSuccess();
    }
}

TEST(BlockTextures, QuarterTurnsRespectThePackAndSurviveRemeshing) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));
    const std::array ids{BlockId("minecraft:test_rotating"), BlockId("minecraft:test_top"),
                         BlockId("minecraft:test_fixed")};
    Level level;
    level.EnsureChunk(-1, 0);
    for (int row = 0; row < 3; ++row)
        for (int x = -15; x < 0; ++x)
            level.SetBlock(x, 1, 2 + 4 * row, ids[row]);

    const auto sample = [&] {
        const bool capture = Tessellator::CaptureQuadInfo();
        Tessellator::SetCaptureQuadInfo(true);
        Tessellator mesh;
        mesh.Begin();
        BuildChunkMesh(level, {-1, 0}, mesh, &blocks, nullptr);
        mesh.End();
        Tessellator::SetCaptureQuadInfo(capture);
        std::array<std::array<unsigned, 15>, 6> corners{};
        for (size_t i = 0; i < mesh.Quads().size(); ++i) {
            const auto& quad = mesh.Quads()[i];
            const auto row = std::ranges::find(ids, quad.block);
            if (row == ids.end())
                continue;
            const Vertex* v = &mesh.Vertices()[i * 4];
            const bool top = std::all_of(v, v + 4, [](const Vertex& a) {
                return a.y == 2;
            });
            const bool south = std::all_of(v, v + 4, [&](const Vertex& a) {
                return a.z == quad.bz + 1;
            });
            if (!top && !south)
                continue;
            // Read the same physical corner regardless of the AO diagonal.
            for (int j = 0; j < 4; ++j)
                if (v[j].x == quad.bx && v[j].y == 2 && v[j].z == quad.bz + int(south)) {
                    const unsigned uv = (v[j].u > 0.5f ? 1u : 0u) | (v[j].v > 0.5f ? 2u : 0u);
                    corners[2 * (row - ids.begin()) + int(south)].at(static_cast<size_t>(quad.bx + 15)) =
                        1u << uv;
                }
        }
        return corners;
    };
    const auto corners = sample();
    EXPECT_EQ(corners, sample());
    for (size_t face = 0; face < corners.size(); ++face) {
        unsigned seen = 0;
        for (const unsigned corner : corners[face]) {
            EXPECT_NE(corner, 0u);
            seen |= corner;
        }
        EXPECT_EQ(seen, face < 3 ? 0xfu : 1u) << face;
    }
}

TEST(BlockTextures, TurningFacesMergeAndKeepTheTurnOfEachBlock) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));
    Level level;
    for (int cx = -2; cx <= 0; ++cx)
        for (int cz = -1; cz <= 1; ++cz) {
            level.EnsureChunk(cx, cz);
            for (int x = 0; x < 16; ++x)
                for (int z = 0; z < 16; ++z)
                    level.SetBlock(cx * 16 + x, 1, cz * 16 + z, BlockId("minecraft:test_rotating"));
        }

    // The coordinates at the middle of every block of the top, and the number of faces it takes.
    struct Top {
        size_t faces = 0;
        std::array<std::array<float, 2>, 256> middles{};
    };
    const auto build = [&] {
        Tessellator mesh;
        mesh.Begin();
        BuildChunkMesh(level, {-1, 0}, mesh, &blocks, nullptr);
        mesh.End();
        Top top;
        const auto& vertices = mesh.Vertices();
        for (size_t i = 0; i + 3 < vertices.size(); i += 4) {
            const Vertex* v = &vertices[i];
            if (!std::all_of(v, v + 4, [](const Vertex& a) {
                    return a.y == 2;
                }))
                continue;
            ++top.faces;
            const Vertex& low = *std::min_element(v, v + 4, [](const Vertex& a, const Vertex& b) {
                return a.x + a.z < b.x + b.z;
            });
            const Vertex& high = *std::max_element(v, v + 4, [](const Vertex& a, const Vertex& b) {
                return a.x + a.z < b.x + b.z;
            });
            for (float x = low.x; x < high.x; ++x)
                for (float z = low.z; z < high.z; ++z)
                    top.middles[static_cast<size_t>(z) * 16 + static_cast<size_t>(x + 16)] = {
                        low.u + (x + 0.5f - low.x) * (high.u - low.u) / (high.x - low.x),
                        low.v + (z + 0.5f - low.z) * (high.v - low.v) / (high.z - low.z)};
        }
        return top;
    };
    const Top flat = build();
    EXPECT_EQ(flat.faces, 1u);
    for (const auto& [u, v] : flat.middles) {
        EXPECT_GE(u, Tessellator::kTurnedFrom);
        EXPECT_GE(v, 0.0f);
    }

    level.SetBlock(-8, 1, 8, 0);
    const Top broken = build();
    EXPECT_GT(broken.faces, 1u);
    for (size_t i = 0; i < flat.middles.size(); ++i)
        if (i != 8 * 16 + 8) {
            EXPECT_EQ(broken.middles[i], flat.middles[i]) << i;
        }
}

TEST(RedstoneDustMesh, DustRunsToItsNeighboursAndUpBlocks) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));
    const uint16_t dust = BlockId("minecraft:redstone_wire"), stone = BlockId("minecraft:netherrack");
    const auto& look = blocks.Look(dust);
    const int cross = look.top, line = look.side;
    ASSERT_NE(cross, line);

    Level level;
    level.EnsureChunk(-1, 0);
    level.SetBlock(-14, 1, 2, dust); // alone
    for (int x = -10; x <= -8; ++x)
        level.SetBlock(x, 1, 2, dust); // a line
    for (int z = 6; z <= 7; ++z)
        level.SetBlock(-14, 1, z, dust);
    level.SetBlock(-13, 1, 6, dust); // a corner at 6
    level.SetBlock(-6, 1, 10, dust); // climbs the block beside it
    level.SetBlock(-5, 1, 10, stone);
    level.SetBlock(-5, 2, 10, dust);

    const bool capture = Tessellator::CaptureQuadInfo();
    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {-1, 0}, mesh, &blocks, nullptr);
    mesh.End();
    Tessellator::SetCaptureQuadInfo(capture);

    struct Face {
        int tile;
        std::array<float, 3> lo, hi;
    };
    const auto faces = [&](int x, int y, int z) {
        std::vector<Face> found;
        for (size_t i = 0; i < mesh.Quads().size(); ++i) {
            const QuadInfo& quad = mesh.Quads()[i];
            if (quad.block != dust || quad.bx != x || quad.by != y || quad.bz != z)
                continue;
            Face face{static_cast<int>(mesh.Vertices()[i * 4].light >> 16), {9, 9, 9}, {-9, -9, -9}};
            for (int corner = 0; corner < 4; ++corner) {
                const Vertex& v = mesh.Vertices()[i * 4 + corner];
                const float at[3] = {v.x - x, v.y - y, v.z - z};
                for (size_t k = 0; k < 3; ++k) {
                    face.lo[k] = std::min(face.lo[k], at[k]);
                    face.hi[k] = std::max(face.hi[k], at[k]);
                }
            }
            found.push_back(face);
        }
        return found;
    };
    const auto alone = faces(-14, 1, 2);
    ASSERT_EQ(alone.size(), 1);
    EXPECT_EQ(alone[0].tile, cross);
    EXPECT_FLOAT_EQ(alone[0].lo[0], 0);
    EXPECT_FLOAT_EQ(alone[0].hi[2], 1);
    for (int x = -10; x <= -8; ++x) {
        const auto part = faces(x, 1, 2);
        ASSERT_EQ(part.size(), 1);
        EXPECT_EQ(part[0].tile, line) << x;
    }
    const auto corner = faces(-14, 1, 6);
    ASSERT_EQ(corner.size(), 1);
    EXPECT_EQ(corner[0].tile, cross);
    EXPECT_FLOAT_EQ(corner[0].lo[0], 0.3125f) << "no arm to the west";
    EXPECT_FLOAT_EQ(corner[0].hi[0], 1);
    EXPECT_FLOAT_EQ(corner[0].lo[2], 0.3125f) << "no arm to the north";
    EXPECT_FLOAT_EQ(corner[0].hi[2], 1);
    const auto climbing = faces(-6, 1, 10);
    ASSERT_EQ(climbing.size(), 2) << "a line on the floor and one up the wall";
    EXPECT_EQ(climbing[0].tile, line);
    EXPECT_EQ(climbing[1].tile, line);
    EXPECT_FLOAT_EQ(climbing[1].lo[0], 1 - 0.015625f);
    EXPECT_GT(climbing[1].hi[1], 1);
}

TEST(GroundFireMesh, WallsAndFireMatchBedrock) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));

    const StateValue age = int32_t{0};
    const StateValue north = true;
    auto& palette = BlockRegistry::Instance();
    const uint16_t fire =
        palette.Intern("minecraft:fire", {{"age", age}, {"minecraft:connection_north", north}});
    const uint16_t soulFire = palette.Intern("minecraft:soul_fire", {{"age", age}});
    auto wall = [&](const char* east, const char* northArm, const char* south, const char* west, bool post) {
        return palette.Intern("minecraft:test_wall", {{"wall_connection_type_east", std::string(east)},
                                                      {"wall_connection_type_north", std::string(northArm)},
                                                      {"wall_connection_type_south", std::string(south)},
                                                      {"wall_connection_type_west", std::string(west)},
                                                      {"wall_post_bit", post}});
    };
    Level level;
    level.EnsureChunk(-1, 0);
    level.SetBlock(-12, 0, 3, BlockId("minecraft:netherrack"));
    level.SetBlock(-12, 1, 3, fire);
    level.SetBlock(-8, 0, 8, BlockId("minecraft:soul_soil"));
    level.SetBlock(-8, 1, 8, soulFire);
    level.SetBlock(-4, 0, 13, BlockId("minecraft:soul_sand"));
    level.SetBlock(-4, 1, 13, soulFire);

    level.SetBlock(-12, 1, 8, wall("none", "none", "none", "none", true));
    level.SetBlock(-9, 1, 8, wall("none", "short", "short", "none", false));
    level.SetBlock(-6, 1, 8, wall("tall", "none", "none", "tall", false));
    level.SetBlock(-3, 1, 8, wall("none", "none", "short", "tall", true));
    level.SetBlock(-15, 1, 8, wall("none", "none", "short", "none", false));

    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {-1, 0}, mesh, &blocks, nullptr);
    mesh.End();
    EXPECT_TRUE(HasWall(mesh, -12, {4, 0, 4}, {12, 16, 12})) << "a lone post";
    EXPECT_TRUE(HasWall(mesh, -9, {5, 0, 0}, {11, 14, 16}));
    EXPECT_TRUE(HasWall(mesh, -6, {0, 0, 5}, {16, 16, 11}));
    EXPECT_TRUE(HasWall(mesh, -3, {0, 0, 4}, {12, 16, 16}));
    EXPECT_TRUE(HasWall(mesh, -15, {4, 0, 4}, {12, 16, 16})) << "The end of a wall lost its post";
    EXPECT_TRUE(HasFire(mesh, blocks, fire, -12, 1, 3));
    EXPECT_TRUE(HasFire(mesh, blocks, soulFire, -8, 1, 8));
    EXPECT_TRUE(HasFire(mesh, blocks, soulFire, -4, 1, 13));
}

TEST(EndGatewayMesh, IsACubeWithTheLookOfThePortal) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));
    const uint16_t gateway = BlockId("minecraft:end_gateway");
    const auto* portal = blocks.LookByName("minecraft:end_portal");
    ASSERT_TRUE(portal);
    ASSERT_NE(portal->top, blocks.Look(gateway).top);

    Level level;
    level.EnsureChunk(0, 0);
    level.SetBlock(4, 1, 4, gateway);
    level.SetBlock(4, 0, 4, BlockId("minecraft:netherrack"));
    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, &blocks, nullptr);
    mesh.End();
    int faces = 0;
    for (size_t i = 0; i < mesh.Quads().size(); ++i) {
        if (mesh.Quads()[i].block != gateway)
            continue;
        ++faces;
        EXPECT_EQ(mesh.Vertices()[i * 4].light >> 16, static_cast<uint32_t>(portal->top));
    }
    EXPECT_EQ(faces, 5) << "the block below hides one side";
}

TEST(PortalMesh, EndIsSeamlessAndNetherFollowsAxis) {
    const perlin::test::TempDirectory temporary;
    const auto& root = temporary.Path();
    WritePack(root);
    BlockLibrary blocks;
    ASSERT_TRUE(blocks.EnsureLoaded((root / "perlin").string(), (root / "resource_pack").string()));
    const uint16_t end = BlockId("minecraft:end_portal");
    auto& palette = BlockRegistry::Instance();
    const auto portalX = palette.Intern("minecraft:portal", {{"portal_axis", std::string("x")}});
    const auto portalZ = palette.Intern("minecraft:portal", {{"portal_axis", std::string("z")}});
    Level level;
    level.EnsureChunk(0, 0);
    level.SetBlock(1, 1, 1, end);
    level.SetBlock(4, 1, 4, portalX);
    level.SetBlock(5, 1, 4, portalX);
    level.SetBlock(9, 1, 9, portalZ);
    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, &blocks, nullptr);
    mesh.End();
    int surfaces = 0, vertical = 0;
    for (size_t i = 0; i < mesh.Quads().size(); ++i) {
        const auto& quad = mesh.Quads()[i];
        const Vertex* face = &mesh.Vertices()[i * 4];
        if (quad.block == end) {
            ++surfaces;
            EXPECT_EQ(quad.layer, static_cast<uint8_t>(RenderLayer::Solid));
            for (int j = 0; j < 4; ++j) {
                EXPECT_FLOAT_EQ(face[j].y, 1.75f);
                EXPECT_GT(face[j].u, 0.0f);
                EXPECT_LT(face[j].u, 1.0f);
                EXPECT_GT(face[j].v, 0.0f);
                EXPECT_LT(face[j].v, 1.0f);
            }
            continue;
        }
        ++vertical;
        EXPECT_EQ(quad.layer, static_cast<uint8_t>(RenderLayer::TranslucentCull));
        for (int j = 0; j < 4; ++j) {
            const auto& v = face[j];
            const float across = quad.block == portalX ? v.z - quad.bz : v.x - quad.bx;
            EXPECT_FLOAT_EQ(std::abs(across - 0.5f), 0.125f);
            EXPECT_NEAR(v.v, 2.0f - v.y, 0.001f);
        }
    }
    EXPECT_EQ(surfaces, 1);
    EXPECT_EQ(vertical, 6);
}
