#pragma once
#include "client/systems/resources/FontKind.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string_view>

namespace perlin::themefonts {
    inline constexpr std::string_view kSource =
        "https://raw.githubusercontent.com/Mojang/web-theme-bootstrap/main/assets/fonts/";
    inline constexpr size_t kMaxFontBytes = 4 * 1024 * 1024;
    inline std::filesystem::path CachePath(const std::filesystem::path& data, ui::FontKind kind) {
        return data / "fonts" / "mojang-web-theme" / ui::ThemeFontFile(kind);
    }
    namespace detail {
        inline uint32_t Read16(std::string_view data, size_t at) {
            return (uint32_t(static_cast<unsigned char>(data[at])) << 8) |
                   static_cast<unsigned char>(data[at + 1]);
        }
        inline uint32_t Read32(std::string_view data, size_t at) {
            return (Read16(data, at) << 16) | Read16(data, at + 2);
        }
    }

    inline bool ValidTrueType(std::string_view data) {
        using detail::Read16;
        using detail::Read32;
        if (data.size() < 64 || data.size() > kMaxFontBytes || Read32(data, 0) != 0x00010000)
            return false;
        const size_t count = Read16(data, 4);
        if (count == 0 || count > (data.size() - 12) / 16)
            return false;
        const size_t directoryEnd = 12 + count * 16;
        constexpr std::array<std::string_view, 7> required = {"cmap", "head", "hhea", "hmtx",
                                                              "maxp", "loca", "glyf"};
        constexpr std::array<size_t, 7> minimum = {4, 54, 36, 4, 6, 2, 1};
        std::array<bool, required.size()> found{};
        std::array<size_t, required.size()> offsets{}, lengths{};
        for (size_t i = 0; i < count; ++i) {
            const size_t record = 12 + i * 16;
            const size_t offset = Read32(data, record + 8), length = Read32(data, record + 12);
            if (offset < directoryEnd || offset > data.size() || length > data.size() - offset)
                return false;
            const auto tag = data.substr(record, 4);
            for (size_t j = 0; j < required.size(); ++j) {
                if (tag != required[j])
                    continue;
                if (found[j] || length < minimum[j])
                    return false;
                found[j] = true;
                offsets[j] = offset;
                lengths[j] = length;
                if (tag == "head" && Read16(data, offset + 18) == 0)
                    return false;
            }
        }
        for (bool present : found)
            if (!present)
                return false;
        const size_t cmap = offsets[0], head = offsets[1], hhea = offsets[2];
        const size_t glyphs = Read16(data, offsets[4] + 4);
        const size_t metrics = Read16(data, hhea + 34);
        const size_t format = Read16(data, head + 50);
        if (!glyphs || !metrics || metrics > glyphs || format > 1 || Read32(data, head + 12) != 0x5f0f3cf5 ||
            lengths[3] < metrics * 4 + (glyphs - metrics) * 2 ||
            lengths[5] < (glyphs + 1) * (format == 0 ? 2 : 4))
            return false;
        size_t previous = 0;
        for (size_t i = 0; i <= glyphs; ++i) {
            const size_t current =
                format == 0 ? size_t(Read16(data, offsets[5] + i * 2)) * 2 : Read32(data, offsets[5] + i * 4);
            if (current < previous || current > lengths[6])
                return false;
            previous = current;
        }
        const size_t mappings = Read16(data, cmap + 2);
        if (!mappings || mappings > (lengths[0] - 4) / 8)
            return false;
        for (size_t i = 0; i < mappings; ++i) {
            const size_t subtable = Read32(data, cmap + 4 + i * 8 + 4);
            if (subtable < 4 + mappings * 8 || subtable > lengths[0] - 2)
                return false;
        }
        return true;
    }
    bool Cached(const std::filesystem::path& path);
    void Ensure(const std::filesystem::path& data, const std::function<void()>& onReady);
}
