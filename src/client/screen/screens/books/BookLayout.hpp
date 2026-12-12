#pragma once

#include "client/systems/multiplayer/BookDocument.hpp"
#include "client/systems/text/FormatCodes.hpp"

#include <cmath>
#include <limits>

namespace perlin::ui::booklayout {
    struct Glyph {
        size_t begin = 0, end = 0;
        float width = 0;
        uint32_t color = 0;
        bool bold = false, italic = false, underline = false, strike = false;
        int action = -1;
        std::string text;
    };
    struct Line {
        size_t first = 0, last = 0; // half-open glyph range
        size_t begin = 0, end = 0;  // offsets in the original UTF-8 page
    };
    struct Layout {
        std::vector<Glyph> glyphs;
        std::vector<Line> lines;
    };

    template <class Measure>
    Layout Wrap(const book::Page& page, float width, Measure measure, bool formatted = true) {
        Layout out;
        FormatState style;
        size_t action = 0;
        for (size_t at = 0; at < page.text.size();) {
            if (formatted && IsFormatCode(page.text, at) && at + 2 < page.text.size()) {
                style.Apply(static_cast<unsigned char>(page.text[at + 2]));
                at += 3;
                continue;
            }
            const auto first = at++;
            while (at < page.text.size() && (static_cast<unsigned char>(page.text[at]) & 0xc0) == 0x80)
                ++at;
            Glyph glyph;
            glyph.begin = first;
            glyph.end = at;
            glyph.text = page.text.substr(first, at - first);
            glyph.color = style.hasColor ? style.rgb : 0x000000;
            glyph.bold = style.bold;
            glyph.italic = style.italic;
            glyph.underline = style.underline;
            glyph.strike = style.strike;
            while (action < page.actions.size() && page.actions[action].end <= first)
                ++action;
            if (action < page.actions.size() && first >= page.actions[action].begin &&
                at <= page.actions[action].end)
                glyph.action = static_cast<int>(action);
            glyph.width = glyph.text == "\n" ? 0 : std::max(0.f, measure(glyph.text, glyph.bold));
            out.glyphs.push_back(std::move(glyph));
        }
        size_t first = 0, rawStart = 0;
        while (first < out.glyphs.size()) {
            float used = 0;
            size_t i = first, lastSpace = std::numeric_limits<size_t>::max();
            for (; i < out.glyphs.size(); ++i) {
                const auto& g = out.glyphs[i];
                if (g.text == "\n")
                    break;
                if (used + g.width > width && i > first)
                    break;
                used += g.width;
                if (g.text == " ")
                    lastSpace = i;
            }
            const bool newline = i < out.glyphs.size() && out.glyphs[i].text == "\n";
            if (!newline && i < out.glyphs.size() && lastSpace != std::numeric_limits<size_t>::max() &&
                lastSpace >= first)
                i = lastSpace + 1;
            const size_t rawEnd = i > first ? out.glyphs[i - 1].end : rawStart;
            out.lines.push_back({first, i, rawStart, rawEnd});
            if (newline) {
                rawStart = out.glyphs[i].end;
                first = i + 1;
                if (first == out.glyphs.size())
                    out.lines.push_back({first, first, rawStart, rawStart});
            } else {
                first = i;
                rawStart = rawEnd;
            }
        }
        if (out.lines.empty())
            out.lines.push_back({0, 0, 0, page.text.size()});
        else
            out.lines.back().end = page.text.size();
        return out;
    }
}
