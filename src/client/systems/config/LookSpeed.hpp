#pragma once
#include <algorithm>
#include <cmath>

// How far the camera turns, with the numbers of Bedrock. A slider goes from 0 to 1.
namespace perlin::look {
    // Above 1 the camera is faster than the game allows. Old settings may ask for that.
    inline constexpr float kFastest = 1.6f;
    inline constexpr float kGamepadPitch = 0.7f;
    inline constexpr float kMoveDeadzone = 7849.0f / 32767.0f;
    inline constexpr float kLookDeadzone = 13033.0f / 32767.0f;

    namespace detail {
        inline constexpr float kMousePerWidth = 2880.0f;
        inline constexpr float kStickPerSecond = 1296.0f;
        inline float Cubed(float slider, float lowest) {
            const float f = slider * 0.6f + lowest;
            return f * f * f;
        }
        inline float SliderOf(float cubed, float lowest) {
            return std::clamp((std::cbrt(cubed) - lowest) / 0.6f, 0.0f, kFastest);
        }
    }

    // Degrees for one count of the mouse. A wider window turns less for the same hand movement.
    inline float MouseStep(float slider, float windowWidth) {
        return detail::kMousePerWidth * detail::Cubed(slider, 0.15f) / windowWidth;
    }
    inline float MouseSlider(float step, float windowWidth) {
        return detail::SliderOf(step * windowWidth / detail::kMousePerWidth, 0.15f);
    }
    // Java turns by the same angle in every window.
    inline float JavaMouseStep(float slider) {
        return 1.2f * detail::Cubed(slider, 0.2f);
    }
    // Degrees per second with the stick held all the way.
    inline float StickSpeed(float slider) {
        return detail::kStickPerSecond * detail::Cubed(slider, 0.15f);
    }
    inline float StickSlider(float degreesPerSecond) {
        return detail::SliderOf(degreesPerSecond / detail::kStickPerSecond, 0.15f);
    }

    struct Stick {
        float x = 0, y = 0;
    };
    inline float AxisPastDeadzone(float value, float deadzone) {
        const float size = std::fabs(value);
        return size <= deadzone ? 0.0f : std::copysign((size - deadzone) / (1.0f - deadzone), value);
    }
    // Measured from the middle of the stick, so the direction of the push stays as it is.
    inline Stick StickPastDeadzone(Stick stick, float deadzone) {
        const float length = std::hypot(stick.x, stick.y);
        if (length <= deadzone)
            return {};
        const float scale = (length - deadzone) / (1.0f - deadzone) / length;
        return {stick.x * scale, stick.y * scale};
    }
}
