#pragma once
#include "client/ui/Hud.hpp"

#include "client/ui/GuiScale.hpp"

namespace perlin::ui {
    struct GuiViewport {
        int scale = 1;
        int w = 0, h = 0;
        float ToGui(float px) const {
            return px / static_cast<float>(scale);
        }
    };

    inline GuiViewport OverlayViewport(const Hud& hud, int fbW, int fbH) {
        GuiViewport v;
        v.scale = hud.OverlayScale();
        v.w = ScaledGuiExtent(fbW, v.scale);
        v.h = ScaledGuiExtent(fbH, v.scale);
        return v;
    }
}
