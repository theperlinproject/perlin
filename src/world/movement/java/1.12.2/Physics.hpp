#pragma once
#include "world/movement/java/1.8.9/Physics.hpp"

namespace perlin::physics::java1122 {
    using java189::Controls;
    constexpr float kSneakHeight = 1.65f;
    constexpr float kElytraHeight = .6f;
    constexpr float kSleepingHeight = .2f;

    // 1.12.2 EntityPlayerSP no longer expires sprinting after 600 ticks.
    inline bool UpdateSprint(bool& sprinting, int& duration, int& tapTicks, bool previousSneak,
                             bool previousForwardHigh, float forward, bool onGround, bool collision,
                             bool sprintKey, bool allowed, bool usingItem, bool blind) {
        duration = 0;
        const bool changed =
            java189::UpdateSprint(sprinting, duration, tapTicks, previousSneak, previousForwardHigh, forward,
                                  onGround, collision, sprintKey, allowed, usingItem, blind);
        duration = 0;
        return changed;
    }
    inline bool CanStartElytra(bool jump, bool previousJump, bool onGround, double motionY, bool flying,
                               bool gliding, bool equipped, int damage) {
        return jump && !previousJump && !onGround && motionY < 0 && !flying && !gliding && equipped &&
               damage >= 0 && damage < 431; // 432 durability; usable while damage < maxDamage - 1
    }
    inline float EyeHeight(const State& s, bool sneak, bool asleep, bool gliding) {
        if (asleep)
            return .2f;
        if (sneak || s.collisionHeight == kSneakHeight)
            return 1.62f - .08f;
        if (gliding || s.collisionHeight == kElytraHeight)
            return .4f;
        return 1.62f;
    }
    template <class W>
    inline bool ResizePose(State& s, const W& world, bool sneak, bool asleep, bool gliding) {
        const float height = gliding  ? kElytraHeight
                             : asleep ? kSleepingHeight
                             : sneak  ? kSneakHeight
                                      : float(java189::kHeight);
        const float width = asleep && !gliding ? .2f : .6f;
        const auto old = java189::Body(s);
        if (s.collisionHeight == height && s.hasBox)
            return true;
        // The reference tests a candidate anchored at the old box's minimum;
        // the actual size setter then centers it on the current player position.
        const Box candidate{old.x0, old.y0, old.z0, old.x0 + width, old.y0 + height, old.z0 + width};
        if (java189::AnyCollision(world, candidate))
            return false;
        const double half = double(width) / 2;
        s.box = {s.x - half, s.y, s.z - half, s.x + half, s.y + height, s.z + half};
        s.hasBox = true;
        s.collisionHeight = height;
        return true;
    }
    // EntityFireworkRocket.onUpdate, driven by the server attachment metadata.
    inline void BoostAttachedRockets(State& s, float pitchDegrees, size_t count) {
        if (!s.gliding)
            return;
        const float pitch = pitchDegrees * 0.017453292f;
        const float yaw = -s.yaw * 0.017453292f - std::numbers::pi_v<float>;
        const float cp = -java189::JavaCos(-pitch);
        const double x = java189::JavaSin(yaw) * cp, y = java189::JavaSin(-pitch),
                     z = java189::JavaCos(yaw) * cp;
        for (size_t i = 0; i < count; ++i) {
            s.vx += x * .1 + (x * 1.5 - s.vx) * .5;
            s.vy += y * .1 + (y * 1.5 - s.vy) * .5;
            s.vz += z * .1 + (z * 1.5 - s.vz) * .5;
        }
    }
    template <class W>
    inline bool Tick(State& s, const Controls& c, const W& world, float pitch, bool gliding, int levitation) {
        java189::TravelRules rules;
        rules.motionEpsilon = .003;
        rules.ledgeDepth = java189::kStep;
        rules.variablePose = true;
        rules.modernYaw = true;
        rules.elytra = gliding;
        rules.pitch = pitch;
        rules.levitation = levitation;
        const bool jumped = java189::Tick(s, c, world, rules);
        ResizePose(s, world, c.sneak, false, gliding);
        return jumped;
    }
}
