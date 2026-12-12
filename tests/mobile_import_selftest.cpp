#include "client/platform/sdl/MobileImport.hpp"
#include "util/FileIo.hpp"
#include "util/Paths.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

int main() {
    namespace fs = std::filesystem;
    using perlin::platform::StageMobileImport;
    const auto root = fs::temp_directory_path() /
                      ("perlin-mobile-import-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root))
        return 1;
    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            ++failures;
        }
    };
    const auto source = (root / "opaque").string();
    for (size_t size : {65535, 65536, 65537, 131072}) {
        std::string pack(size, 'z');
        pack.replace(0, 4, "PK\003\004");
        check(perlin::file::Write(source, pack), "fixture write");
        const auto imported = StageMobileImport(root, source.c_str(), "pack", {});
        check(imported.extension() == ".zip" && perlin::file::Read(imported) == pack,
              "streamed pack differs");
    }
    check(StageMobileImport(root, source.c_str(), "pack", ".MCPACK").extension() == ".mcpack",
          "provider pack name");
    check(StageMobileImport(root, source.c_str(), "replay_media", ".MOV").extension() == ".mov",
          "provider video name");
    check(StageMobileImport(root, source.c_str(), "replay_media", "../a").empty(), "invalid media extension");
    check(StageMobileImport(source, source.c_str(), "pack", ".zip").empty(), "failed destination accepted");
    check(perlin::file::Write(source, ""), "empty fixture write");
    check(StageMobileImport(root, source.c_str(), "pack", ".zip").empty(), "empty import accepted");
    const auto skin = root / "skins/test.png";
    check(perlin::file::Write(skin, "skin"), "skin fixture write");
    const std::string old = "/var/mobile/Containers/Data/Application/previous/Documents/";
    for (const std::string prefix : {"", "/private"})
        check(perlin::paths::RelocateIosDataPath(prefix + old + "skins/test.png", root.string()) ==
                  skin.generic_string(),
              "iOS container relocation");
    for (const auto& path : {old + "skins/missing.png", old + "skins/../skins/test.png",
                             std::string("/other/Documents/skins/test.png")})
        check(perlin::paths::RelocateIosDataPath(path, root.string()) == path, "unrelated path changed");
    fs::remove_all(root);
    return failures ? 1 : 0;
}
