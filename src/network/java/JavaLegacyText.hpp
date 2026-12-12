#pragma once
#include <string>
#include <string_view>

namespace perlin::java {
    // Internal display codes distinguish Java's two decorations and blue from
    // Bedrock's different meanings for section-m, section-n and section-9.
    constexpr char DisplayCode(char code) {
        if (code >= 'A' && code <= 'Z')
            code += 'a' - 'A';
        if (code == 'm')
            return '{';
        if (code == 'n')
            return '}';
        if (code == '9')
            return '~';
        return code;
    }
    // Java's legacy FontRenderer clears formatting on a color code. Bedrock's
    // shared text renderer deliberately retains it. Normalize only Java display
    // strings, never scoreboard/team identifiers or outgoing protocol data.
    inline std::string LegacyDisplayText(std::string_view text, bool styled = false) {
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0; i < text.size();) {
            if (i + 2 < text.size() && text.substr(i, 2) == "\xc2\xa7") {
                const char code = DisplayCode(text[i + 2]);
                const bool color =
                    (code >= '0' && code <= '9') || (code >= 'a' && code <= 'f') || code == '~';
                if (color && styled)
                    out += "\xc2\xa7"
                           "r";
                if (color || code == 'r')
                    styled = false;
                else if (code == 'k' || code == 'l' || code == 'o' || code == '{' || code == '}')
                    styled = true;
                out += "\xc2\xa7";
                out += code;
                i += 3;
            } else {
                out += text[i++];
            }
        }
        return out;
    }
}
