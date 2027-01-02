#include "SelfTestGlobals.hpp"
#include "TestEnvironment.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/hand/ItemLook.hpp"
#include "client/systems/multiplayer/CustomBlocks.hpp"

#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <thread>
#include <tuple>

namespace perlin {
    struct MesherTestAccess {
        static void MakeReady(BlockLibrary& blocks) {
            blocks.ready = true;
        }
    };
}

namespace {
    using namespace perlin;

    // An uncompressed 16x16 image of one colour.
    void WriteImage(const std::filesystem::path& file, char shade, char alpha = '\xff') {
        std::filesystem::create_directories(file.parent_path());
        const char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 16, 0, 32, 8};
        std::ofstream out(file, std::ios::binary);
        out.write(header, sizeof(header));
        for (int i = 0; i < 16 * 16; ++i)
            out.put(shade).put(shade).put(shade).put(alpha);
    }

    void WritePack(const std::filesystem::path& pack) {
        // The side of the cube shares its name with the block, as in many server packs.
        WriteImage(pack / "textures/blocks/cube.tga", 80);
        WriteImage(pack / "textures/blocks/cube_top.tga", 120);
        WriteImage(pack / "textures/items/badge.tga", 40);
        std::filesystem::create_directories(pack / "models");
        std::ofstream(pack / "textures/terrain_texture.json") << R"({"texture_data":{
            "test:side":{"textures":"textures/blocks/cube"},"test:top":{"textures":"textures/blocks/cube_top"}}})";
        std::ofstream(pack / "textures/item_texture.json")
            << R"({"texture_data":{"test:badge":{"textures":"textures/items/badge"}}})";
        std::ofstream(pack / "blocks.json") << R"({
            "test:cube":{"textures":{"up":"test:top","down":"test:top","side":"test:side"}},
            "test:shaped":{"textures":"test:side"},"test:labelled":{"textures":"test:side"}})";
    }
}

namespace perlin::test {
    TEST(ServerBlockItems, ServersTellWhichItemsAreHeldByTheirHandle) {
        const auto item = [](const char* name, std::optional<bool> equipped) {
            std::string nbt{10, 0};
            if (equipped) {
                nbt += std::string{10, 15} + "item_properties" + std::string{1, 13} + "hand_equipped";
                nbt += std::string{static_cast<char>(*equipped), 0};
            }
            nbt += '\0';
            proto::ItemstatesEntry entry;
            entry.name = name;
            entry.nbt.bytes.assign(nbt.begin(), nbt.end());
            return entry;
        };
        std::map<std::string, itemcooldown::Definition, std::less<>> cooldowns;
        ASSERT_EQ(
            RegisterCustomItems({item("test:duel", true), item("test:flat_sword", false),
                                 item("test:plain", std::nullopt), item("test:old_sword", std::nullopt)},
                                cooldowns),
            size_t{4});
        const ui::UiAssets assets;
        const auto grip = [&assets](const char* name) {
            return hand::itemLook(name, 0, assets.HandEquipped(name)).grip;
        };
        EXPECT_EQ(grip("test:duel"), HeldGrip::Tool) << "the server says so, whatever the name is";
        EXPECT_TRUE(hand::itemLook("test:duel", 0, assets.HandEquipped("test:duel")).tool);
        EXPECT_EQ(grip("test:flat_sword"), HeldGrip::Flat);
        EXPECT_EQ(grip("test:plain"), HeldGrip::Flat);
        EXPECT_EQ(grip("test:old_sword"), HeldGrip::Tool) << "the name decides when the server says nothing";
        ServerBlocks::Instance().ClearItems();
    }

