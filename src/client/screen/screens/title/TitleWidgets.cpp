#include "client/screen/screens/title/TitleWidgets.hpp"
#include "client/screen/screens/title/TitleLayout.hpp"
#include "client/screen/screens/title/TitleScreen.hpp"
#include "network/java/JavaTarget.hpp"
#include "client/ui/TitleProtocolPicker.hpp"
#include "util/Resources.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include "client/systems/text/FormatCodes.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/screen/screens/title/WorldLibrary.hpp"

#include <algorithm>
#include "client/systems/resources/TexturePack.hpp"
#include "util/TextMetrics.hpp"
#include <cctype>
#include <iterator>
#include <string>
#include <utility>

namespace perlin::ui::title_layout {
    SceneNode& Fill(SceneBuilder& b, int x, int y, int w, int h, const char* color, int z) {
        return kit::Rect(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                         static_cast<float>(h), color, std::to_string(z));
    }

    SceneNode& Sprite(SceneBuilder& b, int x, int y, int w, int h, const std::string& src,
                      const std::string& nine, const std::string& cls, const std::string& z) {
        SceneNode& n = kit::Image(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                                  static_cast<float>(h), src, z);
        n.nine = nine;
        n.cls = cls;
        return n;
    }

    void Txt(SceneBuilder& b, int x, int y, int w, std::vector<SceneRun> runs, const std::string& cls, int z,
             bool clip) {
        SceneNode& node =
            kit::Label(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
                       std::string("txt") + (cls.empty() ? "" : " " + cls) + (clip ? " clip" : ""),
                       std::move(runs), std::to_string(z));
        if (clip)
            node.h = 10;
    }

    void Tip(SceneBuilder& b, int buttonW, const std::string& text) {
        std::vector<std::string> lines;
        std::string line;
        const size_t perLine = static_cast<size_t>(std::max(12, (buttonW - 10) / 5));
        size_t at = 0;
        while (at < text.size()) {
            const size_t sp = text.find(' ', at);
            const std::string word = text.substr(at, sp == std::string::npos ? std::string::npos : sp - at);
            if (!line.empty() && line.size() + 1 + word.size() > perLine) {
                lines.push_back(line);
                line.clear();
            }
            line += (line.empty() ? "" : " ") + word;
            if (sp == std::string::npos)
                break;
            at = sp + 1;
        }
        if (!line.empty())
            lines.push_back(line);
        const int th = static_cast<int>(lines.size()) * 10 + 5;
        const int tw = buttonW;
        kit::Begin(b, 0, static_cast<float>(-th - 3), static_cast<float>(tw), static_cast<float>(th), "tip",
                   {}, "60");
        Fill(b, 0, 0, tw, th, "#2d0a63", 0);
        Fill(b, 1, 1, tw - 2, th - 2, "#100010", 0);
        for (size_t i = 0; i < lines.size(); i++)
            Txt(b, 3, 3 + static_cast<int>(i) * 10, tw - 6, kit::Plain(lines[i], "#ffff55"), "ctr");
        b.End();
    }

