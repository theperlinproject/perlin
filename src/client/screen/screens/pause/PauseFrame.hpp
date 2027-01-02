#pragma once

#include "client/screen/screens/ScreenInternal.hpp"

namespace perlin::screen {

    ui::McFont& PackMenuFont();
    void SubmitPackOverlay(ui::Hud& hud, const ui::SceneDoc& doc, const char* label);

    struct PauseFrame {
        ui::Hud& hud;
        GameSession* live;
        int fbW, fbH;
        std::chrono::steady_clock::time_point now;
        bool preview;
        float scale; // framebuffer pixels per GUI unit
        int guiW, guiH;
        float mx, my;
        bool down, clickReady;
    };
}
