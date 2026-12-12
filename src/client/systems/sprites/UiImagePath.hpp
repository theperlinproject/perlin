#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::ui {
    inline std::string SpawnEggTextureKey(std::string_view item) {
        constexpr std::string_view suffix = "_spawn_egg";
        if (!item.ends_with(suffix))
            return {};
        const auto mob = item.substr(0, item.size() - suffix.size());
        if (mob == "tropical_fish")
            return "spawn_egg_tropicalfish";
        if (mob == "zombie_pigman")
            return "spawn_egg_zombified_piglin";
        return "spawn_egg_" + std::string(mob);
    }

    // These flat item icons use the straight, unpowered block textures.
    inline const char* FlatBlockItemTexture(std::string_view name) {
        if (name == "ladder")
            return "textures/blocks/ladder";
        if (name == "rail")
            return "textures/blocks/rail_normal";
        if (name == "golden_rail" || name == "powered_rail")
            return "textures/blocks/rail_golden";
        if (name == "detector_rail")
            return "textures/blocks/rail_detector";
        if (name == "activator_rail")
            return "textures/blocks/rail_activator";
        return nullptr;
    }

    // Candidate order is per resource-pack layer, never across all layers.
    inline std::vector<std::string> UiImageCandidates(std::string path) {
        std::replace(path.begin(), path.end(), '\\', '/');
        const std::filesystem::path p(path);
        if (path.empty() || p.is_absolute() || path.find(':') != std::string::npos)
            return {};
        for (const auto& part : p)
            if (part == "..")
                return {};
        const auto lower = [](std::string value) {
            for (auto& c : value)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return value;
        };
        const auto ext = lower(p.extension().string());
        const bool explicitExt = ext == ".png" || ext == ".tga" || ext == ".jpg" || ext == ".jpeg";
        std::vector<std::string> candidates;
        const auto add = [&](const std::string& name) {
            if (std::find(candidates.begin(), candidates.end(), name) == candidates.end())
                candidates.push_back(name);
        };
        if (explicitExt) {
            add(path);
            add(p.parent_path().empty() ? lower(p.filename().string())
                                        : (p.parent_path() / lower(p.filename().string())).generic_string());
        } else {
            for (const char* suffix : {".png", ".tga", ".jpg", ".jpeg"}) {
                add(path + suffix);
                add((p.parent_path() / lower(p.filename().string())).generic_string() + suffix);
            }
        }
        return candidates;
    }
}
