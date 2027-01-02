#pragma once
#include <cstdint>

namespace perlin {
    // The rectangle of the framebuffer that the interface is laid out in, in pixels.
    struct UiArea {
        uint16_t x = 0, y = 0, w = 0, h = 0;
        bool operator==(const UiArea&) const = default;
    };
}
