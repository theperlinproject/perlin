#include "client/ui/ServerLayer.hpp"

#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/SceneKit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>

namespace perlin::ui {
    namespace {
        const char* BarColor(int c) {

            static const char* const colors[] = {"#808080", "#5555ff", "#ff5555", "#55ff55",
                                                 "#ffff55", "#aa00aa", "#ffffff", "#ff55ff"};
            return colors[std::clamp(c, 0, 7)];
        }

        // The 1.8.9 boss bar sprites from textures/gui/icons.png (182x5 at v=74 and v=79),
        // stored as horizontal runs: {row, x0, x1, rgb}.
        struct BossRun {
            int row, x0, x1;
            uint32_t rgb;
        };
        constexpr BossRun kBossBack[] = {
            {0, 1, 181, 0x26001e},   {1, 0, 1, 0x26001e},     {1, 1, 2, 0x570044},
            {1, 2, 3, 0x4e003d},     {1, 3, 179, 0x490039},   {1, 179, 180, 0x4e003d},
            {1, 180, 181, 0x570044}, {1, 181, 182, 0x26001e}, {2, 0, 1, 0x26001e},
            {2, 1, 2, 0x490039},     {2, 2, 3, 0x400032},     {2, 3, 179, 0x39002c},
            {2, 179, 180, 0x400032}, {2, 180, 181, 0x490039}, {2, 181, 182, 0x26001e},
            {3, 0, 1, 0x26001e},     {3, 1, 2, 0x570044},     {3, 2, 3, 0x4e003d},
            {3, 3, 179, 0x490039},   {3, 179, 180, 0x4e003d}, {3, 180, 181, 0x570044},
            {3, 181, 182, 0x26001e}, {4, 1, 181, 0x26001e}};
        constexpr BossRun kBossFill[] = {
            {0, 1, 2, 0x2d0023},     {0, 2, 4, 0x3c002f},     {0, 4, 177, 0x4a003a},
            {0, 177, 179, 0x3c002f}, {0, 179, 181, 0x2d0023}, {1, 0, 1, 0x2d0023},
            {1, 1, 2, 0x6e0056},     {1, 2, 180, 0xec00b8},   {1, 180, 181, 0x7c0061},
            {1, 181, 182, 0x2d0023}, {2, 0, 1, 0x2d0023},     {2, 1, 2, 0x89006b},
            {2, 2, 177, 0xb90090},   {2, 177, 178, 0xbd0093}, {2, 178, 180, 0xad0087},
            {2, 180, 181, 0x89006b}, {2, 181, 182, 0x2d0023}, {3, 0, 1, 0x2d0023},
            {3, 1, 2, 0x73005a},     {3, 2, 180, 0x8c006d},   {3, 180, 181, 0x6e0056},
            {3, 181, 182, 0x2d0023}, {4, 1, 2, 0x2d0023},     {4, 2, 4, 0x3c002f},
            {4, 4, 177, 0x4a003a},   {4, 177, 179, 0x3c002f}, {4, 179, 181, 0x2d0023}};

        void BossSprite(SceneBuilder& out, const BossRun* runs, size_t count, float x, float y, int width,
                        const char* z) {
            char color[8];
            for (size_t i = 0; i < count; i++) {
                const BossRun& r = runs[i];
                const int x1 = std::min(r.x1, width);
                if (x1 <= r.x0)
                    continue;
                std::snprintf(color, sizeof(color), "#%06x", static_cast<unsigned>(r.rgb));
                kit::Rect(out, x + static_cast<float>(r.x0), y + static_cast<float>(r.row),
                          static_cast<float>(x1 - r.x0), 1, color, z);
            }
        }

        // FontRenderer.getStringWidth: section codes take no space, bold adds 1 to each glyph,
        // and a colour code or reset ends bold.
        int VanillaWidth(std::string_view text) {
            const McFont& font = McFont::Instance();
            bool bold = false, code = false;
            float width = 0;
            size_t i = 0;
            uint32_t cp = 0;
            while (i < text.size() && McFont::Next(text, i, cp)) {
                if (code) {
                    code = false;
                    const uint32_t c = cp >= 'A' && cp <= 'Z' ? cp + 32 : cp;
                    if (c == 'l')
                        bold = true;
                    else if (c == 'r' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))
                        bold = false;
                    continue;
                }
                if (cp == 0xA7) {
                    code = true;
                    continue;
                }
                const float adv = font.Advance(cp);
                width += adv + (bold && adv > 0 ? 1.0f : 0.0f);
            }
            return static_cast<int>(width);
        }

