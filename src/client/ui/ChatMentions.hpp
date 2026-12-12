#pragma once
#include "util/Strings.hpp"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::ui::mentions {
    // Mentions are plain chat text, not command selectors or protocol metadata.
    inline constexpr std::string_view kAllPlayers = "@here";
    inline constexpr bool Equal(char a, char b) {
        return str::AsciiLower(a) == str::AsciiLower(b);
    }
    inline bool StartsWith(std::string_view value, std::string_view prefix) {
        return value.size() >= prefix.size() &&
               std::equal(prefix.begin(), prefix.end(), value.begin(), Equal);
    }
    inline bool NameChar(char c) {
        const auto b = static_cast<unsigned char>(c);
        return b >= 128 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-' || c == '@';
    }
    inline bool Boundary(std::string_view text, size_t at) {
        while (at >= 3 && text.substr(at - 3, 2) == "\xC2\xA7")
            at -= 3;
        if (at == 0)
            return true;
        const char prev = text[at - 1];
        return !NameChar(prev) && prev != '/' && prev != '.' && prev != ':' && prev != '\\';
    }
    inline bool ValidName(std::string_view name) {
        if (name.empty() || name.size() > 256 || str::TrimView(name) != name || name.contains('@') ||
            name.contains("\xC2\xA7"))
            return false;
        for (unsigned char c : name)
            if (c < 32 || c == 127)
                return false;
        return true;
    }
    struct Completion {
        size_t start = 0;
        std::vector<std::string> values;
    };
    inline Completion Complete(std::string_view text, size_t caret, const std::vector<std::string>& names) {
        Completion result;
        if (text.empty() || text.front() == '/' || caret == 0 || caret > text.size())
            return result;
        const size_t start = text.rfind('@', caret - 1);
        if (start == std::string_view::npos || !Boundary(text, start))
            return result;
        const auto prefix = text.substr(start, caret - start);
        result.start = start;
        if (StartsWith(kAllPlayers, prefix))
            result.values.emplace_back(kAllPlayers);
        for (const auto& name : names) {
            if (!ValidName(name) || !StartsWith(name, prefix.substr(1)))
                continue;
            result.values.push_back("@" + name);
        }
        std::sort(result.values.begin(), result.values.end(), [](const std::string& a, const std::string& b) {
            // All players first, then case-insensitive alphabetical order without allocating lowercase copies.
            if ((a == kAllPlayers) != (b == kAllPlayers))
                return a == kAllPlayers;
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
                return str::AsciiLower(x) < str::AsciiLower(y);
            });
        });
        result.values.erase(std::unique(result.values.begin(), result.values.end(),
                                        [](const auto& a, const auto& b) {
                                            return a.size() == b.size() && StartsWith(a, b);
                                        }),
                            result.values.end());
        if (result.values.size() == 1 && result.values.front().size() == prefix.size() &&
            StartsWith(result.values.front(), prefix))
            result.values.clear();
        if (result.values.size() > 300)
            result.values.resize(300);
        return result;
    }
    inline size_t ReplacementEnd(std::string_view text, size_t start, size_t caret, std::string_view value) {
        // When editing inside an existing mention, consume a matching suffix, not the following prose.
        const size_t typed = caret - start;
        if (typed >= value.size())
            return caret;
        size_t end = caret;
        while (end < text.size() && end - start < value.size() && Equal(text[end], value[end - start]))
            ++end;
        // Never leave half a UTF-8 codepoint after replacement.
        while (end > caret && end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
            --end;
        return end;
    }
    inline size_t MatchAt(std::string_view text, size_t at, std::string_view localName) {
        if (at >= text.size() || text[at] != '@' || !Boundary(text, at))
            return 0;
        const auto match = [&](std::string_view name, size_t skip) -> size_t {
            if (name.empty() || !StartsWith(text.substr(at + skip), name))
                return 0;
            const size_t end = at + skip + name.size();
            size_t next = end;
            while (next + 2 < text.size() && text.substr(next, 2) == "\xC2\xA7")
                next += 3;
            return next == text.size() || !NameChar(text[next]) ? end - at : 0;
        };
        return std::max(match(kAllPlayers, 0), ValidName(localName) ? match(localName, 1) : 0);
    }
    inline size_t CharacterCount(std::string_view text) {
        size_t n = 0;
        for (unsigned char c : text)
            n += (c & 0xC0) != 0x80;
        return n;
    }
}
