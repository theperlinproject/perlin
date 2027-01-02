#include "SafeAreaPage.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/ui/PanelText.hpp"
#include "client/ui/SceneKit.hpp"

#include <algorithm>
#include <cstdio>

namespace perlin::screen::safe_area {
    namespace {
        constexpr int kSliderHeight = 20;
        constexpr int kKnobCentre = 5, kKnobTravel = 10; // see ui::kit::Slider
        constexpr float kMark = 19;

        std::string Shown(const SafeArea& area, int row) {
            const float values[RowCount] = {std::min(area.width, area.height), area.width, area.height,
                                            area.right, area.down};
            char text[16];
            std::snprintf(text, sizeof text, "%.1f", static_cast<double>(values[row]) * 100);
            const std::string shown = text;
            return shown == "-0.0" ? "0.0" : shown;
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
        const int rows = kTop + 4 + RowCount * kStep + kBottom;
        constexpr int sentence = 24;
        explains = rows + sentence + 8 <= guiH;
        height = rows + (explains ? sentence : 0);
        x = (guiW - kDialogW) / 2;
        y = std::max(0, (guiH - height) / 2);
    }

    int Page::RowAt(float px, float py) const {
        if (px < static_cast<float>(RowX()) || px >= static_cast<float>(RowX() + RowWidth()))
            return -1;
        for (int row = 0; row < RowCount; ++row)
            if (py >= static_cast<float>(RowY(row)) && py < static_cast<float>(RowY(row) + kSliderHeight))
                return row;
        return -1;
    }

    float Page::ValueAt(float px) const {
        return std::clamp((px - static_cast<float>(RowX() + kKnobCentre)) /
                              static_cast<float>(RowWidth() - kKnobTravel),
                          0.0f, 1.0f);
    }

    ui::SceneDoc Page::Draw(const SafeArea& area) const {
        namespace kit = ui::kit;
        ui::SceneDoc doc;
        doc.scene.theme = ui::Theme::Options;
        ui::SceneBuilder b(doc.scene.nodes);
        const float w = static_cast<float>(guiW), h = static_cast<float>(guiH);
        kit::Dim(b, w, h, 90);

        const float left = (1 - area.width + area.right) * 0.5f * w;
        const float right = w - (1 - area.width - area.right) * 0.5f * w - kMark;
        const float top = (1 - area.height + area.down) * 0.5f * h;
        const float bottom = h - (1 - area.height - area.down) * 0.5f * h - kMark;
        kit::Image(b, left, top, kMark, kMark, "textures/ui/photo_corner_tl", "3");
        kit::Image(b, right, top, kMark, kMark, "textures/ui/photo_corner_tr", "3");
        kit::Image(b, left, bottom, kMark, kMark, "textures/ui/photo_corner_bl", "3");
        kit::Image(b, right, bottom, kMark, kMark, "textures/ui/photo_corner_br", "3");

        const float dx = static_cast<float>(x), dy = static_cast<float>(y);
        // The middle of the frame is open. The darker ground keeps the text readable on a bright sky.
        kit::Rect(b, dx + 8, dy + kTop, kDialogW - 16, static_cast<float>(height - kTop - kBottom),
                  "#00000080", "3");
        auto& frame = kit::Image(b, dx, dy, kDialogW, static_cast<float>(height),
                                 "textures/ui/dialog_background_hollow_2", "4");
        frame.nine = "8 23 8 42";

        const auto text = [&](int ty, const std::string& value, const char* color, const char* family) {
            auto& line = kit::Label(b, dx + 8, dy + static_cast<float>(ty), kDialogW - 16, "ctr",
                                    kit::Plain(value, color), "6");
            line.family = family;
            line.h = 11;
        };
        text(9,
             ui::panel_text::Fit(i18n::TrOr("options.safeZone.title", "Change Screen Safe Area"),
                                 kDialogW - 20),
             "#4c4c4c", "minecraft");
        for (int row = 0; row < RowCount; ++row) {
            char id[16];
            std::snprintf(id, sizeof id, "safe_area_%d", row);
            kit::Slider(b, id, static_cast<float>(RowX()), static_cast<float>(RowY(row)),
                        static_cast<float>(RowWidth()),
                        kit::Plain(ui::panel_text::Fit(Name(row) + ": " + Shown(area, row), RowWidth() - 8)),
                        Value(area, row));
        }
        if (explains) {
            auto& note = kit::Label(
                b, dx + kFrame, static_cast<float>(RowY(RowCount)) + 1, static_cast<float>(RowWidth()), "ctr",
                kit::Plain(i18n::TrOr("options.safeZone.description",
                                      "Move the sliders until the corners are on your screen")),
                "6");
            note.family = "minecraft-shadow";
            note.h = 22;
        }
        kit::Button(b, kConfirm, dx + 7, dy + static_cast<float>(height - 7 - 24), kDialogW - 14,
                    kit::Plain(i18n::TrOr("gui.confirm", "Confirm")));
        return doc;
    }
}