        void Text(SceneBuilder& out, const std::string& t, float x, float y, float w, const char* cls,
                  const char* color = "#ffffff") {
            kit::Label(out, x, y, w, std::string("t ") + cls, kit::Formatted(t, color), "3");
        }
    }

    SceneDoc BuildServerLayer(const ServerLayerData& data, int guiW, int guiH) {
        SceneDoc doc;
        doc.scene.theme = Theme::Server;
        SceneBuilder out(doc.scene.nodes);
        float y = 12.0f;
        if (data.java && !data.bars.empty()) {
            // GuiIngame.renderBossHealth: one bar at (w/2 - 91, 12), filled to (int)(health * 183)
            // pixels, and the name centred above it at y = 2 in white with a shadow.
            const auto& bar = data.bars.front();
            const int x = guiW / 2 - 91;
            BossSprite(out, kBossBack, std::size(kBossBack), static_cast<float>(x), 12.0f, 182, "1");
            const int filled = static_cast<int>(std::clamp(bar.progress, 0.0f, 1.0f) * 183.0f);
            if (filled > 0)
                BossSprite(out, kBossFill, std::size(kBossFill), static_cast<float>(x), 12.0f, filled, "2");
            const int textW = VanillaWidth(bar.title);
            const float tx = static_cast<float>(guiW / 2 - textW / 2);
            kit::Label(out, tx, 2.0f, static_cast<float>(textW + 2), "t s",
                       kit::Formatted(bar.title, "#ffffff"), "3");
        }
        for (const auto& bar : data.bars) {
            if (data.java)
                break;
            const float w = 182.0f, x = (guiW - w) / 2.0f;
            Text(out, bar.title, x - 100, y - 10, w + 200, "c");
            kit::Rect(out, x, y, w, 5, "#202020e0", "1");
            kit::Rect(out, x, y, w * std::clamp(bar.progress, 0.0f, 1.0f), 5, BarColor(bar.color), "2");
            if (bar.overlay > 0) {
                const int segments = bar.overlay == 1   ? 6
                                     : bar.overlay == 2 ? 10
                                     : bar.overlay == 3 ? 12
                                                        : 20;
                for (int i = 1; i < segments; i++)
                    kit::Rect(out, x + w * static_cast<float>(i) / static_cast<float>(segments), y, 1, 5,
                              "#000000a0", "4");
            }
            y += 19.0f;
        }
        if (data.scoreboard) {
            const McFont& font = McFont::Instance();
            float width = font.Width(StripFormatCodes(data.scoreboardTitle));
            for (const auto& row : data.rows)
                width = std::max(width, font.Width(StripFormatCodes(row.first)) + 10.0f +
                                            font.Width(std::to_string(row.second)));
            width += 6.0f;
            const float height = static_cast<float>((data.rows.size() + 1) * 9 + 2);
            const float x = static_cast<float>(guiW) - width - 2.0f;

            const float top = 4.0f;
            kit::Rect(out, x, top, width, height, "#00000066", "1");
            kit::Rect(out, x, top, width, 10, "#00000040", "1");
            Text(out, data.scoreboardTitle, x, top + 1, width, "c");
            float ry = top + 11.0f;
            for (const auto& row : data.rows) {
                Text(out, row.first, x + 3, ry, width - 6, "");
                Text(out, std::to_string(row.second), x + 3, ry, width - 6, "r", "#ff5555");
                ry += 9.0f;
            }
        }
        if (data.toast) {
            const McFont& font = McFont::Instance();
            const float w = std::max(font.Width(StripFormatCodes(data.toastTitle)),
                                     font.Width(StripFormatCodes(data.toastMessage))) +
                            16.0f;
            const float x = (static_cast<float>(guiW) - w) / 2.0f;
            kit::Rect(out, x, 4, w, 26, "#101010e6", "1");
            kit::Rect(out, x, 4, w, 1, "#ffffff80", "2");
            Text(out, data.toastTitle, x, 8, w, "c", "#ffff55");
            Text(out, data.toastMessage, x, 19, w, "c");
        }
        return doc;
    }

    std::string ServerLayerSignature(const ServerLayerData& data, int guiW, int guiH) {
        std::string s = std::to_string(guiW) + "x" + std::to_string(guiH) + (data.java ? "|j|" : "|");
        for (const auto& b : data.bars)
            s += b.title + "," + std::to_string(static_cast<int>(b.progress * 183.0f)) + "," +
                 std::to_string(b.color) + "," + std::to_string(b.overlay) + ";";
        if (data.scoreboard) {
            s += "|sb:" + data.scoreboardTitle;
            for (const auto& r : data.rows)
                s += "," + r.first + "=" + std::to_string(r.second);
        }
        if (data.toast)
            s += "|toast:" + data.toastTitle + data.toastMessage;
        return s;
    }
}
