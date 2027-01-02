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

        ui::SceneDoc Draw(const SafeArea& area) const;
        // The slider under the pointer or -1, and what its knob would show there.
        int RowAt(float x, float y) const;
        float ValueAt(float x) const;

        static constexpr const char* kConfirm = "safe_area_ok";

    private:
        static constexpr int kDialogW = 232, kFrame = 11, kTop = 23, kBottom = 42, kStep = 22;
        int guiW, guiH;
        bool explains; // there is room for a sentence below the sliders
        int x, y, height;

        int RowX() const {
            return x + kFrame;
        }
        int RowY(int row) const {
            return y + kTop + 4 + row * kStep;
        }
        static constexpr int RowWidth() {
            return kDialogW - 2 * kFrame;
        }
    };
}
