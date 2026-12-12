#include <filesystem>
#include <iostream>
#include <string_view>

#include <miniz.h>

#include "client/systems/resources/ClientAssets.hpp"
#include "client/systems/resources/TextureLoader.hpp"

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cout << "usage: clientassets_selftest <jar> <data dir>" << std::endl;
        return 2;
    }
    if (std::string_view(argv[1]) == "--check-ready")
        return perlin::clientassets::Ready(argv[2]) ? 0 : 1;
    const bool ok = perlin::clientassets::BuildFromJar(argv[1], argv[2]);
    const bool ready = perlin::clientassets::Ready(argv[2]);
    std::cout << "build=" << ok << " ready=" << ready << std::endl;
    if (!ok || !ready)
        return 1;

    mz_zip_archive jar{};
    if (!mz_zip_reader_init_file(&jar, argv[1], 0))
        return 1;
    struct Asset {
        const char* source;
        const char* cached;
    };
    const Asset assets[] = {
        {"assets/minecraft/textures/item/spyglass_model.png", "spyglass_model.png"},
        {"assets/minecraft/textures/environment/rain.png", "weather_rain.png"},
        {"assets/minecraft/textures/environment/snow.png", "weather_snow.png"},
    };
    bool match = true;
    for (const auto& asset : assets) {
        size_t size = 0;
        void* bytes = mz_zip_reader_extract_file_to_heap(&jar, asset.source, &size, 0);
        perlin::Texture expected;
        const bool decoded =
            bytes && perlin::LoadTextureMemory(static_cast<const unsigned char*>(bytes), size, expected);
        mz_free(bytes);
        const auto path = std::filesystem::path(perlin::clientassets::Directory(argv[2])) / asset.cached;
        perlin::Texture actual;
        if (!decoded || !perlin::LoadTexture(path.string(), actual) || actual.width != expected.width ||
            actual.height != expected.height || actual.pixels != expected.pixels) {
            std::cerr << asset.cached << " differs from its original Java texture\n";
            match = false;
        }
    }
    mz_zip_reader_end(&jar);
    if (!match)
        return 1;
    return 0;
}
