#pragma once

#include "client/systems/hud/HotbarScale.hpp"
#include <algorithm>
#include <cmath>

namespace perlin::ui {
    constexpr int ScaledGuiExtent(int pixels, int scale) {
        const int divisor = std::max(1, scale);
        return pixels > 0 ? pixels / divisor + (pixels % divisor != 0) : 0;
    }

    // GUI units that cover this many pixels. The slack keeps 1280 / 2.5 at 512.
    inline int GuiExtent(int pixels, float unit) {
        return std::max(0, static_cast<int>(std::ceil(static_cast<float>(pixels) / unit - 1e-3f)));
    }

    struct PaperDollPlacement {
        float centerX, feetY, pixelsPerBlock;
    };

    // Anchor the feet in framebuffer space. Changing pose or arm span must
    // never reposition the HUD preview. Inventory models use their own layout.
    inline PaperDollPlacement PlacePaperDoll(int guiW, int guiH, float scale, float option, float x = 0.f,
                                             float y = 0.f) {
        const float width = std::max(0, guiW) * scale;
        const float height = std::max(0, guiH) * scale;
        const float pad = std::min({3.f * scale, width * .1f, height * .1f});
        const float block = std::min({14.85f * std::clamp(option, .5f, 2.5f) * scale,
                                      (width - 2 * pad) / 1.2f, (height - 2 * pad) / 2.05f});
        const float side = pad + .6f * block;
        const float top = pad + 2.05f * block;
        return {side + std::max(0.f, width - 2 * side) * std::clamp(x, 0.f, 1.f),
                top + std::max(0.f, height - pad - top) * std::clamp(y, 0.f, 1.f), block};
    }

    // Whether the doll stands where a chat of this size in the top left corner is drawn.
    inline bool PaperDollMeetsTopChat(int guiW, int guiH, float option, float x, float y, float chatW,
                                      float chatH) {
        const auto doll = PlacePaperDoll(guiW, guiH, 1, option, x, y);
        return doll.centerX - .6f * doll.pixelsPerBlock < chatW &&
               doll.feetY - 2.05f * doll.pixelsPerBlock < chatH;
    }

    inline int JavaGuiScale(int framebufferW, int framebufferH, int option) {
        int scale = 1;
        while ((option <= 0 || scale != option) && framebufferW / (scale + 1) >= 320 &&
               framebufferH / (scale + 1) >= 240)
            scale++;
        return std::max(1, scale);
    }

    struct GuiScaling {
        int raster = 1;    // the whole scale that text and pictures are laid out for
        float unit = 1.0f; // framebuffer pixels per GUI unit
    };

    // An exact scale goes between the whole steps. It stops where the smallest menu would no longer fit.
    inline GuiScaling ResolveGuiScale(int framebufferW, int framebufferH, int option, float exact) {
        if (!(exact > 0.0f)) {
            const int scale = JavaGuiScale(framebufferW, framebufferH, option);
            return {scale, static_cast<float>(scale)};
        }
        const float room = std::max(1.0f, std::min(static_cast<float>(framebufferW) / 320.0f,
                                                   static_cast<float>(framebufferH) / 240.0f));
        const float unit = std::min(std::max(exact, 0.5f), room);
        return {std::max(1, static_cast<int>(std::ceil(unit))), unit};
    }
}
