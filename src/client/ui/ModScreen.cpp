#include "client/ui/ModScreen.hpp"
#include "client/ui/ModCardLayout.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/ui/draw/Text.hpp"
#include <algorithm>
#include "client/ui/Scrollbar.hpp"
#include <cmath>

namespace perlin::ui {
    // Implemented by TextEdit; keep the pure scene builder independent of input drivers.
    std::vector<SceneRun> TextFieldRuns(const std::string& value, bool caretOn);
    namespace {
        SceneDoc MenuDoc(const std::string& dimClass, int guiW, int guiH) {
            SceneDoc doc;
            doc.scene.theme = Theme::Menu;
            const int alpha = dimClass == "dim70"    ? 70
                              : dimClass == "dim140" ? 140
                              : dimClass == "dim150" ? 150
                                                     : 0;
            if (alpha > 0) {
                SceneBuilder b(doc.scene.nodes);
                kit::Dim(b, static_cast<float>(guiW), static_cast<float>(guiH), alpha);
            }
            return doc;
        }

        SceneNode& Btn(SceneBuilder& b, const std::string& id, float x, float y, float w,
                       const std::string& label, bool off) {
            auto& n = kit::Button(b, id, x, y, w, kit::Plain(label), off);
            n.cls += " ellipsis";
            return n;
        }

        SceneNode& Text(SceneBuilder& b, float x, float y, float w, const std::string& text, const char* cls,
                        const char* color = nullptr, bool center = false) {
            std::string classes = std::string("t clip") + (*cls ? std::string(" ") + cls : std::string()) +
                                  (center ? " c" : "");
            return kit::Label(b, x, y, w, classes, kit::Formatted(text, color ? color : ""));
        }

        void Img(SceneBuilder& b, const std::string& src, float x, float y, float s) {
            if (src.empty())
                kit::Box(b, x, y, s, s, "noicon");
            else
                kit::Image(b, x, y, s, s, src);
        }

        void Bar(SceneBuilder& b, float x, float top, float h, float content, float scroll, float maxScroll) {
            if (maxScroll <= 0.0f)
                return;
            const auto bar = MakeScrollbar(x, top, h, content, scroll, maxScroll);
            kit::Box(b, bar.x, bar.top, bar.w, bar.h, "track");
            kit::Box(b, bar.x, bar.thumbY, bar.w, bar.thumbH, "thumb");
        }

        const char* BadgeColor(int c) {
            return c == 1 ? "#ff5555" : c == 2 ? "#55ff55" : c == 3 ? "#aaaaaa" : "#5555ff";
        }

        float BadgeWidth(const std::string& text) {
            return std::ceil(
                       draw::ExactStringWidth(draw::FaceFromFamily("minecraft", 8, false, false), text)) +
                   8.0f;
        }

        void Badge(SceneBuilder& b, float x, float y, float w, const std::string& text, int color) {
            if (w < 8.0f)
                return;
            kit::Box(b, x, y - 1, w, 11, "badge", {}, "4");
            auto& label = kit::Label(b, x + 3, y, w - 6, "t clip ellipsis c nowrap",
                                     kit::Plain(text, BadgeColor(color)), "5");
            label.h = 9;
        }

        void ModHeader(SceneBuilder& b, float x, float y, float w, const std::string& name,
                       const std::string& badge, int badgeColor) {
            const auto l = PlaceModHeader(x, w, badge.empty() ? 0.0f : BadgeWidth(badge));
            if (l.titleW > 0) {
                auto& title =
                    kit::Label(b, l.titleX, y, l.titleW, "t clip ellipsis nowrap", kit::Formatted(name), "4");
                title.h = 10;
            }
            if (l.badgeW > 0)
                Badge(b, l.badgeX, y, l.badgeW, badge, badgeColor);
        }

        float EstimateWrapHeight(const std::string& text, float width) {
            struct Last {
                std::string text;
                float width = -1, height = 0;
            };
            static thread_local Last last;
            if (last.width != width || last.text != text) {
                last.text = text;
                last.width = width;
                last.height = draw::MeasureWrappedTextHeight(ParseFormatLines(text, ""), width);
            }
            return last.height;
        }
    }

    ModScreenLayout ComputeModScreenLayout(int rows, const ModDetail& detail, int guiW, int guiH) {
        ModScreenLayout l;
        const float w = static_cast<float>(guiW);
        l.leftW = std::floor((w - 24.0f) / 2.0f);
        l.rightX = l.leftX + l.leftW + 8.0f;
        l.rightW = w - l.rightX - 8.0f;
        l.listBottom = static_cast<float>(guiH) - 32.0f;
        l.btnY = static_cast<float>(guiH) - 26.0f;
        l.btnW = std::min(200.0f, w / 2.0f - 8.0f);
        l.openX = w / 2.0f - 4.0f - l.btnW;
        l.doneX = w / 2.0f + 4.0f;
        l.detailBtnY = 58.0f;
        if (detail.valid && detail.hasSettings) {
            l.toggleW = std::floor((l.rightW - 8.0f) / 3.0f);
            l.toggleX = l.rightX;
            l.reloadX = l.rightX + l.toggleW + 4.0f;
            l.reloadW = l.toggleW;
            l.settingsX = l.reloadX + l.reloadW + 4.0f;
            l.settingsW = l.rightX + l.rightW - l.settingsX;
        } else {
            l.toggleW = std::floor((l.rightW - 4.0f) / 2.0f);
            l.toggleX = l.rightX;
            l.reloadX = l.rightX + l.toggleW + 4.0f;
            l.reloadW = l.rightW - l.toggleW - 4.0f;
        }
        l.detailTextTop = 82.0f;
        l.detailTextBottom = l.listBottom;
        l.maxScroll = std::max(0.0f, static_cast<float>(rows) * l.rowH + 4.0f - (l.listBottom - l.listTop));
        if (detail.valid) {
            l.detailContentH = EstimateWrapHeight(detail.body, l.rightW - 20.0f);
            l.maxDetailScroll =
                std::max(0.0f, l.detailContentH + 8.0f - (l.detailTextBottom - l.detailTextTop));
        }
        return l;
    }

