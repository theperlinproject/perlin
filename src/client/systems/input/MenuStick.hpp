#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

namespace perlin::input {
    // The left stick in a menu, in seconds and GUI units.
    class MenuPointer {
    public:
        struct Travel {
            float x = 0, y = 0;
        };

        // The pointer speeds up while the stick is held.
        Travel move(float x, float y, float sensitivity, float seconds) {
            if ((x == 0.0f && y == 0.0f) || sensitivity < kLeastSensitivity) {
                held = 0.0f;
                return {};
            }
            held += seconds;
            const float reach = std::min(1.0f, held * sensitivity / kRampSeconds);
            const float way = kUnitsPerSecond * sensitivity * reach * seconds;
            return {x * std::fabs(x) * way, y * std::fabs(y) * way};
        }

    private:
        static constexpr float kUnitsPerSecond = 260.0f, kRampSeconds = 0.5f, kLeastSensitivity = 0.01f;
        float held = 0.0f;
    };

    enum class MenuStep { Up, Down, Left, Right };

    // Without a pointer, the stick goes from one thing to the next.
    class MenuSteps {
    public:
        std::optional<MenuStep> update(float x, float y, float seconds) {
            const bool sideways = std::fabs(x) >= std::fabs(y);
            const float push = sideways ? x : y;
            if (std::fabs(push) < kFirstPush) {
                last.reset();
                return std::nullopt;
            }
            const MenuStep step = sideways ? (push < 0 ? MenuStep::Left : MenuStep::Right)
                                           : (push < 0 ? MenuStep::Up : MenuStep::Down);
            if (last != step) {
                last = step;
                wait = kFirstWait;
                return step;
            }
            wait = std::max(0.0f, wait - seconds);
            if (wait > 0.0f || std::fabs(push) < kRepeatPush)
                return std::nullopt;
            wait = kNextWait;
            return step;
        }

    private:
        static constexpr float kFirstPush = 0.3f, kRepeatPush = 0.8f;
        static constexpr float kFirstWait = 0.25f, kNextWait = 0.066f;
        std::optional<MenuStep> last;
        float wait = 0.0f;
    };
}
