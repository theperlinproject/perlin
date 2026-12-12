#pragma once

namespace perlin {
    float MovementFovTarget(float movementSpeed, float walkSpeed, bool flying, int slownessAmplifier = -1);

    // Java 26.3 AbstractClientPlayer.getFieldOfViewModifier. The speed is the
    // already predicted attribute, including sprint/status modifiers exactly once.
    float JavaMovementFovTarget(float movementSpeed, float walkSpeed, bool flying, int bowUseTicks = -1,
                                bool firstPersonScope = false, float effectScale = 1.0f);
    float JavaFluidFovFactor(bool inWaterOrLava, bool effects);

    class PlayerFov {
    public:
        void Tick(float target);
        void Reset() {
            previous = current = 1.0f;
        }
        float Sample(float partialTick) const;

    private:
        float previous = 1.0f;
        float current = 1.0f;
    };
}
