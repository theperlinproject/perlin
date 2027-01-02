#include "SafeAreaPage.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/ui/PanelParts.hpp"
#include "client/ui/PanelText.hpp"
#include "client/ui/SceneKit.hpp"

#include <algorithm>
#include <cstdio>

namespace perlin::screen::safe_area {
    namespace {
        constexpr int kHeading = 28, kSentence = 24, kFooter = 32;

        std::string Shown(const SafeArea& area, int row) {
            const float values[RowCount] = {std::min(area.width, area.height), area.width, area.height,
                                            area.right, area.down};
            char text[16];
            std::snprintf(text, sizeof text, "%.1f%%", static_cast<double>(values[row]) * 100);
            const std::string shown = text;
            return shown == "-0.0%" ? "0.0%" : shown;
        }

        std::string Name(int row) {
            switch (row) {
            case Both:
                return i18n::TrOr("options.safeZone", "Safe Area");
            case Width:
                return i18n::TrOr("options.safeZoneX", "Horizontal Safe Area");
            case Height:
                return i18n::TrOr("options.safeZoneY", "Vertical Safe Area");
            case Right:
                return i18n::TrOr("options.screenPositionX", "Horizontal Screen Position");
            default:
                return i18n::TrOr("options.screenPositionY", "Vertical Screen Position");
            }
        }
    }

    namespace {
        // Two bars that meet in the corner (x, y) and point to the middle of the screen.
        void Corner(ui::SceneBuilder& b, float x, float y, float right, float down) {
            constexpr float size = 18, thick = 4;
            const auto bar = [&](float w, float h, float inset, const char* color, const char* id) {
                const float left = right > 0 ? x : x - w, top = down > 0 ? y : y - h;
                ui::kit::Rect(b, left + inset, top + inset, w - 2 * inset, h - 2 * inset, color, "auto", {},
                              id);
            };
            bar(size, thick, 0, "#08090b", Page::kCorner);
            bar(thick, size, 0, "#08090b", "");
            bar(size, thick, 1, "#ffffff", "");
            bar(thick, size, 1, "#ffffff", "");
        }
    }

    float Value(const SafeArea& area, int row) {
        switch (row) {
        case Both:
            return SafeArea::Slider(std::min(area.width, area.height));
        case Width:
            return SafeArea::Slider(area.width);
        case Height:
            return SafeArea::Slider(area.height);
        case Right:
            return SafeArea::ShiftSlider(area.width, area.right);
        default:
            return SafeArea::ShiftSlider(area.height, area.down);
        }
    }

    void Set(SafeArea& area, int row, float value) {
        if (row == Both || row == Width) {
            area.width = SafeArea::Part(value);
            area.right = 0;
        }
        if (row == Both || row == Height) {
            area.height = SafeArea::Part(value);
            area.down = 0;
        }
        if (row == Right)
            area.right = SafeArea::Shift(area.width, value);
        if (row == Down)
            area.down = SafeArea::Shift(area.height, value);
    }

    Page::Page(int guiW, int guiH) : guiW(guiW), guiH(guiH) {
        step = std::clamp((guiH - kHeading - kFooter) / RowCount, 20, 26);
        const int rows = kHeading + RowCount * step + kFooter;
        explains = rows + kSentence + 8 <= guiH;
        width = std::min(264, guiW - 8);
        height = rows + (explains ? kSentence : 0);
        x = (guiW - width) / 2;
        y = std::max(0, (guiH - height) / 2);
    }

    int Page::RowY(int row) const {
        return y + kHeading + (explains ? kSentence : 0) + row * step;
    }

    int Page::RowAt(float px, float py) const {
        if (px < static_cast<float>(x) || px >= static_cast<float>(x + width))
            return -1;
        for (int row = 0; row < RowCount; ++row)
            if (py >= static_cast<float>(RowY(row)) && py < static_cast<float>(RowY(row) + step))
                return row;
        return -1;
    }

    float Page::ValueAt(float px) const {
        return std::clamp((px - static_cast<float>(RowX()) - kKnob * 0.5f) /
                              static_cast<float>(RowWidth() - kKnob),
                          0.0f, 1.0f);
    }

    float Page::KnobX(float value) const {
        return static_cast<float>(RowX()) + kKnob * 0.5f + value * static_cast<float>(RowWidth() - kKnob);
    }

    ui::SceneDoc Page::Draw(const SafeArea& area, int hover, int held) const {
        namespace kit = ui::kit;
        namespace parts = ui::panel_parts;
        using ui::panel_text::Text;
        ui::SceneDoc doc;
        doc.scene.theme = ui::Theme::Options;
        ui::SceneBuilder b(doc.scene.nodes);
        const float w = static_cast<float>(guiW), h = static_cast<float>(guiH);
        kit::Dim(b, w, h, 122);

        const float left = (1 - area.width + area.right) * 0.5f * w;
        const float right = w - (1 - area.width - area.right) * 0.5f * w;
        const float top = (1 - area.height + area.down) * 0.5f * h;
        const float bottom = h - (1 - area.height - area.down) * 0.5f * h;
        Corner(b, left, top, 1, 1);
        Corner(b, right, top, -1, 1);
        Corner(b, left, bottom, 1, -1);
        Corner(b, right, bottom, -1, -1);

        // The frame, the heading and the controls of the settings.
        const float dx = static_cast<float>(x), dy = static_cast<float>(y);
        const float dw = static_cast<float>(width), dh = static_cast<float>(height);
        kit::Rect(b, dx, dy, dw, dh, "#08090b");
        kit::Rect(b, dx + 1, dy + 1, dw - 2, dh - 2, "#414349");
        kit::Rect(b, dx + 2, dy + 2, dw - 4, dh - 4, "#181a20");
        Text(b, RowX(), y + 12, RowWidth(), i18n::TrOr("options.safeZone.title", "Change Screen Safe Area"),
             "#ffffff", true);
        if (explains) {
            auto& note = kit::Label(b, static_cast<float>(RowX()), dy + kHeading - 2,
                                    static_cast<float>(RowWidth()), "",
                                    kit::Plain(i18n::TrOr("options.safeZone.description",
                                                          "Move the sliders until you see every corner"),
                                               "#b2b6bd"));
            note.family = "minecraft-shadow";
            note.h = 22;
        }
        constexpr int value = 44;
        for (int row = 0; row < RowCount; ++row) {
            const int ry = RowY(row);
            const bool lit = row == held || (held < 0 && row == hover);
            if (lit)
                kit::Rect(b, dx + 6, static_cast<float>(ry), dw - 12, static_cast<float>(step), "#2a2d33");
            Text(b, RowX(), ry + 3, RowWidth() - value, Name(row));
            Text(b, RowX() + RowWidth() - value, ry + 3, value, Shown(area, row), "#dfe1e6", false, true);
            const float knob = KnobX(Value(area, row)) - kKnob * 0.5f;
            const float line = static_cast<float>(ry + 13);
            parts::Track(b, static_cast<float>(RowX()), line + 3, static_cast<float>(RowWidth()),
                         knob - static_cast<float>(RowX()));
            parts::Cap(b, knob, line, kKnob, lit, row == held);
        }
        kit::Button(b, kConfirm, static_cast<float>(RowX()), dy + dh - 26, static_cast<float>(RowWidth()),
                    kit::Plain(i18n::TrOr("gui.confirm", "Confirm")));
        return doc;
    }
}
