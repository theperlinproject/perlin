#pragma once
#include "client/systems/bindings/UiArea.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace perlin {
    // How much of the screen the interface uses, away from rounded corners and the camera. The game keeps
    // the same four numbers. Its sliders stop at 90 %, which is less than the corners of most phones.
    struct SafeArea {
        static constexpr float kLeast = 0.8f;

        float width = 1, height = 1; // parts of the screen
        float right = 0, down = 0;   // how far it stands from the middle, at most what is left over
        bool chosen = false;

        static float Part(float slider) {
            return kLeast + (1 - kLeast) * std::clamp(slider, 0.0f, 1.0f);
        }
        static float Slider(float part) {
            return std::clamp((part - kLeast) / (1 - kLeast), 0.0f, 1.0f);
        }
        // The middle of a position slider is no shift at all, as when there is no room to move.
        static float Shift(float part, float slider) {
            return (1 - part) * (std::clamp(slider, 0.0f, 1.0f) * 2 - 1);
        }
        static float ShiftSlider(float part, float shift) {
            const float room = 1 - part;
            return room > 0 ? std::clamp((shift + room) / (2 * room), 0.0f, 1.0f) : 0.5f;
        }

        // Values from a file can be anything.
        SafeArea Checked() const {
            const auto part = [](float v) {
                return std::isfinite(v) ? std::clamp(v, kLeast, 1.0f) : 1.0f;
            };
            const auto shift = [](float v, float room) {
                return std::isfinite(v) ? std::clamp(v, -room, room) : 0.0f;
            };
            SafeArea out{part(width), part(height), 0, 0, chosen};
            out.right = shift(right, 1 - out.width);
            out.down = shift(down, 1 - out.height);
            return out;
        }

        // What the device says about its edges, in pixels. Both sides get the wider one.
        static SafeArea FromEdges(float left, float top, float rightEdge, float bottom, int w, int h) {
            SafeArea out;
            if (w > 0)
                out.width = 1 - 2 * std::max(left, rightEdge) / static_cast<float>(w);
            if (h > 0)
                out.height = 1 - 2 * std::max(top, bottom) / static_cast<float>(h);
            return out.Checked();
        }

        UiArea In(int w, int h) const {
            const auto place = [](float part, float shift, int size) {
                const int first =
                    static_cast<int>(std::lround((1 - part + shift) * 0.5f * static_cast<float>(size)));
                const int last =
                    size -
                    static_cast<int>(std::lround((1 - part - shift) * 0.5f * static_cast<float>(size)));
                return std::pair{static_cast<uint16_t>(first),
                                 static_cast<uint16_t>(std::max(1, last - first))};
            };
            const auto [x, areaW] = place(width, right, w);
            const auto [y, areaH] = place(height, down, h);
            return {x, y, areaW, areaH};
        }

        bool operator==(const SafeArea&) const = default;
    };
}
