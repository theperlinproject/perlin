#pragma once
#include "client/systems/config/SafeArea.hpp"
#include "client/ui/Scene.hpp"

#include <array>
#include <string>

namespace perlin::screen::safe_area {
    enum Row { Both, Width, Height, Right, Down, RowCount };

    // Where each slider stands, from 0 to 1.
    float Value(const SafeArea& area, int row);
    // A new size puts the picture back to the middle, as in the game.
    void Set(SafeArea& area, int row, float value);

    // The sliders, and a mark in each corner of the area.
    struct Page {
        Page(int guiW, int guiH);

        // `hover` is the row under the pointer, `held` the one whose knob is being moved, -1 for none.
        ui::SceneDoc Draw(const SafeArea& area, int hover = -1, int held = -1) const;
        // The slider under the pointer or -1, and what its knob would show there.
        int RowAt(float x, float y) const;
        float ValueAt(float x) const;
        // Where the middle of the knob is.
        float KnobX(float value) const;

        static constexpr const char* kConfirm = "safe_area_ok";
        static constexpr const char* kCorner = "safe_area_corner";

    private:
        static constexpr int kPad = 12, kKnob = 12;
        int guiW, guiH;
        bool explains; // there is room for the sentence under the heading
        int step;      // from one slider to the next
        int x, y, width, height;

        int RowX() const {
            return x + kPad;
        }
        int RowY(int row) const;
        int RowWidth() const {
            return width - 2 * kPad;
        }
    };
}