    TEST(ServerBlockItems, ItemsKeepTheTagsOfTheServer) {
        const auto text = [](std::string_view value) {
            return std::string{static_cast<char>(value.size())}.append(value);
        };
        const auto name = [&](char type, std::string_view key) {
            return std::string{type}.append(text(key));
        };
        constexpr char kEnd = 0, kString = 8, kList = 9, kCompound = 10;
        const auto list = [&](std::string_view key, std::string_view tag) {
            return name(kList, key) + std::string{kString, 2} + text(tag);
        };
        proto::ItemstatesEntry entry;
        entry.name = "test:blade";
        const std::string nbt = std::string{kCompound, 0} + name(kCompound, "components") +
                                list("item_tags", "minecraft:is_sword") + name(kCompound, "minecraft:tags") +
                                list("tags", "test:swings") + kEnd + kEnd + kEnd;
        entry.nbt.bytes.assign(nbt.begin(), nbt.end());
        std::map<std::string, itemcooldown::Definition, std::less<>> cooldowns;
        ASSERT_EQ(RegisterCustomItems({entry}, cooldowns), size_t{1});
        const auto& items = ServerBlocks::Instance();
        EXPECT_TRUE(items.ItemHasTag("test:blade", "minecraft:is_sword"));
        EXPECT_TRUE(items.ItemHasTag("test:blade", "test:swings"));
        EXPECT_FALSE(items.ItemHasTag("test:blade", "minecraft:is_axe"));
        EXPECT_FALSE(items.ItemHasTag("test:other", "minecraft:is_sword"));
        ServerBlocks::Instance().ClearItems();
    }

    TEST(ServerBlockItems, BlocksWithoutGeometryAreCubes) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        WritePack(pack);
        G().serverPacks.AddDirectory(pack.string());

