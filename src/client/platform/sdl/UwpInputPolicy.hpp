#pragma once
#include "client/platform/sdl/DisplayMetrics.hpp"
namespace perlin::uwp {
    constexpr bool WantsRelative(bool requested, bool active, bool text, bool touch) {
        return requested && active && !text && !touch;
    }
    constexpr bool LogicalCaptured(bool wanted, bool actual, bool controller, bool touch, bool active) {
        return active && (touch || (wanted && (actual || controller)));
    }
    constexpr float PixelCoordinate(float value, int logical, int pixels) {
        return display::PixelCoordinate(value, logical, pixels);
    }
}
