#include "client/ui/ReplayKit.hpp"
#include "client/ui/PanelParts.hpp"
#include "client/ui/draw/Text.hpp"
#include "util/TextMetrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace perlin::ui::studio {
    namespace {
        constexpr float kIconSide = 12.0f, kGlyphHeight = 8.0f, kIconGap = 3.0f;

        // Pictures take their tint as three fractions.
        std::string TintOf(const char* color) {
            const unsigned rgb = static_cast<unsigned>(std::strtoul(color + 1, nullptr, 16));
            char text[40];
            std::snprintf(text, sizeof text, "%.3f %.3f %.3f", static_cast<double>(rgb >> 16 & 255u) / 255.0,
                          static_cast<double>(rgb >> 8 & 255u) / 255.0,
                          static_cast<double>(rgb & 255u) / 255.0);
            return text;
        }
    }

    void Fill(SceneBuilder& d, float x, float y, float w, float h, const std::string& color, int z) {
        if (w > 0 && h > 0)
            kit::Rect(d, x, y, w, h, color, std::to_string(z));
    }

    void Panel(SceneBuilder& d, float x, float y, float w, float h, int z, bool seeThrough) {
        const std::string alpha = seeThrough ? "ee" : "ff";
        Fill(d, x, y, w, h, kEdgeColor + alpha, z);
        Fill(d, x + 1, y + 1, w - 2, h - 2, kPanelColor + alpha, z);
    }

    void Text(SceneBuilder& d, float x, float y, float w, const std::string& text, const char* color,
              const char* align, int z) {
        if (w > 1 && !text.empty())
            kit::Label(d, x, y, w, std::string("txt studio_text ") + align, kit::Plain(text, color),
                       std::to_string(z));
    }

    void Icon(SceneBuilder& d, float x, float y, const Glyph& glyph, const char* color, int z) {
        SceneNode& node = kit::Image(d, x, y, kIconSide, kIconSide, glyph.picture, std::to_string(z));
        if (!glyph.tile)
            node.tint = TintOf(color);
    }

    namespace {
        std::string Capitals(std::string text) {
            for (char& c : text)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - 'a' + 'A');
            return text;
        }
    }

    float HeadingWidth(const std::string& text) {
        return static_cast<float>(
            draw::StringWidth(draw::FaceFromFamily("minecraft-five", 8, false, false), Capitals(text)));
    }

    void Heading(SceneBuilder& d, float x, float y, float w, const std::string& text, const char* color,
                 int z) {
        if (w <= 1 || text.empty())
            return;
        SceneNode& node =
            kit::Label(d, x, y, w, "clip", kit::Plain(Capitals(text), color), std::to_string(z));
        node.kind = SceneNode::Text;
        node.h = 11;
        node.family = "minecraft-five";
        node.align = "left";
        const float used = HeadingWidth(text) + 6;
        Fill(d, x + used, y + 4, w - used, 1, "#ffffff20", z);
    }

    float ContentWidth(const Glyph* glyph, const std::string& label) {
        const float text = static_cast<float>(text::DefaultTextWidth(label));
        return !glyph ? text : label.empty() ? glyph->width : glyph->width + kIconGap + text;
    }

    SceneNode& Button(SceneBuilder& d, const std::string& id, float x, float y, float w, float h,
                      const std::string& label, const ButtonLook& look) {
        const bool own = look.icon || look.left;
        SceneNode& node = kit::Button(d, id, x, y, w, kit::Plain(own ? "" : label), look.off);
        node.h = h;
        node.z = std::to_string(look.z);
        if (look.on)
            node.cls += " latched";
        if (look.primary)
            node.cls += " primary";
        if (!own)
            return node;
        // A pressed button lies two lower, and its face one.
        const float down = look.on ? 1.0f : 0.0f;
        const char* color = look.off ? "#a0a0a0" : kTextColor;
        const float content = ContentWidth(look.icon, label);
        float left = look.left ? 5.0f : std::floor((w - content) / 2);
        SceneBuilder inside(node.children);
        if (look.on && !look.off)
            Fill(inside, 3, h - 4, w - 6, 1, kLightGreen, 3);
        if (look.icon) {
            Icon(inside, left - look.icon->left, std::floor((h - kIconSide) / 2) + down, *look.icon, color,
                 3);
            left += look.icon->width + kIconGap;
        }
        Text(inside, left, std::floor((h - kGlyphHeight) / 2) + down, w - left - 1, label, color, "left", 3);
        return node;
    }

    float ChoiceWidth(std::span<const Segment> segments) {
        float w = 1;
        for (const Segment& segment : segments)
            w += segment.w - 1;
        return w;
    }

    float Choice(SceneBuilder& d, const std::string& id, float x, float y, float h,
                 std::span<const Segment> segments, int chosen, int z) {
        for (size_t i = 0; i < segments.size(); ++i) {
            const int index = static_cast<int>(i);
            Button(d, id + ":" + std::to_string(index), x, y, segments[i].w, h, segments[i].label,
                   {.icon = segments[i].icon, .on = index == chosen, .z = z});
            x += segments[i].w - 1; // neighbours share their border
        }
        return x + 1;
    }

    void Toggle(SceneBuilder& d, const std::string& id, float x, float y, float w, const std::string& label,
                bool on, int z) {
        Text(d, x, y + 4, w - panel_parts::kSwitchWidth - 4, label, kTextColor, "left", z);
        panel_parts::Switch(d, x + w - panel_parts::kSwitchWidth, y, on, false, false, std::to_string(z));
        kit::Box(d, x, y, w, kToggleHeight, "", id, std::to_string(z + 1));
    }

    void Field(SceneBuilder& d, const std::string& id, float x, float y, float w, float h,
               const std::string& value, bool open, const Glyph* glyph, int z) {
        Fill(d, x, y, w, h, open ? kTextColor : kEdgeColor, z);
        Fill(d, x + 1, y + 1, w - 2, h - 2, kFieldRim, z);
        Fill(d, x + 2, y + 2, w - 4, h - 4, kFieldColor, z);
        float text = x + 6;
        if (glyph) {
            Icon(d, x + 5 - glyph->left, y + std::floor((h - kIconSide) / 2), *glyph, kTextColor, z + 1);
            text = x + 5 + glyph->width + kIconGap + 1;
        }
        const float room = x + w - 15 - text;
        Text(d, text, y + std::floor((h - kGlyphHeight) / 2), room + 1, Fit(value, room), kTextColor, "left",
             z + 1);
        const float middle = y + std::floor(h / 2);
        for (int i = 0; i < 4; ++i)
            Fill(d, x + w - 13 + static_cast<float>(i), middle + static_cast<float>(open ? 1 - i : i - 2),
                 static_cast<float>(7 - 2 * i), 1, kTextColor, z + 1);
        kit::Box(d, x, y, w, h, "", id, std::to_string(z + 2));
    }

    namespace {
        template <class Use> void EachKey(const std::string& keys, const Use& use) {
            for (size_t at = 0; at <= keys.size();) {
                const size_t end = std::min(keys.find('\n', at), keys.size());
                const std::string key = keys.substr(at, end - at);
                use(key, static_cast<float>(text::DefaultTextWidth(key)) + 7);
                at = end + 1;
            }
        }
    }

    float KeysWidth(const std::string& keys) {
        float w = -2;
        EachKey(keys, [&](const std::string&, float width) {
            w += width + 2;
        });
        return w;
    }

    float Keys(SceneBuilder& d, float x, float y, const std::string& keys, int z) {
        EachKey(keys, [&](const std::string& key, float w) {
            Fill(d, x, y, w, 13, kEdgeColor, z);
            Fill(d, x + 1, y + 1, w - 2, 11, "#34373e", z);
            Fill(d, x + 1, y + 1, w - 2, 9, kFieldRim, z);
            Fill(d, x + 2, y + 2, w - 4, 7, kFieldColor, z);
            Text(d, x + 4, y + 2, w - 4, key, kTextColor, "left", z + 1);
            x += w + 2;
        });
        return x - 2;
    }

    void Slider(SceneBuilder& d, const std::string& id, float x, float y, float w, const std::string& label,
                const std::string& value, float fraction, int z) {
        const float valueWidth = static_cast<float>(text::DefaultTextWidth(value)) + 2;
        const float filled = std::round((w - 2 * kSliderInset) * std::clamp(fraction, 0.0f, 1.0f));
        const std::string layer = std::to_string(z);
        Text(d, x, y + 2, w - valueWidth - 3, label, kDimColor, "left", z);
        Text(d, x + w - valueWidth, y + 2, valueWidth, value, kTextColor, "right", z);
        panel_parts::Track(d, x, y + 16, w, filled, false, layer);
        panel_parts::Cap(d, x + filled, y + 13, 12, false, false, layer);
        kit::Box(d, x, y + 12, w, 14, "", id, std::to_string(z + 1));
    }

    std::string Fit(const std::string& text, float width) {
        const auto fits = [&](const std::string& part) {
            return static_cast<float>(text::DefaultTextWidth(part)) <= width;
        };
        if (fits(text))
            return text;
        std::string cut = text;
        while (!cut.empty() && !fits(cut + "...")) {
            while (cut.size() > 1 && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80)
                cut.pop_back();
            cut.pop_back();
        }
        return cut + "...";
    }

    int ChosenOf(const std::string& pressed, const std::string& id) {
        if (pressed.size() != id.size() + 2 || !pressed.starts_with(id) || pressed[id.size()] != ':')
            return -1;
        const int index = pressed.back() - '0';
        return index >= 0 && index <= 9 ? index : -1;
    }
}