    SceneDoc BuildModScreen(const std::vector<ModEntry>& rows, int selected, const ModDetail& detail,
                            const std::string& title, const std::string& search, bool caret,
                            const std::string& showing, const std::string& hint, const std::string& open,
                            const std::string& done, float scroll, float detailScroll, int guiW, int guiH) {
        const ModScreenLayout l = ComputeModScreenLayout(static_cast<int>(rows.size()), detail, guiW, guiH);
        const float listH = l.listBottom - l.listTop;
        SceneDoc doc = MenuDoc("dim140", guiW, guiH);
        SceneBuilder b(doc.scene.nodes);
        Text(b, l.leftX, 6, l.leftW, title, "", nullptr, true);
        kit::Box(b, l.leftX, l.searchY, l.leftW, l.searchH, "searchedge", {}, "3");
        kit::Box(b, l.leftX + 1, l.searchY + 1, l.leftW - 2, l.searchH - 2, "searchfill", {}, "3");
        kit::Label(b, l.leftX + 5, l.searchY + 5, l.leftW - 10, "t clip",
                   search.empty() ? kit::Plain(hint, "#808080") : TextFieldRuns(search, caret), "4");
        Text(b, l.leftX, l.searchY + l.searchH + 6, l.leftW, showing, "");
        kit::Begin(b, l.leftX, l.listTop, l.leftW, listH, "panel");
        for (int i = 0; i < static_cast<int>(rows.size()); i++) {
            const float y = l.RowY(i, scroll) - l.listTop;
            if (y + l.rowH < 0.0f || y > listH)
                continue;
            const ModEntry& e = rows[static_cast<size_t>(i)];
            const float rowW = l.leftW - 2.0f - (l.maxScroll > 0 ? 8.0f : 0.0f);
            if (rowW < 48)
                continue;
            // Each card owns a clipping context, including its icon, title,
            // state badge and two-line description.
            kit::Begin(b, 1, y, rowW, 34, "clip");
            kit::Rect(b, 0, 0, rowW, 34, i == selected ? "#ffffffcf" : "#454545b0");
            kit::Rect(b, 1, 1, rowW - 2, 32, i == selected ? "#26374ae8" : "#181818db");
            kit::Box(b, 0, 0, rowW, 34, "prow", "md" + std::to_string(i));
            Img(b, e.icon, 4, 3, 28);
            ModHeader(b, 37, 3, rowW - 41, e.name, e.badge, e.badgeColor);
            SceneNode& wrap = kit::Label(b, 37, 14, rowW - 41, "wrap clip", kit::Formatted(e.desc), "2");
            wrap.h = 18;
            b.End();
        }
        Bar(b, l.leftW - 6.0f, 0, listH, static_cast<float>(rows.size()) * l.rowH + 4.0f, scroll,
            l.maxScroll);
        b.End();
        if (detail.valid) {
            Img(b, detail.icon, l.rightX, 18, 32);
            ModHeader(b, l.rightX + 36, 20, l.rightW - 38, detail.name, detail.badge, detail.badgeColor);
            kit::Label(b, l.rightX + 36, 31, std::max(1.0f, l.rightW - 38), "t clip ellipsis nowrap g",
                       kit::Formatted(detail.version))
                .h = 10;
            kit::Label(b, l.rightX + 36, 42, std::max(1.0f, l.rightW - 38), "t clip ellipsis nowrap g",
                       kit::Formatted(detail.author))
                .h = 10;
            Btn(b, "mdtoggle", l.toggleX, l.detailBtnY - 1, l.toggleW, detail.toggleLabel, false);
            Btn(b, "mdreload", l.reloadX, l.detailBtnY - 1, l.reloadW, detail.reloadLabel,
                !detail.toggleEnabled);
            if (detail.hasSettings)
                Btn(b, "mdsettings", l.settingsX, l.detailBtnY - 1, l.settingsW, detail.settingsLabel, false);
            const float th = l.detailTextBottom - l.detailTextTop;
            kit::Begin(b, l.rightX, l.detailTextTop, l.rightW, th, "panel");
            SceneNode& body = kit::Label(b, 6, 4.0f - detailScroll, l.rightW - 20.0f, "wrap open clip",
                                         ParseFormatLines(detail.body, ""));
            body.h = std::round(l.detailContentH + 9.0f);
            Bar(b, l.rightW - 6.0f, 0, th, l.detailContentH + 8.0f, detailScroll, l.maxDetailScroll);
            b.End();
        }
        Btn(b, "mdopen", l.openX, l.btnY, l.btnW, open, false);
        Btn(b, "mddone", l.doneX, l.btnY, l.btnW, done, false);
        return doc;
    }

}
