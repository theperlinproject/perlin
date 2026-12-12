#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "util/FileIo.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <miniz.h>
#include <vector>

using namespace perlin;
namespace fs = std::filesystem;

namespace {
    int failures = 0;

    void Check(bool ok, const char* message) {
        if (!ok) {
            std::cerr << message << '\n';
            ++failures;
        }
    }

    struct Fixture {
        fs::path root =
            fs::temp_directory_path() /
            ("perlin-grass-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::path rp = root / "resource_pack";
        ~Fixture() {
            std::error_code error;
            fs::remove_all(root, error);
        }

        static void Write(const fs::path& path, std::string_view content) {
            Check(file::Write(path, content), "could not write fixture");
        }

        template <typename Pixel> void Texture(const char* path, int size, Pixel pixel) {
            TextureAt(rp / path, size, pixel);
        }

        template <typename Pixel> static void TextureAt(const fs::path& path, int size, Pixel pixel) {
            std::vector<uint8_t> rgba;
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x) {
                    const uint32_t color = pixel(x, y);
                    for (int shift : {16, 8, 0, 24})
                        rgba.push_back(static_cast<uint8_t>(color >> shift));
                }
            size_t bytes = 0;
            void* png = tdefl_write_image_to_png_file_in_memory(rgba.data(), size, size, 4, &bytes);
            Check(png != nullptr, "could not encode fixture image");
            if (png)
                Write(path, {static_cast<const char*>(png), bytes});
            mz_free(png);
        }