        auto& definitions = G().serverBlocks;
        const std::vector<CustomBlockDef> defs{
            {.name = "test:cube", .json = R"({"components":{}})"},
            {.name = "test:labelled", .json = R"({"components":{}})"},
            {.name = "test:shaped",
             .json = R"({"components":{"minecraft:geometry":"minecraft:geometry.full_block",
                             "minecraft:material_instances":{"*":{"texture":"test:side"}}}})"}};
        definitions.Replace(defs, {});
        CustomItemDef labelled;
        labelled.name = "test:labelled";
        labelled.icon = "test:badge";
        definitions.SetItem(std::move(labelled));

        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        ui::UiAssets assets;
        assets.Configure(data.Path().string(), &blocks);
        EXPECT_TRUE(assets.BlocksReady("minecraft:stone"))
            << "a server block's item waits for the server's blocks";
        EXPECT_FALSE(assets.BlocksReady("test:cube;0"))
            << "a server block's item waits for the server's blocks";
        assets.Item("test:cube");

        blocks.ApplyCustom(data.Path().string(), 0);
        EXPECT_TRUE(assets.BlocksReady("test:cube;0")) << "the server's blocks are built";
        const auto* icon = assets.Item("test:cube");
        ASSERT_TRUE(icon) << "a server block without geometry has a cube icon with its own faces";
        EXPECT_TRUE(icon->block);
        EXPECT_NE(icon->top, icon->left);

        const auto faces = [&](const char* name) {
            std::vector<attachable::Quad> quads;
            Texture atlas;
            assets.ItemMesh({.name = name, .count = 1}, true, quads, atlas);
            return quads.size();
        };
        EXPECT_EQ(faces("test:cube"), size_t{6}) << "a server block without geometry is a cube in the hand";
        EXPECT_EQ(faces("test:shaped"), size_t{6}) << "a server block with geometry is drawn from it";
        EXPECT_FALSE(blocks.LookByName("test:shaped")->carriedFaces[0])
            << "a server block with geometry is not replaced by a cube";
        const auto* label = assets.Item("test:labelled");
        EXPECT_EQ(faces("test:labelled"), 0) << "an item's own icon wins";
        ASSERT_TRUE(label);
        EXPECT_FALSE(label->block);

        definitions.Replace(defs, {});
        EXPECT_FALSE(definitions.Pending()) << "a server that defines the same blocks again keeps them built";
        definitions.Replace({defs[0]}, {});
        EXPECT_TRUE(definitions.Pending()) << "other definitions are built again";
        EXPECT_FALSE(definitions.MiningHardness("test:shaped")) << "a block of the last server is gone";
    }

    TEST(ServerBlockItems, ItemsWithoutComponentsTakeTheIconOfTheirPack) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        WritePack(pack);
        std::filesystem::create_directories(pack / "items");
        std::ofstream(pack / "items/ghost_red.json") << R"({"format_version":"1.10","minecraft:item":{
            "description":{"identifier":"test:ghost_red"},"components":{"minecraft:icon":"test:badge"}}})";
        G().serverPacks.AddDirectory(pack.string());
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        ui::UiAssets assets;
        assets.Configure(data.Path().string(), &blocks);
        const auto* icon = assets.Item("test:ghost_red");
        ASSERT_TRUE(icon);
        EXPECT_FALSE(icon->generic);
        ASSERT_FALSE(icon->rgba.empty());
        EXPECT_EQ(icon->rgba[0], 40) << "the pack names the picture, not the item";
    }

    TEST(ServerBlockItems, BlocksWithGeometryHaveTheirModelAsIcon) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        WritePack(pack);
        // The sheet of the model shares its name with the block.
        WriteImage(pack / "textures/blocks/lamp.tga", 100, '\x80');
        WriteImage(pack / "textures/blocks/core.tga", '\xff');
        std::ofstream(pack / "textures/terrain_texture.json") << R"({"texture_data":{
            "lamp":{"textures":"textures/blocks/lamp"},"core":{"textures":"textures/blocks/core"}}})";
        const auto cube = [](const char* origin, const char* size, const char* material) {
            std::string faces;
            for (const char* face : {"north", "south", "east", "west", "up", "down"})
                faces += std::string(faces.empty() ? "" : ",") + "\"" + face +
                         R"(":{"uv":[0,0],"uv_size":[16,16],"material_instance":")" + material + "\"}";
            return std::string(R"({"origin":)") + origin + R"(,"size":)" + size + R"(,"uv":{)" + faces + "}}";
        };
        std::ofstream(pack / "models/lamp.json")
            << R"({"minecraft:geometry":[{"description":{"identifier":"geometry.lamp","texture_width":16,
                   "texture_height":16},"bones":[{"name":"lamp","cubes":[)"
            << cube("[-8,0,-8]", "[16,16,16]", "shell") << "," << cube("[-4,4,-4]", "[8,8,8]", "core")
            << "]}]}]}";
        G().serverPacks.AddDirectory(pack.string());

        const std::string look = R"({"components":{"minecraft:geometry":{"identifier":"geometry.lamp"},
            "minecraft:material_instances":{"mappings":{},"materials":{
                "*":{"texture":"lamp","render_method":"blend"},
                "shell":{"texture":"lamp","render_method":"blend"},
                "core":{"texture":"core","render_method":"blend"}}}}})";
        G().serverBlocks.Replace({{.name = "test:lamp", .json = look}, {.name = "test:marked", .json = look}},
                                 {});
        CustomItemDef marked;
        marked.name = "test:marked";
        marked.icon = "test:badge";
        G().serverBlocks.SetItem(std::move(marked));
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        ui::UiAssets assets;
        assets.Configure(data.Path().string(), &blocks);
        blocks.ApplyCustom(data.Path().string(), 0);

        Texture icon;
        ASSERT_TRUE(assets.ItemIcon("test:lamp;0", icon));
        ASSERT_EQ(icon.width, 64);
        const auto pixel = [&](int x, int y) {
            return &icon.pixels[(static_cast<size_t>(y) * icon.width + x) * 4];
        };
        EXPECT_EQ(pixel(1, 1)[3], 0) << "the icon is the model, not a square of its texture";
        EXPECT_NEAR(pixel(32, 12)[3], 128, 2) << "the shell lets the slot through";
        EXPECT_NEAR(pixel(32, 12)[0], 100, 2);
        EXPECT_EQ(pixel(32, 32)[3], 255);
        EXPECT_NEAR(pixel(32, 32)[0], 177, 3) << "the core shows through the shell";

        ASSERT_TRUE(assets.ItemIcon("test:marked;0", icon));
        EXPECT_EQ(icon.width, 16) << "an item's own icon wins";
    }

    TEST(ServerBlockItems, PicturesMayBeNamedWithTheirEnding) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        WritePack(pack);
        WriteImage(pack / "textures/blocks/lucky.tga", 90);
        std::ofstream(pack / "textures/terrain_texture.json")
            << R"({"texture_data":{"test.lucky":{"textures":"textures/blocks/lucky.tga"}}})";
        G().serverPacks.AddDirectory(pack.string());
        std::ofstream(pack / "blocks.json") << R"({"test:lucky_block":{"textures":"test.lucky"}})";
        G().serverBlocks.Replace({{.name = "test:lucky_block", .json = R"({"components":{}})"}}, {});
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        blocks.ApplyCustom(data.Path().string(), 0);
        const auto* look = blocks.LookByName("test:lucky_block");
        ASSERT_NE(look, nullptr);
        std::vector<uint8_t> pixels;
        ASSERT_TRUE(blocks.TilePixels(look->side, pixels));
        ASSERT_FALSE(pixels.empty());
        EXPECT_EQ(pixels[0], 90) << "the picture of the pack, not a generated one";
    }

    TEST(ServerBlockItems, PacksReadAheadGiveTheSameBlocks) {
        TempDataDir data;
        const auto low = data.Path() / "low", high = data.Path() / "high";
        WritePack(low);
        // Both packs have the model and the picture. The order of the packs decides, not who is read first.
        for (const auto& [pack, width] : {std::pair(low, 4), std::pair(high, 8)}) {
            WriteImage(pack / "textures/blocks/post.tga", static_cast<char>(width * 10));
            std::filesystem::create_directories(pack / "models/blocks");
            std::ofstream(pack / "textures/terrain_texture.json")
                << R"({"texture_data":{"post":{"textures":"textures/blocks/post"}}})";
            std::ofstream(pack / "models/blocks/post.json")
                << R"({"minecraft:geometry":[{"description":{"identifier":"geometry.post","texture_width":16,
                    "texture_height":16},"bones":[{"name":"post","cubes":[{"origin":[-8,0,-8],"size":[)"
                << width << R"(,16,16],"uv":{"up":{"uv":[0,0],"uv_size":[16,16]}}}]}]}]})";
            G().serverPacks.AddDirectory(pack.string());
        }
        const std::string look = R"({"components":{"minecraft:geometry":{"identifier":"geometry.post"},
            "minecraft:material_instances":{"mappings":{},"materials":{"*":{ "texture" : "post"}}}}})";
        G().serverBlocks.Replace({{.name = "test:post", .json = look}}, {});
        EXPECT_EQ(G().serverBlocks.TextureNames(), std::vector<std::string>{"post"});
        const std::string root = data.Path().string();
        const auto describe = [&](BlockLibrary& blocks) {
            std::vector<uint8_t> pixels;
            const auto quads = blocks.Geometry().ItemQuads("test:post", 0);
            EXPECT_EQ(quads.size(), 1u);
            if (!quads.empty())
                EXPECT_TRUE(blocks.TilePixels(quads[0].tile, pixels));
            return std::tuple(quads.empty() ? 0.0f : std::abs(quads[0].pos[0][0] - quads[0].pos[2][0]),
                              pixels.empty() ? 0 : pixels[0]);
        };
        BlockLibrary direct, ahead;
        MesherTestAccess::MakeReady(direct);
        MesherTestAccess::MakeReady(ahead);
        direct.ApplyCustom(root, 0);
        G().serverBlocks.Requeue();
        EXPECT_FALSE(ahead.PrepareCustom(root)) << "the packs are read on another thread";
        while (!ahead.PrepareCustom(root))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        ahead.ApplyCustom(root, 40);
        EXPECT_EQ(describe(ahead), describe(direct));
        EXPECT_NE(std::get<1>(describe(ahead)), 0);
    }

    TEST(ServerBlockItems, ModelsRunWestAlongTheirXAxis) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        WritePack(pack);
        WriteImage(pack / "textures/blocks/post.tga", 100);
        std::ofstream(pack / "textures/terrain_texture.json")
            << R"({"texture_data":{"post":{"textures":"textures/blocks/post"}}})";
        std::ofstream(pack / "models/post.json") << R"({"minecraft:geometry":[{
            "description":{"identifier":"geometry.post","texture_width":16,"texture_height":16},
            "bones":[{"name":"post","cubes":[{"origin":[1,0,-5],"size":[7,16,10],"uv":{
                "north":{"uv":[0,0],"uv_size":[7,16]},"up":{"uv":[10,12],"uv_size":[-7,-10]}}}]}]}]})";
        G().serverPacks.AddDirectory(pack.string());
        const auto look = [](const char* turn) {
            return std::string(R"({"components":{"minecraft:geometry":{"identifier":"geometry.post"},
                "minecraft:material_instances":{"mappings":{},"materials":{"*":{"texture":"post"}}},
                "minecraft:transformation":{"RX":0,"RY":)") +
                   turn + R"(,"RZ":0,"SX":1,"SY":1,"SZ":1,"TX":0,"TY":0,"TZ":0}}})";
        };
        G().serverBlocks.Replace(
            {{.name = "test:west", .json = look("0")}, {.name = "test:north", .json = look("3")}}, {});
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        blocks.ApplyCustom(data.Path().string(), 0);
        // The portals of CubeCraft name the side where their post stands.
        const auto centre = [&](const char* name) {
            glm::vec3 sum(0.0f);
            const auto quads = blocks.Geometry().ItemQuads(name, 0);
            EXPECT_EQ(quads.size(), 2u);
            for (const auto& quad : quads)
                for (const auto& p : quad.pos)
                    sum += glm::vec3(p[0], p[1], p[2]) / 8.0f;
            return sum;
        };
        EXPECT_LT(centre("test:west").x, 0.4f);
        EXPECT_LT(centre("test:north").z, 0.4f);
        const auto west = blocks.Geometry().ItemQuads("test:west", 0);
        const auto top = std::ranges::find(west, 1, &ModelQuad::dir);
        ASSERT_NE(top, west.end());
        for (int i = 0; i < 4; ++i) {
            EXPECT_FLOAT_EQ(top->uv[i][0], top->pos[i][0] < 0.3f ? 3.0f : 10.0f) << "the texture runs east";
            EXPECT_FLOAT_EQ(top->uv[i][1], top->pos[i][2] < 0.5f ? 2.0f : 12.0f) << "and south";
        }
    }

    TEST(ServerBlockItems, LargeSheetsKeepEveryPixelOfAFace) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        std::filesystem::create_directories(pack / "textures/block");
        std::filesystem::create_directories(pack / "models/blocks");
        std::ofstream(pack / "textures/terrain_texture.json")
            << R"({"texture_data":{"sofa":{"textures":"textures/block/sofa"}}})";
        // Laid out like the sofa of CubeCraft. The second one has faces wider than a tile, one of them
        // at the end of the sheet.
        std::ofstream(pack / "models/blocks/sofa.json") << R"({"minecraft:geometry":[
            {"description":{"identifier":"geometry.sofa","texture_width":256,"texture_height":256},
             "bones":[{"name":"root","cubes":[{"origin":[-8,2,-8],"size":[16,6,16],"uv":[0,64]},
                                              {"origin":[-8,8,2],"size":[16,10,6],"uv":[0,86]}]}]},
            {"description":{"identifier":"geometry.wide","texture_width":256,"texture_height":256},
             "bones":[{"name":"root","cubes":[
                 {"origin":[-16,0,-4],"size":[32,20,8],"uv":[3,5],"mirror":true},
                 {"origin":[-16,0,-4],"size":[32,20,8],"uv":{
                     "north":{"uv":[219,235],"uv_size":[37,21]},
                     "up":{"uv":[10,100],"uv_size":[20,30],"uv_rotation":90}}}]}]}]})";
        {
            std::ofstream out(pack / "textures/block/sofa.tga", std::ios::binary);
            const char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 32, 40};
            out.write(header, sizeof(header));
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x)
                    out.put('\x7f').put(static_cast<char>(y)).put(static_cast<char>(x)).put('\xff');
        }
        G().serverPacks.AddDirectory(pack.string());
        const auto look = [](const std::string& model) {
            return R"({"components":{"minecraft:geometry":")" + model +
                   R"(","minecraft:material_instances":{"*":{"texture":"sofa"}}}})";
        };
        G().serverBlocks.Replace({{.name = "test:sofa", .json = look("geometry.sofa")},
                                  {.name = "test:wide", .json = look("geometry.wide")}},
                                 {});
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        ASSERT_TRUE(blocks.ApplyCustom(data.Path().string(), 0));
        const int size = blocks.OwnTilePx();
        // The place on the sheet that a face shows at a point between its corners.
        const auto shown = [&](const ModelQuad& quad, float s, float t) {
            float uv[2];
            for (int a = 0; a < 2; ++a)
                uv[a] = quad.uv[0][a] + (quad.uv[3][a] - quad.uv[0][a]) * s +
                        (quad.uv[1][a] - quad.uv[0][a]) * t;
            const int x = static_cast<int>(uv[0] * static_cast<float>(size) / 16.0f);
            const int y = static_cast<int>(uv[1] * static_cast<float>(size) / 16.0f);
            const auto* pixel =
                &blocks.AtlasPixels().at((static_cast<size_t>(quad.tile) * size * size + y * size + x) * 4);
            return std::pair<int, int>{pixel[0], pixel[1]};
        };
        const auto pixels = [&](const char* name, int dir) {
            std::map<std::pair<int, int>, int> seen;
            for (const auto& quad : blocks.Geometry().ItemQuads(name, 0)) {
                if (quad.dir != dir)
                    continue;
                const int across = static_cast<int>(std::lround(
                    std::hypot(quad.uv[3][0] - quad.uv[0][0], quad.uv[3][1] - quad.uv[0][1])));
                const int along = static_cast<int>(std::lround(
                    std::hypot(quad.uv[1][0] - quad.uv[0][0], quad.uv[1][1] - quad.uv[0][1])));
                for (int s = 0; s < across; ++s)
                    for (int t = 0; t < along; ++t)
                        ++seen[shown(quad, (static_cast<float>(s) + 0.5f) / static_cast<float>(across),
                                     (static_cast<float>(t) + 0.5f) / static_cast<float>(along))];
            }
            return seen;
        };
        using Areas = std::vector<std::array<int, 4>>;
        const auto expected = [](const Areas& areas) {
            std::map<std::pair<int, int>, int> all;
            for (const auto& [x, y, w, h] : areas)
                for (int v = y; v < y + h; ++v)
                    for (int u = x; u < x + w; ++u)
                        ++all[{u, v}];
            return all;
        };
        EXPECT_EQ(pixels("test:sofa", 1), expected({{16, 64, 16, 16}, {6, 86, 16, 6}}));
        EXPECT_EQ(pixels("test:sofa", 0), expected({{32, 64, 16, 16}, {22, 86, 16, 6}}));
        EXPECT_EQ(pixels("test:sofa", 2), expected({{16, 80, 16, 6}, {6, 92, 16, 10}}));
        EXPECT_EQ(pixels("test:sofa", 3), expected({{48, 80, 16, 6}, {28, 92, 16, 10}}));
        EXPECT_EQ(pixels("test:wide", 2), expected({{11, 13, 32, 20}, {219, 235, 37, 21}}));
        EXPECT_EQ(pixels("test:wide", 1), expected({{11, 5, 32, 8}, {10, 100, 20, 30}}));

        // A face in several parts covers the same area and runs the same way as one in a single part.
        float area = 0;
        for (const auto& quad : blocks.Geometry().ItemQuads("test:wide", 0)) {
            if (quad.dir != 2)
                continue;
            const auto at = [&](int i) {
                return glm::vec3(quad.pos[i][0], quad.pos[i][1], quad.pos[i][2]);
            };
            area += glm::length(glm::cross(at(1) - at(0), at(3) - at(0)));
        }
        EXPECT_NEAR(area, 2 * 2.0f * 1.25f, 1e-4f);
    }

    TEST(ServerBlockItems, AnimatedGeometryCropsEachFrameBeforeSampling) {
        TempDataDir data;
        const auto pack = data.Path() / "pack";
        std::filesystem::create_directories(pack / "textures/block");
        std::filesystem::create_directories(pack / "models/blocks");
        std::ofstream(pack / "textures/terrain_texture.json") << R"({"texture_data":{
            "panel":{"textures":"textures/block/strip"},"rim":{"textures":"textures/block/strip"},
            "fixed":{"textures":"textures/block/strip"}}})";
        std::ofstream(pack / "textures/flipbook_textures.json") << R"([
            {"atlas_tile":"panel","flipbook_texture":"textures/block/strip","ticks_per_frame":10,"blend_frames":false},
            {"atlas_tile":"rim","flipbook_texture":"textures/block/strip","ticks_per_frame":10,"frames":[1,0],"blend_frames":false}])";
        std::ofstream(pack / "models/blocks/rim.geo.json") << R"({"minecraft:geometry":[{
            "description":{"identifier":"geometry.test.rim","texture_width":32,"texture_height":32},
            "bones":[{"name":"rim","cubes":[{"origin":[-8,0,-1],"size":[16,16,2],"uv":{
                "north":{"uv":[0,0],"uv_size":[16,16]},
                "south":{"uv":[16,16],"uv_size":[16,16]}}}]}]}]})";
        {
            std::ofstream out(pack / "textures/block/strip.tga", std::ios::binary);
            const char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 64, 0, 32, 40};
            out.write(header, sizeof(header));
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 32; ++x) {
                    const char shade = static_cast<char>(10 + (y / 16) * 20 + (x / 16) * 10);
                    out.put(shade).put(shade).put(shade).put('\xff');
                }
        }
        G().serverPacks.AddDirectory(pack.string());
        G().serverBlocks.Replace(
            {{.name = "test:panel",
              .json =
                  R"({"components":{"minecraft:geometry":"minecraft:geometry.full_block","minecraft:material_instances":{"*":{"texture":"panel"}}}})"},
             {.name = "test:rim",
              .json =
                  R"({"components":{"minecraft:geometry":"geometry.test.rim","minecraft:material_instances":{"*":{"texture":"rim"}}}})"},
             {.name = "test:fixed",
              .json =
                  R"({"components":{"minecraft:geometry":"geometry.test.rim","minecraft:material_instances":{"*":{"texture":"fixed"}}}})"}},
            {});
        BlockLibrary blocks;
        MesherTestAccess::MakeReady(blocks);
        ASSERT_TRUE(blocks.ApplyCustom(data.Path().string(), 0));
        const auto panel = blocks.Geometry().ItemQuads("test:panel", 0);
        const auto rim = blocks.Geometry().ItemQuads("test:rim", 0);
        const auto fixed = blocks.Geometry().ItemQuads("test:fixed", 0);
        ASSERT_EQ(panel.size(), 6u);
        ASSERT_EQ(rim.size(), 2u);
        ASSERT_EQ(fixed.size(), 2u);
        const auto sample = [&](const ModelQuad& face) {
            const size_t size = blocks.OwnTilePx();
            return blocks.AtlasPixels().at(static_cast<size_t>(face.tile) * size * size * 4);
        };
        const auto check = [&](uint64_t tick, int centre, int first, int second) {
            blocks.PollAnimation(tick, [](int, const uint8_t*) {});
            EXPECT_EQ(sample(panel[0]), centre);
            EXPECT_EQ(sample(rim[0]), first);
            EXPECT_EQ(sample(rim[1]), second);
            EXPECT_EQ(sample(fixed[0]), 10);
            EXPECT_EQ(sample(fixed[1]), 40);
        };
        check(0, 10, 50, 80);
        check(9, 10, 50, 80);
        check(10, 50, 10, 40);
        check(20, 10, 50, 80);
    }

    TEST(BlockGeometry, ServersPackTheLightOfAMaterial) {
        const auto fetch = [](const BlockGeometry::MaterialTexture&, const std::string&) {
            return 1;
        };
        BlockGeometry geometry;
        TempDataDir pack;
        std::filesystem::create_directories(pack.Path() / "models");
        const auto quad = [&](const std::string& materials) {
            geometry.AddCustom("test:lit",
                               R"({"components":{"minecraft:geometry":"minecraft:geometry.full_block",
                                   "minecraft:material_instances":)" +
                                   materials + "}}",
                               {pack.Path().string()}, "", fetch);
            return geometry.ItemQuads("test:lit", 0).at(0);
        };
        const auto on =
            quad(R"({"materials":{"*":{"texture":"a","packed_bools":1,"ambient_occlusion":1.0}}})");
        EXPECT_TRUE(on.shade);
        EXPECT_EQ(on.aoExponent, 1.0f);
        const auto off =
            quad(R"({"materials":{"*":{"texture":"a","packed_bools":2,"ambient_occlusion":0.0}}})");
        EXPECT_FALSE(off.shade) << "the second bit is another setting";
        EXPECT_EQ(off.aoExponent, 0.0f);
        const auto missing = quad(R"({"materials":{"*":{"texture":"a"}}})");
        EXPECT_FALSE(missing.shade) << "a setting that the server leaves out is off";
        EXPECT_EQ(missing.aoExponent, 0.0f);
        const auto written = quad(R"({"*":{"texture":"a","face_dimming":false}})");
        EXPECT_FALSE(written.shade);
        EXPECT_TRUE(quad(R"({"*":{"texture":"a"}})").shade) << "in a pack it is on";
    }

    TEST(BlockGeometry, OnlyChangedBlocksAreBakedAgain) {
        const std::string cube = R"({"components":{"minecraft:geometry":"minecraft:geometry.full_block",
            "minecraft:material_instances":{"*":{"texture":"test"}}}})";
        int tile = 1;
        const auto fetch = [&](const BlockGeometry::MaterialTexture&, const std::string&) {
            return tile;
        };
        const auto stays = G().blockRegistry.Intern("test:stays", {});
        const auto changes = G().blockRegistry.Intern("test:changes", {});
        const auto later = G().blockRegistry.Intern("test:later", {});

        TempDataDir pack;
        std::filesystem::create_directories(pack.Path() / "models");
        const std::vector<std::string> packs{pack.Path().string()};
        BlockGeometry geometry;
        geometry.AddCustom("test:stays", cube, packs, "", fetch);
        geometry.AddCustom("test:changes", cube, packs, "", fetch);
        geometry.CutCustomSheets("", fetch);
        const ModelEntry* kept = geometry.Find(stays);
        ASSERT_TRUE(kept);
        ASSERT_TRUE(geometry.Find(changes));
        EXPECT_FALSE(geometry.Find(later));

        tile = 2;
        geometry.AddCustom("test:changes", cube, packs, "", fetch);
        geometry.AddCustom("test:later", cube, packs, "", fetch);
        geometry.CutCustomSheets("", fetch);
        EXPECT_EQ(geometry.Find(stays), kept);
        ASSERT_TRUE(geometry.Find(changes));
        EXPECT_EQ(geometry.Find(changes)->quads.front().tile, 2);
        EXPECT_TRUE(geometry.Find(later)) << "a block that had no model before gets one";

        geometry.AddCustom("test:changes", R"({"components":{}})", packs, "", fetch);
        EXPECT_FALSE(geometry.Find(changes));
    }
}
