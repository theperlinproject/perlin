#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <miniz.h>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using namespace perlin;

namespace {
    bool Write(const fs::path& path, std::string_view contents) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        return out.good();
    }

    struct Fixture {
        fs::path root = fs::temp_directory_path() /
                        ("perlin-ground-fire-" +
                         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::path pack = root / "resource_pack";

        ~Fixture() {
            std::error_code error;
            fs::remove_all(root, error);
        }

        bool Prepare() const {
            if (!Write(root / "metadata/vanilladata_modules/mojang-blocks.json", R"({
                    "block_properties":[
                        {"name":"age","type":"int","values":[{"value":0}]},
                        {"name":"minecraft:connection_north","type":"bool","values":[{"value":true}]}],
                    "data_items":[
                    {"name":"minecraft:netherrack"},{"name":"minecraft:soul_sand"},{"name":"minecraft:soul_soil"},
                    {"name":"minecraft:fire","properties":[{"name":"age"},{"name":"minecraft:connection_north"}]},
                    {"name":"minecraft:soul_fire","properties":[{"name":"age"}]}]})") ||
                !Write(pack / "blocks.json", R"({
                    "netherrack":{"textures":"ground"},
                    "soul_sand":{"textures":"ground"},
                    "soul_soil":{"textures":"ground"},
                    "fire":{"textures":{"up":"fire_0","side":"fire_0","down":"fire_1"}},
                    "soul_fire":{"textures":{"up":"soul_fire_0","side":"soul_fire_0","down":"soul_fire_1"}}})") ||
                !Write(pack / "textures/terrain_texture.json", R"({"texture_data":{
                    "ground":{"textures":"textures/blocks/ground"},
                    "fire_0":{"textures":"textures/blocks/fire_0"},
                    "fire_1":{"textures":"textures/blocks/fire_1"},
                    "soul_fire_0":{"textures":"textures/blocks/soul_fire_0"},
                    "soul_fire_1":{"textures":"textures/blocks/soul_fire_1"}}})"))
                return false;
            std::array<unsigned char, 16 * 16 * 4> pixels;
            pixels.fill(255);
            unsigned char red = 0;
            for (const char* name : {"ground", "fire_0", "fire_1", "soul_fire_0", "soul_fire_1"}) {
                pixels[0] = red++;
                size_t size = 0;
                void* png = tdefl_write_image_to_png_file_in_memory(pixels.data(), 16, 16, 4, &size);
                if (!png)
                    return false;
                const bool ok = Write(pack / "textures/blocks" / (std::string(name) + ".png"),
                                      {static_cast<const char*>(png), size});
                mz_free(png);
                if (!ok)
                    return false;
            }
            return true;
        }
    };

    uint16_t BlockId(const char* name) {
        return BlockPalette::Instance().Intern(BlockPalette::HashState(name, {}));
    }

    bool CheckFire(const Tessellator& mesh, const BlockLibrary& blocks, uint16_t fire, int x, int y, int z) {
        const auto& appearance = blocks.Look(fire);
        if (appearance.top <= 0 || appearance.bottom <= 0 || appearance.top == appearance.bottom)
            return false;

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
                return false;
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
                    return false;
            }
        }
        return found == expected.size();
    }
}

int main() {
    const Fixture fixture;
    BlockLibrary blocks;
    if (!fixture.Prepare() ||
        !blocks.EnsureLoaded((fixture.root / "perlin").string(), fixture.pack.string())) {
        std::cerr << "Could not load the fire mesh fixture\n";
        return 1;
    }

    const BlockPalette::StateValue age{BlockPalette::StateValue::Int, 0, {}};
    const BlockPalette::StateValue north{BlockPalette::StateValue::Bool, 1, {}};
    auto& palette = BlockPalette::Instance();
    const uint16_t fire = palette.Intern(
        BlockPalette::HashState("minecraft:fire", {{"age", age}, {"minecraft:connection_north", north}}));
    const uint16_t soulFire = palette.Intern(BlockPalette::HashState("minecraft:soul_fire", {{"age", age}}));
    Level level;
    level.EnsureChunk(-1, 0);
    level.SetBlock(-12, 0, 3, BlockId("minecraft:netherrack"));
    level.SetBlock(-12, 1, 3, fire);
    level.SetBlock(-8, 0, 8, BlockId("minecraft:soul_soil"));
    level.SetBlock(-8, 1, 8, soulFire);
    level.SetBlock(-4, 0, 13, BlockId("minecraft:soul_sand"));
    level.SetBlock(-4, 1, 13, soulFire);

    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {-1, 0}, mesh, &blocks, nullptr);
    mesh.End();
    if (!CheckFire(mesh, blocks, fire, -12, 1, 3)) {
        std::cerr << "Ground fire did not match the Bedrock strips\n";
        return 1;
    }
    if (!CheckFire(mesh, blocks, soulFire, -8, 1, 8) || !CheckFire(mesh, blocks, soulFire, -4, 1, 13)) {
        std::cerr << "Ground soul fire did not match the Bedrock strips\n";
        return 1;
    }
}
