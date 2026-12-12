#include "client/systems/resources/ProgrammerArt.hpp"
#include "util/FileIo.hpp"
#include <cstdlib>
#include <iostream>

using namespace perlin;
static void Check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
int main(int argc, char** argv) {
    if (argc != 3)
        return 2;
    std::string bytes;
    Check(file::Read(argv[1], bytes), "fixture archive");
    const std::string dataDir = argv[2];
    const std::string hash = file::Read(std::string(argv[1]) + ".sha1");
    json::Value root;
    std::string error;
    const auto index = "{\"objects\":{\"minecraft/resourcepacks/programmer_art.zip\":{\"hash\":\"" + hash +
                       "\",\"size\":" + std::to_string(bytes.size()) + "}}}";
    Check(json::Value::Parse(index, root, error), "asset index JSON");
    auto asset = programmerart::Find(root);
    Check(asset &&
              asset->Url() == "https://resources.download.minecraft.net/" + hash.substr(0, 2) + "/" + hash,
          "official content address");
    Check(!programmerart::Available(dataDir), "fresh install");
    std::filesystem::create_directories(programmerart::Path(dataDir).parent_path());
    Check(file::Write(programmerart::Path(dataDir), std::string(40, 'x')), "simulate corrupt cached file");
    Check(!programmerart::Available(dataDir), "reject non-ZIP cache");
    auto corrupt = bytes;
    corrupt.back() ^= 1;
    Check(!programmerart::Install(dataDir, *asset, corrupt), "reject checksum mismatch");
    Check(!programmerart::Available(dataDir), "bad download not visible");
    Check(programmerart::Install(dataDir, *asset, bytes), "verified pack install");
    Check(programmerart::Available(dataDir) && file::Read(programmerart::Path(dataDir)) == bytes,
          "cached original bytes");
    Check(programmerart::Install(dataDir, *asset, bytes), "idempotent cached install");
    auto* entry = root.Find("objects")->Find("minecraft/resourcepacks/programmer_art.zip");
    entry->Set("hash", json::Value("../invalid"));
    Check(!programmerart::Find(root), "reject malformed object hash");
    entry->Set("hash", json::Value(hash));
    entry->Set("size", json::Value(1e10));
    Check(!programmerart::Find(root), "reject oversize object");
    std::cout << "Programmer Art asset index, checksum, atomic install and cache tests passed\n";
}
