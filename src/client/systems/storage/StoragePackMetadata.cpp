#include "client/systems/storage/CacheStorage.hpp"
#include "util/Strings.hpp"
#include <algorithm>

namespace perlin::storage {
    namespace {
        void ShrinkIcon(PackMeta& meta) {
            if (!meta.hasIcon || (meta.icon.width <= 64 && meta.icon.height <= 64))
                return;
            const auto& src = meta.icon;
            Texture dst;
            const float scale = 64.0f / std::max(src.width, src.height);
            dst.width = std::max(1, static_cast<int>(src.width * scale));
            dst.height = std::max(1, static_cast<int>(src.height * scale));
            dst.pixels.resize(static_cast<size_t>(dst.width) * dst.height * 4);
            for (int y = 0; y < dst.height; ++y)
                for (int x = 0; x < dst.width; ++x) {
                    const size_t from = (static_cast<size_t>(y * src.height / dst.height) * src.width +
                                         x * src.width / dst.width) *
                                        4;
                    std::copy_n(src.pixels.data() + from, 4,
                                dst.pixels.data() + (static_cast<size_t>(y) * dst.width + x) * 4);
                }
            meta.icon = std::move(dst);
        }
    }
    Inventory ScanWithPackMetadata(const fs::path& data, const std::string& language) {
        auto inventory = Scan(data);
        for (auto& e : inventory.entries) {
            e.isPack = e.key.starts_with("server_packs/") || e.key.starts_with("server_packs_extracted/");
            if (!e.isPack)
                continue;
            e.pack = ReadPackMeta(data / fs::path(std::u8string(e.key.begin(), e.key.end())), language);
            ShrinkIcon(e.pack);
        }
        // Encrypted archive icons/translation tables can be unreadable until
        // the server pack is mounted. Only match a unique UUID AND version;
        // different versions/ambiguous extracted copies must not be guessed.
        for (auto& e : inventory.entries) {
            if (!e.key.starts_with("server_packs/") || !e.pack.hasManifest || e.pack.uuid.empty() ||
                e.pack.version.empty())
                continue;
            const Entry* match = nullptr;
            for (const auto& other : inventory.entries) {
                if (!other.key.starts_with("server_packs_extracted/") || !other.pack.hasManifest ||
                    str::Lower(other.pack.uuid) != str::Lower(e.pack.uuid) ||
                    other.pack.version != e.pack.version)
                    continue;
                if (match) {
                    match = nullptr;
                    break;
                }
                match = &other;
            }
            if (!match)
                continue;
            if (!e.pack.hasIcon && match->pack.hasIcon) {
                e.pack.icon = match->pack.icon;
                e.pack.hasIcon = true;
                e.metadataFromExtracted = true;
            }
            const auto dot = e.name.rfind('.');
            if (e.pack.name == e.name || (dot != std::string::npos && e.pack.name == e.name.substr(0, dot))) {
                e.pack.name = match->pack.name;
                e.metadataFromExtracted = true;
            }
            if ((e.pack.description.empty() || e.pack.description == "pack.description") &&
                !match->pack.description.empty()) {
                e.pack.description = match->pack.description;
                e.metadataFromExtracted = true;
            }
        }
        return inventory;
    }
}
