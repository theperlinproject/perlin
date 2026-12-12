#include "client/ui/draw/Color.hpp"

#include <array>
#include <charconv>
#include <string>

namespace perlin::ui::draw {
    namespace {
        int Hex(char c) {
            if (c >= '0' && c <= '9')
                return c - '0';
            if (c >= 'a' && c <= 'f')
                return c - 'a' + 10;
            if (c >= 'A' && c <= 'F')
                return c - 'A' + 10;
            return -1;
        }
    }

    std::string HexRgba(uint32_t rgba) {
        constexpr char digits[] = "0123456789abcdef";
        std::string result(9, '#');
        for (unsigned i = 0; i < 8; ++i)
            result[i + 1] = digits[(rgba >> (28 - i * 4)) & 15];
        return result;
    }

    bool ParseColor(std::string_view text, Color& out) {
        const auto trim = [](std::string_view s) {
            const auto first = s.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos)
                return std::string_view{};
            return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
        };
        text = trim(text);
        const bool rgba = text.starts_with("rgba(");
        if (rgba || text.starts_with("rgb(")) {
            if (text.back() != ')')
                return false;
            text.remove_prefix(rgba ? 5 : 4);
            text.remove_suffix(1);
            std::array<uint8_t, 4> bytes{0, 0, 0, 255};
            const unsigned n = rgba ? 4 : 3;
            for (unsigned i = 0; i < n; ++i) {
                const auto comma = text.find(',');
                if ((comma == std::string_view::npos) != (i + 1 == n))
                    return false;
                const auto part = trim(text.substr(0, comma));
                if (part.empty())
                    return false;
                unsigned value = 0;
                const auto parsed = std::from_chars(part.data(), part.data() + part.size(), value);
                if (parsed.ec != std::errc{} || parsed.ptr != part.data() + part.size() || value > 255)
                    return false;
                bytes[i] = static_cast<uint8_t>(value);
                if (comma != std::string_view::npos)
                    text.remove_prefix(comma + 1);
            }
            out = {bytes[0], bytes[1], bytes[2], bytes[3]};
            return true;
        }
        if (text.size() < 4 || text[0] != '#')
            return false;
        const std::string_view h = text.substr(1);
        for (const char c : h)
            if (Hex(c) < 0)
                return false;
        if (h.size() == 6 || h.size() == 8) {
            out.r = static_cast<uint8_t>(Hex(h[0]) * 16 + Hex(h[1]));
            out.g = static_cast<uint8_t>(Hex(h[2]) * 16 + Hex(h[3]));
            out.b = static_cast<uint8_t>(Hex(h[4]) * 16 + Hex(h[5]));
            out.a = h.size() == 8 ? static_cast<uint8_t>(Hex(h[6]) * 16 + Hex(h[7])) : 255;
            return true;
        }
        if (h.size() == 3 || h.size() == 4) {
            out.r = static_cast<uint8_t>(Hex(h[0]) * 17);
            out.g = static_cast<uint8_t>(Hex(h[1]) * 17);
            out.b = static_cast<uint8_t>(Hex(h[2]) * 17);
            out.a = h.size() == 4 ? static_cast<uint8_t>(Hex(h[3]) * 17) : 255;
            return true;
        }
        return false;
    }

    uint32_t PackPremultiplied(Color c) {
        const auto mul = [&](uint8_t v) {
            return static_cast<uint32_t>((v * c.a + 127) / 255);
        };
        return (static_cast<uint32_t>(c.a) << 24) | (mul(c.b) << 16) | (mul(c.g) << 8) | mul(c.r);
    }
}
