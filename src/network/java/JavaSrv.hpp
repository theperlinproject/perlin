#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace perlin::java {
    // A DNS answer's first SRV record, with name compression. Kept separate from the
    // resolver so that it is testable on every platform.
    inline std::optional<std::pair<std::string, uint16_t>> ParseSrvAnswer(std::span<const uint8_t> m) {
        const auto u16 = [&](size_t at) -> int {
            return at + 1 < m.size() ? (m[at] << 8) | m[at + 1] : -1;
        };
        const auto skip = [&](size_t& at) {
            for (int guard = 0; guard < 128 && at < m.size(); ++guard) {
                const uint8_t c = m[at];
                if (!c) {
                    ++at;
                    return true;
                }
                if ((c & 0xc0) == 0xc0) {
                    at += 2;
                    return at <= m.size();
                }
                at += 1u + c;
            }
            return false;
        };
        const auto name = [&](size_t at, std::string& out) {
            out.clear();
            for (int jumps = 0; jumps < 32 && at < m.size();) {
                const uint8_t c = m[at];
                if (!c)
                    return true;
                if ((c & 0xc0) == 0xc0) {
                    const int to = u16(at);
                    if (to < 0)
                        return false;
                    at = static_cast<size_t>(to & 0x3fff);
                    ++jumps;
                    continue;
                }
                if (at + 1 + c > m.size())
                    return false;
                if (!out.empty())
                    out += '.';
                out.append(reinterpret_cast<const char*>(m.data() + at + 1), c);
                at += 1u + c;
            }
            return false;
        };
        if (m.size() < 12)
            return std::nullopt;
        const int questions = u16(4), answers = u16(6);
        size_t at = 12;
        for (int i = 0; i < questions; ++i) {
            if (!skip(at))
                return std::nullopt;
            at += 4;
        }
        for (int i = 0; i < answers; ++i) {
            if (!skip(at))
                return std::nullopt;
            const int type = u16(at), length = u16(at + 8);
            if (type < 0 || length < 0 || at + 10 + static_cast<size_t>(length) > m.size())
                return std::nullopt;
            const size_t data = at + 10;
            if (type == 33 && length >= 7) {
                std::string target;
                const int port = u16(data + 4);
                if (port > 0 && name(data + 6, target) && !target.empty())
                    return std::pair{target, static_cast<uint16_t>(port)};
            }
            at = data + static_cast<size_t>(length);
        }
        return std::nullopt;
    }
}
