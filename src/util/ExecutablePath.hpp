#pragma once
// Resolve argv[0] at startup on Unix systems that cannot provide a kernel path.
// Keep the result across chdir(), environment edits and updater file renames.
#include <filesystem>
#include <string>
#include <string_view>
#if !defined(_WIN32)
#include <unistd.h>
namespace perlin::paths::detail {
    inline std::string ResolveExecutable(std::string_view name, const char* searchPath) {
        namespace fs = std::filesystem;
        if (name.empty() || name.find('\0') != std::string_view::npos)
            return {};
        const auto check = [](const fs::path& candidate) -> std::string {
            std::error_code ec;
            fs::path resolved = fs::canonical(candidate, ec);
            if (ec || !fs::is_regular_file(resolved, ec) || ec || ::access(resolved.c_str(), X_OK) != 0)
                return {};
            return resolved.generic_string();
        };
        if (name.find('/') != std::string_view::npos)
            return check(fs::path(name));
        if (!searchPath)
            return {};
        std::string_view path(searchPath);
        while (true) {
            const auto split = path.find(':');
            const auto directory = path.substr(0, split);
            auto resolved =
                check(fs::path(directory.empty() ? std::string_view(".") : directory) / fs::path(name));
            if (!resolved.empty())
                return resolved;
            if (split == std::string_view::npos)
                break;
            path.remove_prefix(split + 1);
        }
        return {};
    }
}
#endif