        void Assets() {
            // Bedrock 26.60 samples grass.png at (50,173) for plains and (76,112) for forest.
            Texture("textures/colormap/grass.png", 256, [](int x, int y) -> uint32_t {
                if (x == 50 && y == 173)
                    return 0xff92bc58;
                if (x == 76 && y == 112)
                    return 0xff79bf5a;
                return 0xffffffff;
            });
            Texture("textures/colormap/foliage.png", 16, [](int, int) {
                return 0xff32af58;
            });
            // The Bedrock swamp palette changes color at column 129 of the last row.
            Texture("textures/colormap/swamp_grass.png", 256, [](int x, int y) -> uint32_t {
                if (y != 255)
                    return 0xff4c763c;
                return x < 129 ? 0xff4c763c : 0xff6a7039;
            });
            const auto metadata = root / "metadata/vanilladata_modules";
            Write(metadata / "mojang-biomes.json", R"({"data_items":[
                {"id":1,"name":"fixture:plains"},
                {"id":6,"name":"fixture:swampland"},
                {"id":12,"name":"fixture:ice_plains"},
                {"id":29,"name":"fixture:roofed_forest"},
                {"id":192,"name":"fixture:cherry_grove"}]})");
            Write(root / "behavior_pack/biomes/plains.biome.json", R"({"minecraft:biome":{
                "description":{"identifier":"fixture:plains"},
                "components":{"minecraft:climate":{"temperature":0.8,"downfall":0.4}}}})");
            Write(root / "behavior_pack/biomes/roofed_forest.biome.json", R"({"minecraft:biome":{
                "description":{"identifier":"fixture:roofed_forest"},
                "components":{"minecraft:climate":{"temperature":0.7,"downfall":0.8}}}})");
            Write(root / "behavior_pack/biomes/ice_plains.biome.json", R"({"minecraft:biome":{
                "description":{"identifier":"fixture:ice_plains"},
                "components":{"minecraft:climate":{"temperature":0.0,"downfall":0.5}}}})");
            Write(rp / "biomes/roofed_forest.client_biome.json", R"({"minecraft:client_biome":{
                "description":{"identifier":"fixture:roofed_forest"},
                "components":{"minecraft:grass_appearance":{"grass_is_shaded":true}}}})");
            Write(rp / "biomes/swampland.client_biome.json", R"({"minecraft:client_biome":{
                "description":{"identifier":"fixture:swampland"},
                "components":{"minecraft:grass_appearance":{"color":{"color_map":"swamp_grass"}}}}})");
            Write(rp / "biomes/cherry_grove.client_biome.json", R"({"minecraft:client_biome":{
                "description":{"identifier":"fixture:cherry_grove"},
                "components":{"minecraft:grass_appearance":{"color":"#b6db61"}}}})");
            Write(metadata / "mojang-blocks.json", R"({
                "block_properties":[{"name":"upper_block_bit","type":"bool","values":[
                    {"value":false},{"value":true}]}],
                "data_items":[
                    {"name":"minecraft:grass_block","serialization_id":"tile.grass"},
                    {"name":"minecraft:short_grass","serialization_id":"tile.short_grass"},
                    {"name":"minecraft:bush","serialization_id":"tile.bush"},
                    {"name":"minecraft:tall_grass","serialization_id":"tile.tall_grass",
                     "properties":[{"name":"upper_block_bit"}]}]})");
            Write(rp / "blocks.json", R"({
                "grass":{"textures":{"up":"grass_top","down":"dirt","side":"grass_side"}},
                "short_grass":{"textures":"short_grass"},
                "bush":{"textures":"bush"},
                "tall_grass":{"textures":{"up":"tall_grass_top","down":"tall_grass_bottom","side":"sunflower_additional"}}})");
            Write(rp / "textures/terrain_texture.json", R"({"texture_data":{
                "grass_side":{"textures":{"path":"textures/blocks/grass_side","overlay_color":"#df6827"}},
                "short_grass":{"textures":"textures/blocks/tallgrass"},
                "bush":{"textures":"textures/blocks/bush"},
                "tall_grass_top":{"textures":"textures/blocks/double_plant_grass_top"},
                "tall_grass_bottom":{"textures":"textures/blocks/double_plant_grass_bottom"}}})");
            Texture("textures/blocks/grass_top.png", 16, [](int, int) {
                return 0xffcdcdcd;
            });
            Texture("textures/blocks/dirt.png", 16, [](int, int) {
                return 0xff835d3c;
            });
            Texture("textures/blocks/grass_side.png", 16, [](int, int y) {
                return y < 5 ? 0xffcdcdcd : 0x00835d3cu;
            });
            Texture("textures/blocks/bush.png", 16, [](int x, int) {
                return x < 6 ? 0xff939393u : 0u;
            });
            Texture("textures/blocks/tallgrass.png", 16, [](int x, int) {
                return x < 6 ? 0xff939393u : 0u;
            });
            Texture("textures/blocks/double_plant_grass_top.png", 16, [](int x, int) {
                return x < 6 ? 0xff9a9a9au : 0u;
            });
            Texture("textures/blocks/double_plant_grass_bottom.png", 16, [](int x, int) {
                return x < 6 ? 0xff747474u : 0u;
            });
        }
    };

    uint32_t Packed(uint32_t color, float shade = 1.0f) {
        const auto rgb = TintRgb(color);
        return PackColor(rgb[0] * shade, rgb[1] * shade, rgb[2] * shade);
    }

    bool CheckQuads(const Tessellator& mesh, int x, int y, int z, int tile, uint32_t color, int expected) {
        int found = 0;
        for (size_t i = 0; i < mesh.Quads().size(); i++) {
            const QuadInfo& quad = mesh.Quads()[i];
            const Vertex* vertices = mesh.Vertices().data() + i * 4;
            if (quad.bx != x || quad.by != y || quad.bz != z ||
                (tile >= 0 && (vertices[0].light >> 16) != tile))
                continue;
            const float shade = static_cast<float>(vertices[0].normal >> 24) / 255.0f;
            ++found;
            const auto packed = Packed(color, shade);
            if (!std::all_of(vertices, vertices + 4, [&](const Vertex& v) {
                    return v.rgba == packed;
                })) {
                std::cerr << "grass quad at " << x << ',' << y << ',' << z << " got 0x" << std::hex
                          << vertices[0].rgba << " expected 0x" << packed << std::dec << '\n';
                return false;
            }
        }
        // The hand-built cross and bundled double-sided models use two and four quads respectively.
        const bool ok = found == expected || (expected == 2 && found == 4);
        if (!ok)
            std::cerr << "found " << found << " grass quads at " << x << ',' << y << ',' << z << '\n';
        return ok;
    }
}

