#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace perlin::paths {
    // Only relocate known legacy Perlin storage roots, and only if the
    // corresponding private file was copied. Leave unrelated imports alone.
    inline std::string RelocateAndroidDataPath(const std::string& old, const std::string& root) {
        if (old.empty() || old.front() != '/')
            return old;
        for (std::string_view marker : {std::string_view("/games/Perlin/"),
                                        std::string_view("/Android/data/io.perlin.client/files/Perlin/")}) {
            const auto pos = old.find(marker);
            if (pos == std::string::npos)
                continue;
            const std::filesystem::path relative(old.substr(pos + marker.size()));
            if (relative.empty() || relative.is_absolute())
                return old;
            for (const auto& part : relative)
                if (part == "..")
                    return old;
            const auto candidate = std::filesystem::path(root) / relative;
            std::error_code ec;
            if (std::filesystem::exists(candidate, ec))
                return candidate.generic_string();
        }
        return old;
    }
}
