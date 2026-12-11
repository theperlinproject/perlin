#pragma once

#include "util/JsonValue.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::programmerart {
    inline constexpr std::string_view kFileName = "perlin-programmer-art.zip";
    inline constexpr std::string_view kName = "Programmer Art";
    inline constexpr std::string_view kDescription = "The classic look of Minecraft (built-in)";
    inline constexpr size_t kMaxSize = 64u << 20;

    inline std::filesystem::path Path(const std::string& dataDir) {
        return std::filesystem::path(dataDir) / "texturepacks" / kFileName;
    }
    inline bool Available(const std::string& dataDir) {
        std::error_code ec;
        const auto path = Path(dataDir);
        if (!std::filesystem::is_regular_file(path, ec))
            return false;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size < 22 || size > kMaxSize)
            return false;
        std::ifstream stream(path, std::ios::binary);
        char signature[4]{};
        return static_cast<bool>(stream.read(signature, sizeof(signature))) &&
               std::string_view(signature, sizeof(signature)) == "PK\x03\x04";
    }
    struct Asset {
        std::string hash;
        size_t size = 0;
        std::string Url() const {
            return "https://resources.download.minecraft.net/" + hash.substr(0, 2) + "/" + hash;
        }
    };
    inline std::optional<Asset> Find(const json::Value& index) {
        const auto* objects = index.Find("objects");
        if (!objects || !objects->IsObject())
            return std::nullopt;
        const auto* entry = objects->Find("minecraft/resourcepacks/programmer_art.zip");
        if (!entry)
            entry = objects->Find("minecraft/resourcepacks/programer_art.zip");
        if (!entry)
            return std::nullopt;
        const auto* hash = entry->Find("hash");
        const auto* size = entry->Find("size");
        if (!hash || !hash->IsString() || !size || !size->IsNumber())
            return std::nullopt;
        const auto& h = hash->string;
        const double n = size->number;
        if (h.size() != 40 || h.find_first_not_of("0123456789abcdef") != std::string::npos ||
            !std::isfinite(n) || n < 22 || n > kMaxSize || std::floor(n) != n)
            return std::nullopt;
        return Asset{h, static_cast<size_t>(n)};
    }
    bool Verify(const Asset& asset, std::string_view bytes);
    bool Install(const std::string& dataDir, const Asset& asset, std::string_view bytes);
}
