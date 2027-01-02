#include "client/systems/player/system/bedrock/vehicle/BoatPaddleSystem.hpp"

#include <cmath>

namespace perlin::movement::vehicle {
    namespace {
        constexpr int32_t kStrokeTicks = 10;

        void row(BoatPaddles::Paddle& paddle, float intent, int32_t tick) {
            if (intent == 0.0f) {
                paddle.force = intent;
                paddle.rowTime = 0.0f;
                return;
            }
            paddle.rowTime += 0.04f;
            const float full = 3.0f * intent;
            if (tick - paddle.strokeStart >= kStrokeTicks) {
                paddle.force = full;
                paddle.strokeStart = tick;
                return;
            }
            const float strength = std::fabs(full) + -0.1f;
            const float eased = 0.0f > strength ? 0.0f : strength;
            paddle.force = 0.0f > intent ? -eased : eased;
        }
    }

    void rowBoats(Query<ReadWrite<BoatPaddles>, Read<RiderInput>> boats) {
        for (const auto [boat, paddles, rider] : boats.each()) {
            const float side = -rider.strafe;
            const float ahead = 1.0f < rider.forward ? 1.0f : rider.forward > -1.0f ? rider.forward : -1.0f;
            float length = std::sqrt(ahead * ahead + side * side);
            if (0.0f > ahead) {
                length = length * -0.15f;
            }
            const float turn = ahead < 0.0f ? -side : side;
            const float left = 1.0f < turn ? 0.0f : 0.0f < turn ? 1.0f - turn : 1.0f;
            const float right = 0.0f < turn ? 1.0f : -1.0f < turn ? turn + 1.0f : 1.0f;
            row(paddles.left, length * left, paddles.tick);
            row(paddles.right, length * right, paddles.tick);
            ++paddles.tick;
        }
    }
}
