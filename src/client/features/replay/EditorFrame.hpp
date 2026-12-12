#pragma once
#include "client/features/replay/Studio.hpp"
#include "client/ui/ReplayControls.hpp"

namespace perlin::replay {
    constexpr double kSpeedSteps[] = {0.1, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0};
    constexpr int kSpeedStepCount = static_cast<int>(std::size(kSpeedSteps));

    struct Studio::EditorFrame {
        ui::Hud& hud;
        int fbW, fbH;
        std::chrono::steady_clock::time_point now;
        int scale;
        int guiW, guiH;
        ui::EditorLayout lay;
        double dur;
        double t;
        bool shift;
        ui::EditorModel model;
        ui::EditorBuilt built;
        float mx = -1.0f, my = -1.0f;
        bool captured = false, down = false;
        bool inMenu = false, inDock = false, inSide = false;
    };

}
