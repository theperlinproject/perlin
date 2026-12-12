#pragma once

#include "util/Utf8.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::diagnostics {
    // Android clipboard transactions have a finite Binder budget. The viewer
    // shows and copies the same bounded, UTF-8 log snapshot, never a huge file.
    inline constexpr size_t kLogSnapshotBytes = 256 * 1024;
    struct LogSnapshot {
        std::string text;
        bool available = false;
        bool truncated = false;
        bool operator==(const LogSnapshot&) const = default;
    };

    inline LogSnapshot ReadLogSnapshot(const std::filesystem::path& path, size_t limit = kLogSnapshotBytes) {
        LogSnapshot result;
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
            return result;
        const auto end = in.tellg();
        if (end < 0)
            return result;
        const auto size = static_cast<uint64_t>(end);
        const auto count = static_cast<size_t>(std::min<uint64_t>(size, std::min(limit, kLogSnapshotBytes)));
        result.truncated = size > count;
        result.text.resize(count);
        bool partialLine = result.truncated;
        if (result.truncated && count) {
            in.seekg(static_cast<std::streamoff>(size - count - 1), std::ios::beg);
            partialLine = in.get() != '\n';
        }
        in.seekg(static_cast<std::streamoff>(size - count), std::ios::beg);
        if (!in)
            return {};
        in.read(result.text.data(), static_cast<std::streamsize>(count));
        if (in.bad())
            return {};
        result.text.resize(static_cast<size_t>(in.gcount()));
        result.available = true;
        if (partialLine) {
            const auto newline = result.text.find('\n');
            if (newline != std::string::npos && newline + 1 < result.text.size())
                result.text.erase(0, newline + 1);
            else {
                size_t start = 0;
                while (start < result.text.size() &&
                       (static_cast<unsigned char>(result.text[start]) & 0xc0) == 0x80)
                    ++start;
                result.text.erase(0, start);
            }
        }
        std::replace(result.text.begin(), result.text.end(), '\0', '?');
        result.text = EnsureUtf8(result.text);
        return result;
    }

    // Decode only at character boundaries; the supplied measurement function
    // can use the current Minecraft font without depending on a graphics API.
    template <class Advance>
    std::vector<std::string> WrapLog(std::string_view text, float width, Advance advance) {
        std::vector<std::string> lines;
        std::string line;
        float used = 0.0f;
        width = std::max(width, 1.0f);
        const auto flush = [&] {
            lines.push_back(std::move(line));
            line.clear();
            used = 0.0f;
        };
        for (size_t i = 0; i < text.size();) {
            const size_t begin = i++;
            const unsigned char first = static_cast<unsigned char>(text[begin]);
            if (first == '\r' && i < text.size() && text[i] == '\n')
                continue;
            if (first == '\n' || first == '\r') {
                flush();
                continue;
            }
            uint32_t cp = first;
            if (first >= 0xc0) {
                cp = first & (first < 0xe0 ? 0x1f : first < 0xf0 ? 0xf : 7);
                while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xc0) == 0x80)
                    cp = (cp << 6) | (static_cast<unsigned char>(text[i++]) & 0x3f);
            }
            if (first == '\t') {
                for (int j = 0; j < 4; ++j) {
                    const float w = advance(' ');
                    if (used + w > width && !line.empty())
                        flush();
                    line += ' ';
                    used += w;
                }
                continue;
            }
            const float w = advance(cp < 32 ? '?' : cp);
            if (used + w > width && !line.empty())
                flush();
            if (cp < 32)
                line += '?';
            else
                line.append(text.substr(begin, i - begin));
            used += w;
        }
        if (!line.empty() || lines.empty() || (!text.empty() && text.back() == '\n'))
            flush();
        return lines;
    }

    struct LogLayout {
        float x, width, top, bottom, lineHeight, maxScroll, copyX, doneX, buttonW, buttonY;
    };
    inline LogLayout LayoutLog(int guiW, int guiH, size_t lines) {
        const float w = std::max(20.0f, static_cast<float>(guiW) - 24.0f);
        const float x = (static_cast<float>(guiW) - w) * 0.5f;
        const float top = 32.0f, bottom = std::max(top + 1.0f, static_cast<float>(guiH) - 32.0f);
        const float buttonW = std::min(148.0f, (w - 4.0f) * 0.5f);
        const float copyX = (static_cast<float>(guiW) - (2.0f * buttonW + 4.0f)) * 0.5f;
        return {x,       w,
                top,     bottom,
                11.0f,   std::max(0.0f, static_cast<float>(lines) * 11.0f + 8.0f - (bottom - top)),
                copyX,   copyX + buttonW + 4.0f,
                buttonW, bottom + 6.0f};
    }
}
