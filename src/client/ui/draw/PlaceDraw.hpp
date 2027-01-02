#pragma once

#include "client/systems/gfx/RenderContext.hpp"
#include "client/ui/draw/SceneView.hpp"

namespace perlin::ui::draw {
    // Applies a transform in framebuffer pixels to the scissor of a draw, or to the draw and its scissor.
    inline void PlaceScissor(UiDraw& draw, const Affine& transform) {
        if (!draw.scissor)
            return;
        const auto* r = draw.scissorRect;
        const Box at = transform.Bounds({static_cast<float>(r[0]), static_cast<float>(r[1]),
                                         static_cast<float>(r[0] + r[2]), static_cast<float>(r[1] + r[3])});
        const int left = static_cast<int>(std::floor(at.left)), top = static_cast<int>(std::floor(at.top));
        const int right = static_cast<int>(std::ceil(at.right)),
                  bottom = static_cast<int>(std::ceil(at.bottom));
        const int next[4] = {left, top, std::max(0, right - left), std::max(0, bottom - top)};
        std::copy(next, next + 4, draw.scissorRect);
    }

    inline void PlaceDraw(UiDraw& draw, const Affine& transform) {
        (transform * Affine::Load(draw.model)).Store(draw.model);
        PlaceScissor(draw, transform);
    }

    // The same for a transform in GUI pixels.
    inline void PlaceDraw(UiDraw& draw, const ShiftState& view, float scale) {
        Affine at = Affine::Scale(scale, scale) * view.transform * Affine::Scale(1 / scale, 1 / scale);
        // Text stays sharp when it only moves.
        if (at.a == 1 && at.b == 0 && at.c == 0 && at.d == 1) {
            at.e = std::round(at.e);
            at.f = std::round(at.f);
        }
        PlaceDraw(draw, at);
        draw.opacity *= view.alpha;
    }
}
