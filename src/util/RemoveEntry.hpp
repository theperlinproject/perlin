#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace perlin::paths {
    // Deletes a file, a folder or a link. The entry is renamed first, so when a program still has it open the
    // whole entry stays as it was, and never half of a folder. What a link points to is left alone.
    inline bool RemoveEntry(const std::filesystem::path& entry, std::string& error) {
        std::error_code ec;
        if (!std::filesystem::exists(std::filesystem::symlink_status(entry, ec))) {
            error = "The file is no longer there.";
            return false;
        }
        const std::filesystem::path aside = entry.parent_path() / ".removed";
        std::filesystem::remove_all(aside, ec);
        std::filesystem::rename(entry, aside, ec);
        if (ec) {
            error = "Could not delete it: " + ec.message();
            return false;
        }
        std::filesystem::remove_all(aside, ec);
        return true;
    }
}
