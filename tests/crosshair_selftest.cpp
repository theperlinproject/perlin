#include "client/ui/Crosshair.hpp"

#include "client/systems/resources/TextureLoader.hpp"

#include <cstdio>

int main() {
    using perlin::ui::CrosshairRect;
    const auto standard = CrosshairRect(160.0f, 120.0f, 1);
    const auto scaled = CrosshairRect(160.0f, 120.0f, 3);
    const auto odd = CrosshairRect(160.5f, 120.5f, 2);
    const auto shifted = CrosshairRect(158.75f, 124.25f, 1);
    if (standard.x != 152 || standard.y != 112 || standard.size != 16 ||
        scaled.x != 456 || scaled.y != 336 || scaled.size != 48 ||
        odd.x != 304 || odd.y != 224 || odd.size != 32 ||
        shifted.x != 150 || shifted.y != 116 || shifted.size != 16) {
        std::fputs("Unexpected Bedrock crosshair bounds\n", stderr);
        return 1;
    }
    using namespace perlin::ui;
    const auto hidden = BuildCursorLayers(304, 224, 32, 32, -1);
    const auto empty = BuildCursorLayers(304, 224, 32, 32, 0);
    const auto partial = BuildCursorLayers(304, 224, 32, 32, AttackIndicator(0.6f, false, false));
    const auto ready = BuildCursorLayers(304, 224, 32, 32, AttackIndicator(1.f, true, true));
    if (hidden.count != 1 || empty.count != 2 || partial.count != 3 || partial.quads[1].y != 258 ||
        partial.quads[2].w != 20 || partial.quads[2].u != 0.625f || partial.quads[2].h != 8 ||
        ready.count != 2 || ready.quads[1].h != 32 || AttackIndicator(1.f, true, false) != -1 ||
        AttackIndicator(1.f, false, true) != -1 || AttackIndicator(0.99f, true, true) != 16) {
        std::fputs("Unexpected Java attack indicator bounds or state\n", stderr);
        return 1;
    }

    const auto atlas = CursorAtlas({}, {}, {}, {});
    const perlin::Texture custom{1, 1, {12, 34, 56, 255}};
    const auto overridden = CursorAtlas(custom, {}, custom, {});
    if (atlas.width != 16 || atlas.height != 40 || atlas.pixels[16 * 16 * 4 + 3] != 0 ||
        atlas.pixels[(17 * 16 + 4) * 4 + 3] != 255 || atlas.pixels[(22 * 16 + 5) * 4 + 3] != 255 ||
        overridden.pixels[0] != 12 || overridden.pixels[20 * 16 * 4 + 1] != 34) {
        std::fputs("Unexpected Java cursor sprite pixels\n", stderr);
        return 1;
    }
    return 0;
}
