#pragma once
#include "util/Strings.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::packroots {
    struct Root {
        std::string prefix;
        bool java = false;
    };

    inline std::string Normalize(std::string path) {
        std::replace(path.begin(), path.end(), '\\', '/');
        while (path.starts_with("./"))
            path.erase(0, 2);
        if (path.empty() || path.front() == '/' || path.find(':') != std::string::npos ||
            path.find('\0') != std::string::npos)
            return {};
        for (size_t at = 0; at < path.size();) {
            const size_t slash = path.find('/', at);
            const auto part =
                std::string_view(path).substr(at, slash == std::string::npos ? slash : slash - at);
            if (part.empty() || part == "." || part == ".." || part == "__MACOSX")
                return {};
            if (slash == std::string::npos)
                break;
            at = slash + 1;
        }
        return path;
    }

    // A native pack may also ship Java UI sheets. Keep the native root first
    // and mount the Java namespaces as subordinate layers of the same pack.
    // Use exactly the same root policy for archives and directories.
    inline std::vector<Root> Discover(const std::vector<std::string>& files) {
        struct Candidate {
            std::string base;
            bool native = false, java = false, uidx = false, marker = false;
        };
        std::vector<Candidate> candidates;
        const auto candidate = [&](const std::string& base) -> Candidate& {
            for (auto& c : candidates)
                if (str::Lower(c.base) == str::Lower(base))
                    return c;
            return candidates.emplace_back(Candidate{base});
        };
        for (const auto& raw : files) {
            const auto path = Normalize(raw);
            if (path.empty())
                continue;
            const std::string lower = str::Lower(path);
            size_t at = 0;
            for (int depth = 0; depth <= 2; ++depth) {
                const auto rest = std::string_view(lower).substr(at);
                if (rest.starts_with("assets/minecraft/textures/") ||
                    rest.starts_with("assets/minecraft/optifine/") ||
                    rest.starts_with("assets/minecraft/mcpatcher/") ||
                    rest.starts_with("assets/minecraft/font/") ||
                    rest.starts_with("assets/minecraft/sounds/") || rest == "assets/minecraft/sounds.json") {
                    candidate(path.substr(0, at)).java = true;
                    break;
                }
                if (rest.starts_with("assets/uidx/textures/")) {
                    candidate(path.substr(0, at)).uidx = true;
                    break;
                }
                if (rest.starts_with("assets/"))
                    break; // not a Bedrock wrapper
                if (rest.starts_with("textures/") || rest.starts_with("sounds/") ||
                    rest.starts_with("biomes/") || rest.starts_with("ui/") || rest == "biomes_client.json" ||
                    rest == "biome_client.json" || rest == "sounds.json" || rest == "blocks.json") {
                    candidate(path.substr(0, at)).native = true;
                    break;
                }
                if (rest == "manifest.json" || rest == "pack.mcmeta" || rest == "pack.json") {
                    candidate(path.substr(0, at)).marker = true;
                    break;
                }
                const size_t slash = lower.find('/', at);
                if (slash == std::string::npos)
                    break;
                at = slash + 1;
            }
        }
        const Candidate* best = nullptr;
        for (const auto& c : candidates) {
            if (!c.native && !c.java && !c.uidx)
                continue;
            const auto depth = [](const Candidate& r) {
                return std::count(r.base.begin(), r.base.end(), '/');
            };
            if (!best || depth(c) < depth(*best) ||
                (depth(c) == depth(*best) && (c.marker != best->marker ? c.marker : c.base < best->base)))
                best = &c;
        }
        if (!best)
            return {};
        std::vector<Root> roots;
        if (best->native)
            roots.push_back({best->base, false});
        // Preserve the namespace's original spelling on case-sensitive filesystems.
        const auto addJava = [&](const char* suffix) {
            const std::string prefix = str::Lower(best->base + suffix);
            for (const auto& raw : files) {
                const auto path = Normalize(raw);
                if (str::Lower(path).starts_with(prefix)) {
                    roots.push_back({path.substr(0, prefix.size()), true});
                    return;
                }
            }
        };
        if (best->java)
            addJava("assets/minecraft/");
        if (best->uidx)
            addJava("assets/uidx/");
        return roots;
    }
}