    void Btn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label, bool off,
             const std::string& tip) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), 20,
                   off ? "btn off" : "btn", off ? std::string() : id, "5");
        Sprite(b, 0, 0, w, 20, off ? "mcres:ui_menu_btn_off.png" : "mcres:ui_menu_btn.png", "3 3 3 3");
        if (!off)
            Sprite(b, 0, 0, w, 20, "mcres:ui_menu_btn_hi.png", "3 3 3 3", "h");
        Txt(b, 0, 6, w, kit::Plain(label), "ctr blab", 0);
        if (!tip.empty())
            Tip(b, w, tip);
        b.End();
    }

    void Head(SceneBuilder& b, const std::string& key, int x, int y, int size, const std::string& z) {
        if (!key.empty())
            Sprite(b, x, y, size, size, "mchead:" + key, {}, {}, z);
    }

    void HeadBtn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label,
                 const std::string& head) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), 20, "btn", id,
                   "5");
        Sprite(b, 0, 0, w, 20, "mcres:ui_menu_btn.png", "3 3 3 3");
        Sprite(b, 0, 0, w, 20, "mcres:ui_menu_btn_hi.png", "3 3 3 3", "h");
        const int textX = head.empty() ? 6 : 20;
        Head(b, head, 4, 4, 12);
        Txt(b, textX, 6, w - textX - 4, kit::Plain(label), "blab", 0);
        b.End();
    }

    void IconBtn(SceneBuilder& b, const std::string& id, int x, int y, const std::string& icon) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), 20, 20, "btn", id, "5");
        Sprite(b, 0, 0, 20, 20, "mcres:ui_menu_btn.png", "3 3 3 3");
        Sprite(b, 0, 0, 20, 20, "mcres:ui_menu_btn_hi.png", "3 3 3 3", "h");
        Sprite(b, 4, 4, 12, 12, icon);
        b.End();
    }

    void PingBars(SceneBuilder& b, int x, int y, ServerEntry::Status status, int pingMs, int spinner) {
        using St = ServerEntry::Status;
        const bool pinging = status == St::Pinging || status == St::Unknown;
        int level = 0;
        const char* color = "#55ff55";
        std::string tip;
        if (pinging) {
            level = 1 + spinner % 5;
            color = "#808080";
            tip = "Pinging...";
        } else if (status == St::Offline) {
            color = "#ff5555";
            tip = "No connection";
        } else {
            level = pingMs < 150 ? 5 : pingMs < 300 ? 4 : pingMs < 600 ? 3 : pingMs < 1000 ? 2 : 1;
            color = level >= 4 ? "#55ff55" : (level == 3 ? "#ffff55" : "#ff5555");
            tip = std::to_string(pingMs) + "ms";
        }
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), 10, 8, "pg");
        std::string sprite;
        if (!pinging) {
            sprite = status == St::Offline || level <= 2
                         ? "textures/ui/Ping_Red"
                         : (level == 3 ? "textures/ui/Ping_Yellow" : "textures/ui/Ping_Green");
            int iw = 0, ih = 0;
            if (!UiAssets::Instance().ImageSize(sprite, iw, ih))
                sprite.clear();
        } else if (TexturePack::Instance().Active()) {
            const std::string name = "textures/ui/ping_anim_" + std::to_string(5 - level);
            if (TexturePack::Instance().Has(name + ".png"))
                sprite = name;
        }
        if (!sprite.empty()) {
            Sprite(b, 0, 0, 10, 8, sprite);
        } else {
            static const int kHeights[5] = {2, 3, 5, 6, 8};
            for (int i = 0; i < 5; i++) {
                const bool lit = i < level;
                Fill(b, i * 2, 8 - kHeights[i], 2, kHeights[i], lit ? color : "#303030", 0);
            }
            if (status == St::Offline)
                Txt(b, 3, 0, 6, kit::Plain("x", "#ff5555"), "", 4);
        }
        const int tw = static_cast<int>(tip.size()) * 5 + 8;
        kit::Begin(b, static_cast<float>(10 - tw), 11, static_cast<float>(tw), 13, "pt", {}, "60");
        Fill(b, 0, 0, tw, 13, "#2d0a63", 0);
        Fill(b, 1, 1, tw - 2, 11, "#100010", 0);
        Txt(b, 4, 2, tw - 6, kit::Plain(tip));
        b.End();
        b.End();
    }

    std::string Fit(const std::string& text, int widthPx) {
        int width = 0;
        const int limit = std::max(12, widthPx - 2);
        size_t cut = std::string::npos;
        for (size_t i = 0; i < text.size(); i++) {
            if (IsFormatCode(text, i)) {
                i += 2;
                continue;
            }
            if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
                continue;
            const int glyph = perlin::text::DefaultGlyphWidth(text[i]) + 1;
            if (width + glyph + 6 <= limit)
                cut = i + 1;
            width += glyph;
            if (width > limit) {
                size_t end = cut == std::string::npos ? 0 : cut;
                while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
                    end++;
                return text.substr(0, end) + "\xC2\xA7r...";
            }
        }
        return text;
    }

    void RowText(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls) {
        Txt(b, x, y, w, kit::Formatted(Fit(text, w)), cls, 4, true);
    }

    void Text(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls) {
        Txt(b, x, y, w, kit::Formatted(text), cls);
    }

    void Plain(SceneBuilder& b, int x, int y, int w, const std::string& text, const std::string& cls, int z) {
        Txt(b, x, y, w, kit::Plain(text), cls, z);
    }

    static void Dirt(SceneBuilder& b, int x, int y, int w, int h, const char* shade,
                     const std::string& z = "auto") {
        SceneNode& n = Sprite(b, x, y, w, h, "textures/blocks/dirt", {}, {}, z);
        n.tiled = "1";
        n.tileScale = "2";
        n.tint = shade;
    }

    void Backdrop(SceneBuilder& b, const TitleModel& m, int w, int h) {
        if (!m.nativePanorama)
            Dirt(b, 0, 0, w, h, "0.25 0.25 0.25");
        else
            Fill(b, 0, 0, w, h, "#00000040", 0);
    }

    void ListBand(SceneBuilder& b, const TitleModel& m, int w, int top, int bottom) {
        if (!m.nativePanorama) {
            Dirt(b, 0, top, w, bottom - top, "0.12 0.12 0.12", "1");
            kit::Gradient(b, 0, static_cast<float>(top), static_cast<float>(w), 4,
                          "vertical-gradient(#000000ff #00000000)", "2");
            kit::Gradient(b, 0, static_cast<float>(bottom - 4), static_cast<float>(w), 4,
                          "vertical-gradient(#00000000 #000000ff)", "2");
            Fill(b, 0, top - 1, w, 1, "#000000", 3);
            Fill(b, 0, bottom, w, 1, "#000000", 3);
            return;
        }
        Fill(b, 0, top, w, bottom - top, "#00000070", 1);
        Fill(b, 0, top - 2, w, 1, "#ffffff33", 3);
        Fill(b, 0, top - 1, w, 1, "#000000bf", 3);
        Fill(b, 0, bottom, w, 1, "#000000bf", 3);
        Fill(b, 0, bottom + 1, w, 1, "#ffffff33", 3);
    }

    void Field(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& value,
               bool focused, bool caret) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), 20, "field", id,
                   "5");
        Sprite(b, 0, 0, w, 20, focused ? "mcres:ui_menu_field_hi.png" : "mcres:ui_menu_field.png", "1 1 1 1");
        Txt(b, 4, 6, w - 8, focused ? TextFieldRuns(value, caret) : kit::Plain(value), "val", 4, true);
        b.End();
    }
    void Panel(SceneBuilder& b, int x, int y, int w, int h) {
        Fill(b, x - 2, y - 2, w + 4, h + 4, "#000000", 11);
        Fill(b, x - 1, y - 1, w + 2, h + 2, "#e0e0e0", 11);
        Fill(b, x + 1, y + 1, w - 2, h - 2, "#373737", 11);
        Fill(b, x + 2, y + 2, w - 4, h - 4, "#2b2b2b", 11);
    }

    void Shade(SceneBuilder& b, int w, int h) {
        Fill(b, 0, 0, w, h, "#000000a0", 10);
    }

    void Panorama(SceneBuilder& b, int w, int h) {
        const int face = std::max(h * 5 / 4, 64);
        const int top = -(face - h) / 2;
        kit::Begin(b, 0, 0, static_cast<float>(w), static_cast<float>(h), "clip panoclip");
        kit::Begin(b, 0, static_cast<float>(top), static_cast<float>(face * 5), static_cast<float>(face), {},
                   "pano");
        for (int i = 0; i < 5; i++)
            Sprite(b, i * face, 0, face, face, "textures/ui/panorama_" + std::to_string(i % 4));
        b.End();
        b.End();
    }

    void PanoramaFallback(SceneBuilder& b, const TitleModel& m, int w, int h) {
        if (!m.nativePanorama)
            Panorama(b, w, h);
    }

    void SmallBtn(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label) {
        kit::Begin(b, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), 20, "sbtn", id,
                   "15");
        Sprite(b, 0, 0, w, 20, "mcres:ui_menu_btn.png", "3 3 3 3");
        Sprite(b, 0, 0, w, 20, "mcres:ui_menu_btn_hi.png", "3 3 3 3", "h");
        Txt(b, 0, 6, w, kit::Plain(label), "ctr blab", 0);
        b.End();
    }

}
