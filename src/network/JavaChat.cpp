#include "network/JavaChat.hpp"

namespace perlin::java {
    // Java limits are measured in UTF-16 units. Strip disallowed characters before truncating.
    std::optional<std::string> OutgoingChat(std::string_view message, size_t limit) {
        std::string text;
        text.reserve(message.size());
        for (size_t i = 0; i < message.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(message[i]);
            if (c < 0x20 || c == 0x7f)
                continue;
            if (c == 0xc2 && i + 1 < message.size() && static_cast<unsigned char>(message[i + 1]) == 0xa7) {
                ++i;
                continue;
            }
            text.push_back(static_cast<char>(c));
        }
        const auto first = text.find_first_not_of(' ');
        if (first == std::string::npos)
            return std::nullopt;
        text = text.substr(first, text.find_last_not_of(' ') - first + 1);
        size_t units = 0, end = 0;
        while (end < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[end]);
            const size_t len = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4, width = len == 4 ? 2 : 1;
            if (units + width > limit || end + len > text.size())
                break;
            units += width;
            end += len;
        }
        text.resize(end);
        if (text.empty())
            return std::nullopt;
        return text;
    }
}