int main() {
    Fixture fixture;
    fixture.Assets();
    const auto rp = fixture.rp.string();
    BiomeTints tints;
    Check(tints.EnsureLoaded(rp), "grass biome assets did not load");
    Check(tints.Grass("minecraft:plains") == TintRgb(0x91bd59), "wrong Java plains grass");
    Check(tints.Grass("minecraft:roofed_forest") == TintRgb(0x507a32), "wrong Java dark forest grass");
    Check(tints.Grass("minecraft:pale_garden") == TintRgb(0x778272), "wrong Java pale garden grass");
    Check(tints.Grass("minecraft:ice_plains") == TintRgb(0x80b497), "wrong Java snowy grass");
    Check(tints.Grass("minecraft:swampland", 0, 0) == TintRgb(0x6a7039), "wrong Java swamp grass");
    Check(tints.Grass("fixture:plains") == TintRgb(0x92bc58), "wrong plains climate sample");
    Check(tints.Grass("fixture:roofed_forest") == TintRgb(0x507932), "wrong dark forest shading");
    Check(tints.Grass("fixture:cherry_grove") == TintRgb(0xb6db61), "wrong explicit grass color");
    Check(tints.Grass("fixture:ice_plains") == TintRgb(0xffffff), "white map sample was replaced");
    Check(tints.Grass("fixture:swampland", 0, 0) == TintRgb(0x6a7039), "wrong swamp color at origin");
    Check(tints.Grass("fixture:swampland", -10, -10) == TintRgb(0x4c763c),
          "wrong swamp color at negative coordinates");

    BlockLibrary blocks;
    if (!blocks.EnsureLoaded((fixture.root / "perlin").string(), rp)) {
        Check(false, "grass block appearances did not load");
        return 1;
    }
    auto& palette = BlockPalette::Instance();
    const auto id = [&](const char* name) {
        return palette.Intern(BlockPalette::HashState(name, {}));
    };
    const auto grass = id("minecraft:grass_block"), shortGrass = id("minecraft:short_grass");
    const auto tallId = [&](int upper) {
        return palette.Intern(BlockPalette::HashState(
            "minecraft:tall_grass", {{"upper_block_bit", {BlockPalette::StateValue::Bool, upper, {}}}}));
    };
    const auto tallLower = tallId(0), tallUpper = tallId(1);

    Level level;
    level.EnsureChunk(0, 0);
    level.SetBlock(4, 0, 4, grass);
    level.SetBlock(8, 0, 8, shortGrass);
    level.SetBlock(12, 0, 12, tallLower);
    level.SetBlock(12, 1, 12, tallUpper);
    Tessellator::SetCaptureQuadInfo(true);
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, &blocks, &tints);
    mesh.End();
    const auto& ground = blocks.Look(grass);
    const auto& tall = blocks.Look(tallLower);
    Check(CheckQuads(mesh, 4, 0, 4, ground.top, 0x92bc58, 1), "wrong tint on grass block top");
    Check(CheckQuads(mesh, 4, 0, 4, ground.overlayTile, 0x92bc58, 4), "wrong tint on grass side overlay");
    Check(CheckQuads(mesh, 4, 0, 4, ground.side, 0xffffff, 4), "grass side dirt took the biome tint");
    Check(CheckQuads(mesh, 4, 0, 4, ground.bottom, 0xffffff, 1), "grass block bottom took the biome tint");
    Check(CheckQuads(mesh, 8, 0, 8, blocks.Look(shortGrass).side, 0x92bc58, 2), "wrong short grass tint");
    Check(tall.side == tall.bottom && tall.bottom > 0 &&
              CheckQuads(mesh, 12, 0, 12, tall.bottom, 0x92bc58, 2),
          "wrong tall grass lower half");
    Check(tall.top > 0 && CheckQuads(mesh, 12, 1, 12, tall.top, 0x92bc58, 2), "wrong tall grass upper half");

    Level swamp;
    std::array<uint8_t, 4096> biomes;
    biomes.fill(6);
    for (int cx : {-1, 0, 1})
        for (int cz : {-1, 0, 1}) {
            swamp.EnsureChunk(cx, cz);
            for (int sy : {-1, 0, 1})
                swamp.SetBiomeSubChunk(cx, cz, sy, biomes.data());
        }
    swamp.SetBlock(0, 0, 0, shortGrass);
    swamp.SetBlock(12, 0, 12, shortGrass);
    mesh.Begin();
    BuildChunkMesh(swamp, {0, 0}, mesh, &blocks, &tints);
    mesh.End();
    Check(CheckQuads(mesh, 0, 0, 0, blocks.Look(shortGrass).side, 0x6a7039, 2),
          "wrong light swamp grass mesh");
    Check(CheckQuads(mesh, 12, 0, 12, blocks.Look(shortGrass).side, 0x4c763c, 2),
          "wrong dark swamp grass mesh");

    Level border;
    border.EnsureChunk(-1, 0);
    border.SetBlock(-5, 4, 8, shortGrass);
    border.SetBlock(-1, 4, 8, shortGrass);
    border.SetBlock(-4, 4, 4, grass);
    border.SetBlock(-4, 4, 12, tallLower);
    border.SetBlock(-4, 5, 12, tallUpper);
    biomes.fill(192);
    for (int cz : {-1, 0, 1}) {
        border.EnsureChunk(0, cz);
        for (int sy : {-1, 0, 1})
            border.SetBiomeSubChunk(0, cz, sy, biomes.data());
    }
    mesh.Begin();
    BuildChunkMesh(border, {-1, 0}, mesh, &blocks, &tints);
    mesh.End();
    Check(CheckQuads(mesh, -5, 4, 8, blocks.Look(shortGrass).side, 0x9bc45a, 2),
          "grass tint omitted the four-block grid sample at the chunk boundary");
    Check(CheckQuads(mesh, -1, 4, 8, blocks.Look(shortGrass).side, 0xa7ce5d, 2),
          "grass tint used the wrong weights across the chunk boundary");
    Check(CheckQuads(mesh, -4, 4, 4, ground.top, 0x9ec65b, 1),
          "grass block top skipped the three-dimensional blend");
    Check(CheckQuads(mesh, -4, 4, 12, tall.bottom, 0x9ec65b, 2) &&
              CheckQuads(mesh, -4, 5, 12, tall.top, 0x9dc65b, 2),
          "tall grass halves used the wrong height for the blend");

    Level snap;
    snap.EnsureChunk(0, 0);
    snap.SetBlock(5, 4, 8, shortGrass);
    biomes.fill(1);
    std::fill_n(biomes.begin(), 4 * 256, 192);
    for (int cz : {0, 1}) {
        snap.EnsureChunk(0, cz);
        for (int sy : {-1, 0, 1})
            snap.SetBiomeSubChunk(0, cz, sy, biomes.data());
    }
    mesh.Begin();
    BuildChunkMesh(snap, {0, 0}, mesh, &blocks, &tints);
    mesh.End();
    Check(CheckQuads(mesh, 5, 4, 8, blocks.Look(shortGrass).side, 0x9bc45a, 2),
          "grass blend floored the negative offset from the subchunk center");

    Level dominant;
    dominant.EnsureChunk(0, 0);
    dominant.SetBlock(8, 0, 8, shortGrass);
    std::array<uint8_t, 4096> lower;
    lower.fill(1);
    biomes.fill(1);
    // At the grid point, cherry replaces ice plains in the frequency heap.
    const std::array<uint8_t, 27> ids{1,  1,  1,  1,  12, 12, 12,  12,  6,   6,   6,   6,   6,  29,
                                      29, 29, 29, 29, 29, 29, 192, 192, 192, 192, 192, 192, 192};
    size_t i = 0;
    for (int z : {4, 8, 12})
        for (int y : {-4, 0, 4})
            for (int x : {4, 8, 12})
                (y < 0 ? lower : biomes)[x * 256 + z * 16 + (y & 15)] = ids[i++];
    dominant.SetBiomeSubChunk(0, 0, -1, lower.data());
    dominant.SetBiomeSubChunk(0, 0, 0, biomes.data());
    mesh.Begin();
    BuildChunkMesh(dominant, {0, 0}, mesh, &blocks, &tints);
    mesh.End();
    Check(CheckQuads(mesh, 8, 0, 8, blocks.Look(shortGrass).side, 0x6d893e, 2),
          "grass blend used the wrong four dominant biome frequencies");

    Level vertical;
    for (int cx : {0, 1})
        for (int cz : {0, 1})
            vertical.EnsureChunk(cx, cz);
    vertical.SetBlock(8, -12, 8, shortGrass);
    vertical.SetBlock(8, 15, 8, shortGrass);
    MeshReuse reuse;
    auto oldMesh = std::make_shared<Tessellator>();
    oldMesh->Begin();
    BuildChunkMesh(vertical, {0, 0}, *oldMesh, &blocks, &tints, &reuse);
    oldMesh->End();
    Check(CheckQuads(*oldMesh, 8, 15, 8, blocks.Look(shortGrass).side, 0x92bc58, 2),
          "wrong grass tint before a vertical biome update");
    reuse.mesh = oldMesh;
    biomes.fill(1);
    for (int x = 0; x < 16; ++x)
        for (int z = 0; z < 16; ++z)
            for (int y = 4; y < 8; ++y)
                biomes[x * 256 + z * 16 + y] = 192;
    for (int cx : {0, 1})
        for (int cz : {0, 1})
            vertical.SetBiomeSubChunk(cx, cz, 1, biomes.data());
    mesh.Begin();
    BuildChunkMesh(vertical, {0, 0}, mesh, &blocks, &tints, &reuse);
    mesh.End();
    Check(reuse.rebuilt == 1 && reuse.copied == 1 &&
              CheckQuads(mesh, 8, 15, 8, blocks.Look(shortGrass).side, 0x9bc45a, 2),
          "grass reused a stale mesh after a biome update above the subchunk");
    Check(CheckQuads(mesh, 8, -12, 8, blocks.Look(shortGrass).side, 0x92bc58, 2),
          "vertical biome update changed grass in an unaffected subchunk");

    BiomeTints serverTints;
    Check(serverTints.EnsureLoaded(rp, true) && !serverTints.UsesVanillaGrassBlend(),
          "server-pack biomes selected the stock grass blend");

    Fixture::Write(fixture.root / "packs/Override/biomes/swampland.client_biome.json", R"({
        "minecraft:client_biome":{"description":{"identifier":"fixture:swampland"},
        "components":{"minecraft:grass_appearance":{"color":{"color_map":"grass"}}}}})");
    std::string error;
    Check(TexturePack::Instance().Open((fixture.root / "packs").string(), "Override", error),
          "grass override pack did not load");
    BiomeTints overrideTints;
    Check(overrideTints.EnsureLoaded(rp), "grass override biome did not load");
    Check(overrideTints.Grass("fixture:swampland", 0, 0) == TintRgb(0x92bc58) &&
              !overrideTints.GrassVariesWithPosition("fixture:swampland"),
          "the regular grass map did not replace the swamp map");
    Level packBorder;
    packBorder.EnsureChunk(0, 0);
    packBorder.SetBlock(15, 0, 8, shortGrass);
    packBorder.EnsureChunk(1, 0);
    biomes.fill(1);
    for (int z = 0; z < 16; ++z)
        biomes[256 + z * 16] = 192;
    packBorder.SetBiomeSubChunk(1, 0, 0, biomes.data());
    mesh.Begin();
    BuildChunkMesh(packBorder, {0, 0}, mesh, &blocks, &overrideTints);
    mesh.End();
    Check(CheckQuads(mesh, 15, 0, 8, blocks.Look(shortGrass).side, 0x99c25a, 2),
          "custom pack grass lost the second biome column across the chunk edge");

    // Java packs use independent side and tint-mask images. Exercise the full
    // pack resolver, atlas build and shared mesher, not just the path aliases.
    const auto packs = fixture.root / "packs";
    const auto legacy = packs / "LegacyGrass/assets/minecraft/textures/blocks";
    const auto modern = packs / "ModernGrass/assets/minecraft/textures/block";
    const auto baseOnly = packs / "BaseGrass/assets/minecraft/textures/block";
    const auto overlayOnly = packs / "OverlayGrass/assets/minecraft/textures/block";
    const auto native = packs / "NativeGrass/textures/blocks";
    const auto basePixel = [](int, int y) {
        return y < 3 ? 0xff358c24u : 0xff9b6532u;
    };
    Fixture::TextureAt(legacy / "grass_side.png", 16, basePixel);
    Fixture::TextureAt(legacy / "grass_side_overlay.png", 16, [](int, int y) {
        return y < 3 ? 0xffb0b0b0u : 0u;
    });
    Fixture::TextureAt(modern / "grass_block_side.png", 16, basePixel);
    Fixture::TextureAt(modern / "grass_block_side_overlay.png", 32, [](int x, int y) {
        return y < 8 && x < 16 ? 0xff808080u : 0u;
    });
    Fixture::TextureAt(baseOnly / "grass_block_side.png", 16, basePixel);
    Fixture::TextureAt(overlayOnly / "grass_block_side_overlay.png", 16, [](int, int) {
        return 0u;
    });
    Fixture::TextureAt(native / "grass_side.png", 16, [](int, int y) {
        return y < 4 ? 0xff777777u : 0x00835d3cu;
    });

    auto checkPack = [&](const std::vector<std::string>& names, int expectedPx, uint32_t expectedBase,
                         uint32_t expectedOverlay, bool transparentMask, bool checkBetterGrass) {
        Check(TexturePack::Instance().OpenStack(packs.string(), names, error),
              "Java grass pack did not open");
        BlockLibrary packed;
        packed.SetTexturePack(true);
        Check(packed.OwnTilePx() == expectedPx, "grass overlay resolution not included in atlas size");
        if (!packed.EnsureLoaded((fixture.root / "perlin").string(), rp)) {
            Check(false, "packed grass block appearances did not load");
            return;
        }
        const auto& look = packed.Look(grass);
        std::vector<uint8_t> base, overlay;
        Check(look.overlayTile > 0 && look.overlayFrac > 0 && !look.tintSide,
              "Java grass side lost its independent untinted base or tint layer");
        Check(packed.TilePixels(look.side, base) && packed.TilePixels(look.overlayTile, overlay),
              "packed grass tiles missing");
        if (base.size() < 4 || overlay.size() < 4)
            return;
        const auto pixel = [](const std::vector<uint8_t>& rgba, size_t i) {
            return (uint32_t(rgba[i + 3]) << 24) | (uint32_t(rgba[i]) << 16) | (uint32_t(rgba[i + 1]) << 8) |
                   uint32_t(rgba[i + 2]);
        };
        Check(pixel(base, base.size() - 4) == expectedBase, "pack changed the untinted side dirt");
        Check(pixel(overlay, 0) == expectedOverlay, "wrong grass overlay selected from pack stack");
        Check(overlay.back() == 0, "grass overlay alpha was lost");
        Check(!packed.AlphaOf(look.side).holes, "grass base became transparent");
        if (transparentMask) {
            bool allClear = true;
            for (size_t i = 3; i < overlay.size(); i += 4)
                allClear &= overlay[i] == 0;
            Check(allClear, "transparent Java overlay incorrectly inherited another mask");
        }
        Level single;
        single.EnsureChunk(0, 0);
        single.SetBlock(4, 0, 4, grass);
        mesh.Begin();
        BuildChunkMesh(single, {0, 0}, mesh, &packed, &tints);
        mesh.End();
        Check(CheckQuads(mesh, 4, 0, 4, look.side, 0xffffff, 4), "packed side base got a biome tint");
        Check(CheckQuads(mesh, 4, 0, 4, look.overlayTile, 0x92bc58, 4),
              "packed grass overlay lost its biome tint");
        if (checkBetterGrass) {
            packed.SetBetterGrass(1);
            mesh.Begin();
            BuildChunkMesh(single, {0, 0}, mesh, &packed, &tints);
            mesh.End();
            Check(CheckQuads(mesh, 4, 0, 4, look.top, 0x92bc58, 5), "Better Grass failed with Java textures");
            Check(CheckQuads(mesh, 4, 0, 4, look.overlayTile, 0x92bc58, 0),
                  "Better Grass left side overlays");
        }
    };
    checkPack({"LegacyGrass"}, 16, 0xff9b6532, 0xffb0b0b0, false, true);
    checkPack({"ModernGrass"}, 32, 0xff9b6532, 0xff808080, false, true);
    checkPack({"BaseGrass"}, 16, 0xff9b6532, 0xffcdcdcd, false, true);
    checkPack({"BaseGrass", "LegacyGrass"}, 16, 0xff9b6532, 0xffb0b0b0, false, false);
    checkPack({"OverlayGrass", "LegacyGrass"}, 16, 0xff9b6532, 0, true, true);
    checkPack({"OverlayGrass"}, 16, 0xff835d3c, 0, true, false);
    checkPack({"NativeGrass", "LegacyGrass"}, 16, 0xff835d3c, 0xff777777, false, false);

    // Test the actual vanilla registry, rather than the synthetic Bedrock
    // blend fixture above. A bush and short grass share the Java biome tint.
    TexturePack::Instance().Close();
    Fixture::Write(fixture.root / "metadata/vanilladata_modules/mojang-biomes.json", R"({"data_items":[
        {"id":1,"name":"minecraft:plains"}, {"id":192,"name":"minecraft:cherry_grove"}]})");
    BiomeTints javaTints;
    Check(javaTints.EnsureLoaded(rp) && !javaTints.UsesVanillaGrassBlend(),
          "Java biome blending not selected");
    Level javaLevel;
    javaLevel.EnsureChunk(0, 0);
    javaLevel.SetBlock(4, 0, 4, shortGrass);
    javaLevel.SetBlock(8, 0, 8, id("minecraft:bush"));
    biomes.fill(192);
    javaLevel.SetBiomeSubChunk(0, 0, 0, biomes.data());
    mesh.Begin();
    BuildChunkMesh(javaLevel, {0, 0}, mesh, &blocks, &javaTints);
    mesh.End();
    Check(CheckQuads(mesh, 4, 0, 4, -1, 0xb6db61, 2), "short grass lacks Java cherry tint");
    Check(CheckQuads(mesh, 8, 0, 8, -1, 0xb6db61, 2), "bush lacks Java cherry tint");

    return failures ? 1 : 0;
}
