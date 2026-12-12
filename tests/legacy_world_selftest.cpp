#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/storage/LegacyWorld.hpp"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
int main() {
    namespace fs = std::filesystem;
    using perlin::screen::IsLegacyExternalWorld;
    const auto root =
        fs::temp_directory_path() /
        ("perlin-world-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(root);
    std::ofstream(root / "level.dat", std::ios::binary) << "preserve me";
    assert(!IsLegacyExternalWorld(root));
    for (auto marker : {"BDS\n", "BDS\r\n", "BDS"}) {
        std::ofstream(root / ".perlin-software", std::ios::binary) << marker;
        assert(IsLegacyExternalWorld(root));
    }
    for (auto marker : {"", "Perlite\n", "BDSunknown\n"}) {
        std::ofstream(root / ".perlin-software", std::ios::binary) << marker;
        assert(!IsLegacyExternalWorld(root));
    }
    std::ifstream in(root / "level.dat", std::ios::binary);
    std::string data;
    std::getline(in, data);
    in.close();
    assert(data == "preserve me");
    fs::remove_all(root);
    std::cout << "legacy world marker and preservation tests passed\n";
}
