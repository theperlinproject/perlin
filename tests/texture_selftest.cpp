#include "client/systems/blocks/BlockLibrary.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/TexturePack.hpp"

#include "client/systems/bindings/Keys.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string_view>

using namespace perlin;
namespace fs = std::filesystem;

namespace perlin {
    std::string KeyName(int) {
        return {};
    }
    int KeyFromName(const std::string&) {
        return 0;
    }
    std::string MouseName(int) {
        return {};
    }
    int MouseFromName(const std::string&) {
        return 0;
    }
}

static int failures = 0;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::cout << "FAIL line " << __LINE__ << ": " #c << std::endl;                                   \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: texture_selftest <resource_pack dir | --pack-only>\n";
        return 1;
    }
    const bool packOnly = std::string_view(argv[1]) == "--pack-only";
    const fs::path tmp =
        fs::temp_directory_path() / (packOnly ? "perlin_texture_pack_test" : "perlin_texture_test");
    fs::remove_all(tmp);
    fs::create_directories(tmp / "packs/Fake 64x/textures/blocks");

    auto writePng = [](const fs::path& p, int w, int h, unsigned r, unsigned g, unsigned b) {
        std::vector<unsigned char> px((size_t)w * h * 4);
        for (size_t i = 0; i < px.size(); i += 4) {
            px[i] = (unsigned char)r;
            px[i + 1] = (unsigned char)g;
            px[i + 2] = (unsigned char)b;
            px[i + 3] = 255;
        }
        size_t len = 0;
        void* png = tdefl_write_image_to_png_file_in_memory(px.data(), w, h, 4, &len);
        FILE* f = fopen(p.string().c_str(), "wb");
        fwrite(png, 1, len, f);
        fclose(f);
        mz_free(png);
    };
    writePng(tmp / "packs/Fake 64x/textures/blocks/stone.png", 64, 64, 200, 10, 10);
    writePng(tmp / "packs/Fake 64x/textures/blocks/dirt.png", 64, 64, 10, 200, 10);

    {
        mz_zip_archive zip{};
        const std::string zipPath = (tmp / "packs/Zipped.mcpack").string();
        CHECK(mz_zip_writer_init_file(&zip, zipPath.c_str(), 0));
        for (const char* n : {"stone.png", "dirt.png"}) {
            const std::string src = (tmp / "packs/Fake 64x/textures/blocks" / n).string();
            CHECK(mz_zip_writer_add_file(&zip, (std::string("Top Folder/textures/blocks/") + n).c_str(),
                                         src.c_str(), nullptr, 0, MZ_DEFAULT_LEVEL));
        }
        mz_zip_writer_finalize_archive(&zip);
        mz_zip_writer_end(&zip);
    }
    std::string error;
    TexturePack& pack = TexturePack::Instance();
    CHECK(pack.Open((tmp / "packs").string(), "Fake 64x", error));
    CHECK(pack.Active());
    Texture probe;
    CHECK(pack.Load("textures/blocks/stone.png", probe) && probe.width == 64);
    CHECK(!pack.Load("textures/blocks/nope.png", probe));
    CHECK(pack.Open((tmp / "packs").string(), "Zipped.mcpack", error));
    CHECK(!fs::exists(tmp / "packs/.cache"));
    CHECK(pack.Load("textures/blocks/dirt.png", probe) && probe.width == 64);
    CHECK(pack.Load("Textures/Blocks/DIRT.png", probe));
    CHECK(!pack.Open((tmp / "packs").string(), "missing", error) && !error.empty());
    {
        mz_zip_archive zip{};
        const std::string zipPath = (tmp / "packs/Sounds.mcpack").string();
        constexpr uint8_t sample[] = {1, 2, 3};
        CHECK(mz_zip_writer_init_file(&zip, zipPath.c_str(), 0));
        CHECK(mz_zip_writer_add_mem(&zip, "Sounds Only/sounds/damage/hit1.ogg", sample, sizeof(sample),
                                    MZ_DEFAULT_LEVEL));
        CHECK(mz_zip_writer_finalize_archive(&zip));
        CHECK(mz_zip_writer_end(&zip));
        CHECK(pack.Open((tmp / "packs").string(), "Sounds.mcpack", error));
        std::vector<uint8_t> bytes;
        CHECK(pack.AssetRead(pack.Generation(), 0, "sounds/damage/hit1.ogg", bytes));
        CHECK((bytes == std::vector<uint8_t>{1, 2, 3}));
    }
    CHECK(pack.Open((tmp / "packs").string(), "Zipped.mcpack", error));
    if (packOnly) {
        pack.Close();
        fs::remove_all(tmp);
        std::cout << (failures ? "texture_pack_selftest FAILED" : "texture_pack_selftest passed")
                  << std::endl;
        return failures ? 1 : 0;
    }

    BlockLibrary lib;
    lib.SetTexturePack(true);
    CHECK(lib.OwnTilePx() == 64);
    CHECK(BlockLibrary::TilePx() == 16);
    const std::string vanilla = argv[1];
    for (int attempt = 0; attempt < 12 && !lib.EnsureLoaded((tmp / "perlin").string(), vanilla); attempt++) {}
    CHECK(lib.Ready());
    const int tiles = lib.TilesLoaded();
    CHECK(tiles > 100);
    CHECK(lib.AtlasPixels().size() == (size_t)tiles * 64 * 64 * 4);
    int stoneTile = 0;
    for (int t = 1; t < tiles; t++)
        if (lib.TilePathOf(t) == "textures/blocks/stone")
            stoneTile = t;
    CHECK(stoneTile > 0);
    if (stoneTile) {
        const uint8_t* p = lib.AtlasPixels().data() + (size_t)stoneTile * 64 * 64 * 4;
        CHECK(p[0] == 200 && p[1] == 10 && p[2] == 10);
        const uint8_t* last = p + ((size_t)63 * 64 + 63) * 4;
        CHECK(last[0] == 200);
    }
    struct FireLayer {
        int tile;
        int phase;
        Texture strip;
    };
    std::vector<FireLayer> fireLayers;
    for (const std::string name : {"fire", "soul_fire"}) {
        const BlockAppearance* appearance = lib.LookByName("minecraft:" + name);
        CHECK(appearance && appearance->top > 0 && appearance->bottom > 0 &&
              appearance->top != appearance->bottom);
        if (!appearance)
            continue;
        for (int layer = 0; layer < 2; ++layer) {
            FireLayer fire{layer == 0 ? appearance->top : appearance->bottom, layer == 0 ? 16 : 0, {}};
            const std::string path =
                vanilla + "/textures/blocks/" + name + "_" + std::to_string(layer) + ".png";
            const bool valid =
                LoadTexture(path, fire.strip) && fire.strip.width == 16 && fire.strip.height == 512;
            CHECK(valid);
            if (valid)
                fireLayers.push_back(std::move(fire));
        }
    }
    const auto checkFireFrames = [&](int tick) {
        for (const FireLayer& fire : fireLayers) {
            std::vector<uint8_t> pixels;
            CHECK(lib.TilePixels(fire.tile, pixels));
            if (pixels.empty())
                continue;
            const size_t frameOffset = static_cast<size_t>((tick + fire.phase) % 32) * 16 * 16 * 4;
            const auto* expected = fire.strip.pixels.data() + frameOffset;
            bool matches = true;
            for (size_t y = 0; y < 16; ++y)
                for (size_t x = 0; x < 16; ++x) {
                    const auto* pixel = pixels.data() + (y * 4 * 64 + x * 4) * 4;
                    const auto* source = expected + (y * 16 + x) * 4;
                    matches &= std::equal(source, source + 4, pixel);
                }
            CHECK(matches);
        }
    };
    checkFireFrames(0);
    for (int tick : {1, 15, 16, 31, 32}) {
        int animated = 0;
        lib.PollAnimation(tick, [&](int, const uint8_t*) {
            animated++;
        });
        CHECK(animated >= 4);
        checkFireFrames(tick);
    }
    BlockLibrary::SetLiveTilePx(lib.OwnTilePx());
    CHECK(BlockLibrary::TilePx() == 64);
    float u0, v0, u1, v1;
    BlockLibrary::TileUV(1, u0, v0, u1, v1);
    CHECK(u1 > u0 && v1 > v0);
    CHECK(std::abs((u1 - u0) - (1.0f / 128 - 1.0f / (128 * 64))) < 1e-6f);

    pack.Close();
    fs::remove_all(tmp);
    std::cout << (failures ? "texture_selftest FAILED" : "texture_selftest passed") << std::endl;
    return failures ? 1 : 0;
}
