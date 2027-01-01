#pragma once
#include "client/systems/resources/TextureLoader.hpp"
#include <filesystem>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>

namespace perlin {
    // Owned by a single asset build/library; never share decoded pack data across
    // concurrent staged builds. Cache misses only within this build generation.
    class BlockTextureReadCache {
    public:
        static std::string Key(const std::string& path) {
            // Most paths are normal already, and taking one apart is slow.
            const std::string_view text = path;
            if (!text.empty() && text.front() != '.' && text.back() != '/' && !text.contains("//") &&
                !text.contains("/.") && !text.contains('\\'))
                return path;
            return std::filesystem::path(path).lexically_normal().generic_string();
        }
        template <class Load> const Texture* Read(const std::string& path, Texture& scratch, Load&& load) {
            const auto key = Key(path);
            if (auto it = images.find(key); it != images.end())
                return &it->second;
            if (misses.contains(key))
                return nullptr;
            scratch = {};
            if (!load(path, scratch) || scratch.width <= 0 || scratch.height <= 0 || scratch.pixels.empty()) {
                if (misses.size() < 16384)
                    misses.insert(key);
                return nullptr;
            }
            if (scratch.pixels.size() <= kMaxBytes - bytes) {
                bytes += scratch.pixels.size();
                return &images.emplace(key, std::move(scratch)).first->second;
            }
            return &scratch;
        }
        // A picture that was read ahead. Without room for it, it is read again when it is needed.
        void Put(const std::string& path, Texture texture) {
            if (texture.width <= 0 || texture.height <= 0 || texture.pixels.empty() ||
                texture.pixels.size() > kMaxBytes - bytes)
                return;
            const size_t size = texture.pixels.size();
            if (images.emplace(Key(path), std::move(texture)).second)
                bytes += size;
        }
        static constexpr size_t kMaxBytes = 64u << 20;
        void Clear() {
            decltype(images){}.swap(images);
            decltype(misses){}.swap(misses);
            bytes = 0;
        }

    private:
        size_t bytes = 0;
        std::unordered_map<std::string, Texture> images;
        std::unordered_set<std::string> misses;
    };

    // One index per immutable asset-build snapshot. Missing files used to trigger
    // image and texture_set filesystem probes in every mounted pack, for every tile.
    class BlockTextureDirectoryIndex {
    public:
        bool MaybeContains(const std::string& path) {
            namespace fs = std::filesystem;
#ifdef _WIN32
            const size_t end = path.find_last_of("/\\") + 1;
#else
            const size_t end = path.rfind('/') + 1;
#endif
            const auto name = Fold(path.substr(end));
            if (name.empty())
                return true;
            const std::string parent = path.substr(0, end);
            auto it = directories.find(parent);
            if (it == directories.end()) {
                if (directories.size() >= 4096 || entries >= 262144)
                    return true;
                Directory dir;
                std::error_code ec;
                for (fs::directory_iterator iter(parent, ec); !ec && iter != fs::directory_iterator();
                     iter.increment(ec)) {
                    auto entry = Fold(iter->path().filename().string());
                    if (entry.empty() || dir.names.size() >= 32768 || entries + dir.names.size() >= 262144) {
                        dir.uncertain = true;
                        break;
                    }
                    dir.names.insert(std::move(entry));
                }
                if (ec && ec != std::errc::no_such_file_or_directory && ec != std::errc::not_a_directory)
                    dir.uncertain = true;
                if (dir.uncertain)
                    dir.names.clear();
                entries += dir.names.size();
                it = directories.emplace(parent, std::move(dir)).first;
            }
            const auto& dir = it->second;
            if (dir.uncertain || dir.names.contains(name))
                return true;
            const auto dot = name.rfind('.');
            return dot != std::string::npos && dir.names.contains(name.substr(0, dot) + ".texture_set.json");
        }
        // All candidates and pack directories belong to this immutable generation.
        // Cache both successful resolutions and complete misses for atlas subrects.
        template <class Load>
        const Texture* Resolve(const std::string& key, const std::vector<std::string>& dirs,
                               const std::vector<std::string>& candidates, Load&& load) {
            if (auto it = resolved.find(key); it != resolved.end()) {
                if (it->second.empty())
                    return nullptr;
                if (const auto* texture = load(it->second))
                    return texture;
                resolved.erase(it);
            }
            for (const auto& dir : dirs)
                for (const auto& candidate : candidates) {
                    auto path = dir + "/" + candidate;
                    if (!MaybeContains(path))
                        continue;
                    if (const auto* texture = load(path)) {
                        if (resolved.size() < 8192)
                            resolved.emplace(key, std::move(path));
                        return texture;
                    }
                }
            if (resolved.size() < 8192)
                resolved.emplace(key, std::string{});
            return nullptr;
        }
        void Clear() {
            resolved.clear();
            directories.clear();
            entries = 0;
        }

    private:
        // Case-fold even on case-sensitive filesystems: false positives are safe.
        // Ambiguous Windows aliases, Unicode and trailing dots/spaces use normal IO.
        static std::string Fold(std::string name) {
            if (name.empty() || name.back() == '.' || name.back() == ' ')
                return {};
            for (char& c : name) {
                if (static_cast<unsigned char>(c) >= 128 || c == '~')
                    return {};
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
            return name;
        }
        struct Directory {
            std::unordered_set<std::string> names;
            bool uncertain = false;
        };
        std::unordered_map<std::string, Directory> directories;
        std::unordered_map<std::string, std::string> resolved;
        size_t entries = 0;
    };

    inline Texture CropBlockTexture(const Texture& source, const float (&crop)[4], bool animated = false,
                                    bool squareSheet = false) {
        const int w = source.width, h = source.height;
        if (w <= 0 || h <= 0 || source.pixels.size() < static_cast<size_t>(w) * h * 4)
            return {};
        // UVs in a square sheet refer to a single frame, even when a static material
        // uses the first frame of a taller animation strip.
        const int frameHeight = (animated || squareSheet) && h % w == 0 ? w : h;
        const int frames = animated ? h / frameHeight : 1;
        const int x0 = std::clamp(static_cast<int>(std::lround(crop[0] * w)), 0, w - 1);
        const int y0 = std::clamp(static_cast<int>(std::lround(crop[1] * frameHeight)), 0, frameHeight - 1);
        const int x1 = std::clamp(static_cast<int>(std::lround(crop[2] * w)), x0 + 1, w);
        const int y1 = std::clamp(static_cast<int>(std::lround(crop[3] * frameHeight)), y0 + 1, frameHeight);
        Texture cell{x1 - x0, (y1 - y0) * frames,
                     std::vector<unsigned char>(static_cast<size_t>(x1 - x0) * (y1 - y0) * frames * 4)};
        for (int frame = 0; frame < frames; ++frame)
            for (int y = y0; y < y1; ++y) {
                const int srcY = frame * frameHeight + y;
                const int dstY = frame * (y1 - y0) + y - y0;
                std::copy_n(source.pixels.data() + (static_cast<size_t>(srcY) * w + x0) * 4, (x1 - x0) * 4,
                            cell.pixels.data() + static_cast<size_t>(dstY) * (x1 - x0) * 4);
            }
        return cell;
    }
}
