#include "client/systems/player/PlayerFov.hpp"

#include <algorithm>
#include <cmath>

namespace perlin {
    float MovementFovTarget(float movementSpeed, float walkSpeed, bool flying, int slownessAmplifier) {
        if (!std::isfinite(movementSpeed) || !std::isfinite(walkSpeed) || walkSpeed <= 0.0f)
            return 1.0f;
        float movement;
        if (slownessAmplifier >= 0) {
            movement = std::max(0.01f, 1.0f + static_cast<float>(slownessAmplifier) * -0.1f);
        } else {
            movement = movementSpeed / walkSpeed;
            movement *= 1.2f;
            movement += 1.0f;
            movement *= 0.5f;
        }
        const float target = (flying ? 1.1f : 1.0f) * movement;
        return std::isfinite(target) ? target : 1.0f;
    }

    float JavaMovementFovTarget(float movementSpeed, float walkSpeed, bool flying, int bowUseTicks,
                                bool firstPersonScope, float effectScale) {
        float target = flying ? 1.1f : 1.0f;
        if (std::isfinite(movementSpeed) && std::isfinite(walkSpeed) && walkSpeed > 0.0f)
            target *= (movementSpeed / walkSpeed + 1.0f) / 2.0f;
        if (bowUseTicks >= 0) {
            const float pull = std::min(static_cast<float>(bowUseTicks) / 20.0f, 1.0f);
            target *= 1.0f - pull * pull * 0.15f;
        } else if (firstPersonScope) {
            // Scope is an intentional zoom, independent of the accessibility toggle.
            return 0.1f;
        }
        if (!std::isfinite(target))
            target = 1.0f;
        if (!std::isfinite(effectScale))
            effectScale = 1.0f;
        return 1.0f + std::clamp(effectScale, 0.0f, 1.0f) * (target - 1.0f);
    }

    float JavaFluidFovFactor(bool inWaterOrLava, bool effects) {
        return inWaterOrLava && effects ? 0.85714287f : 1.0f;
    }

    void PlayerFov::Tick(float target) {
        previous = current;
        if (!std::isfinite(target))
            target = 1.0f;
        current = std::clamp(current + (target - current) * 0.5f, 0.1f, 1.5f);
    }

    float PlayerFov::Sample(float partialTick) const {
        if (partialTick <= 0.0f)
            return previous;
        if (partialTick >= 1.0f)
            return current;
        return previous + (current - previous) * partialTick;
    }
}
