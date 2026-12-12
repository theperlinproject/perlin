#pragma once
#include "client/systems/resources/TextureLoader.hpp"
#include <filesystem>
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
        void Clear() {
            decltype(images){}.swap(images);
            decltype(misses){}.swap(misses);
            bytes = 0;
        }

    private:
        static constexpr size_t kMaxBytes = 64u << 20;
        size_t bytes = 0;
        std::unordered_map<std::string, Texture> images;
        std::unordered_set<std::string> misses;
    };

    inline Texture CropBlockTexture(const Texture& source, const float (&crop)[4]) {
        const int w = source.width, h = source.height;
        if (w <= 0 || h <= 0 || source.pixels.size() < static_cast<size_t>(w) * h * 4)
            return {};
        const int x0 = std::clamp(static_cast<int>(std::lround(crop[0] * w)), 0, w - 1);
        const int y0 = std::clamp(static_cast<int>(std::lround(crop[1] * h)), 0, h - 1);
        const int x1 = std::clamp(static_cast<int>(std::lround(crop[2] * w)), x0 + 1, w);
        const int y1 = std::clamp(static_cast<int>(std::lround(crop[3] * h)), y0 + 1, h);
        Texture cell{x1 - x0, y1 - y0,
                     std::vector<unsigned char>(static_cast<size_t>(x1 - x0) * (y1 - y0) * 4)};
        for (int y = y0; y < y1; ++y)
            std::copy_n(source.pixels.data() + (static_cast<size_t>(y) * w + x0) * 4, (x1 - x0) * 4,
                        cell.pixels.data() + static_cast<size_t>(y - y0) * (x1 - x0) * 4);
        return cell;
    }
}
