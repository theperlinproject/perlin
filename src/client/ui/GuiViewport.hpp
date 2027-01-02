#pragma once
#include "client/ui/Hud.hpp"

#include "client/ui/GuiScale.hpp"

namespace perlin::ui {
    struct GuiViewport {
        float scale = 1; // framebuffer pixels per GUI unit
        int w = 0, h = 0;
        float ToGui(float px) const {
            return px / scale;
        }
    };

    inline GuiViewport OverlayViewport(const Hud& hud, int fbW, int fbH) {
        const float unit = hud.Unit();
        return {unit, GuiExtent(fbW, unit), GuiExtent(fbH, unit)};
    }
}
