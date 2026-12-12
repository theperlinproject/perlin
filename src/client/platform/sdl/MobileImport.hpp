#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace perlin::platform {
    std::filesystem::path StageMobileImport(const std::filesystem::path& directory, const char* source,
                                            std::string_view kind, std::string extension);
}
