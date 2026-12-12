#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "client/systems/resources/PackInfo.hpp"

namespace perlin::storage {
    namespace fs = std::filesystem;
    inline constexpr std::string_view kRoots[] = {"server_packs", "server_packs_extracted", "cache",
                                                  "featured"};
    inline constexpr auto kPending = "storage-cleanup.pending";
    struct Entry {
        std::string key, name, category;
        uint64_t bytes = 0;
        PackMeta pack;
        bool isPack = false;
        bool metadataFromExtracted = false;
    };
    struct Inventory {
        std::vector<Entry> entries;
        bool incomplete = false;
    };
    bool ValidKey(std::string_view key);
    Inventory Scan(const fs::path& data);
    Inventory ScanWithPackMetadata(const fs::path& data, const std::string& language);
    std::set<std::string> ReadPending(const fs::path& data);
    bool WritePending(const fs::path& data, const std::set<std::string>& keys);
    struct CleanupResult {
        size_t removed = 0, failed = 0;
        bool journalSaved = true;
    };
    CleanupResult ApplyPending(const fs::path& data);
    std::string Size(uint64_t n);
}
