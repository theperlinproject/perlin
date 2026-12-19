#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>

namespace perlin::hand::spear {
    struct UseTiming {
        float delay = 12.0f;
        float dismount = 50.0f;
        float knockback = 135.0f;
        float damage = 225.0f;
        float forward = 0.38f;
    };

    inline UseTiming Timing(std::string_view item) {
        if (item == "minecraft:wooden_spear")
            return {15, 100, 200, 300, 0.38f};
        if (item == "minecraft:stone_spear")
            return {14, 90, 180, 275, 0.38f};
        if (item == "minecraft:copper_spear")
            return {13, 80, 165, 250, 0.38f};
        if (item == "minecraft:golden_spear")
            return {14, 70, 170, 275, 0.38f};
        if (item == "minecraft:diamond_spear")
            return {10, 60, 130, 200, 0.38f};
        if (item == "minecraft:netherite_spear")
            return {8, 50, 110, 175, 0.38f};
        return {};
    }

    inline int AttackTicks(std::string_view item) {
        if (item == "minecraft:wooden_spear")
            return 13;
        if (item == "minecraft:stone_spear")
            return 15;
        if (item == "minecraft:copper_spear")
            return 17;
        if (item == "minecraft:golden_spear" || item == "minecraft:iron_spear")
            return 19;
        if (item == "minecraft:diamond_spear")
            return 21;
        if (item == "minecraft:netherite_spear")
            return 23;
        return 19;
    }

    inline float Progress(float time, float start, float end) {
        return std::clamp((time - start) / (end - start), 0.0f, 1.0f);
    }
    inline float InQuad(float x) {
        return x * x;
    }
    inline float OutCubic(float x) {
        return 1.0f - std::pow(1.0f - x, 3.0f);
    }
    inline float OutQuart(float x) {
        const float q = 1.0f - x;
        return 1.0f - q * q * q * q;
    }
    inline float OutBack(float x) {
        const float q = x - 1.0f;
        return 1.0f + 2.70158f * q * q * q + 1.70158f * q * q;
    }
    inline float InOutSine(float x) {
        return -(std::cos(std::numbers::pi_v<float> * x) - 1.0f) * 0.5f;
    }
    inline float InOutExpo(float x) {
        if (x == 0.0f || x == 1.0f)
            return x;
        return x < 0.5f ? std::pow(2.0f, 20.0f * x - 10.0f) * 0.5f
                        : (2.0f - std::pow(2.0f, -20.0f * x + 10.0f)) * 0.5f;
    }
    inline float InOutElastic(float x) {
        if (x == 0.0f || x == 1.0f)
            return x;
        const float wave = std::sin((20.0f * x - 11.125f) * (std::numbers::pi_v<float> * 4.0f / 9.0f));
        return x < 0.5f ? -std::pow(2.0f, 20.0f * x - 10.0f) * wave * 0.5f
                        : std::pow(2.0f, -20.0f * x + 10.0f) * wave * 0.5f + 1.0f;
    }
    inline float InOutBack(float x) {
        constexpr float c1 = 1.70158f;
        constexpr float c2 = c1 * 1.525f;
        return x < 0.5f
                   ? (std::pow(2.0f * x, 2.0f) * ((c2 + 1.0f) * 2.0f * x - c2)) * 0.5f
                   : (std::pow(2.0f * x - 2.0f, 2.0f) * ((c2 + 1.0f) * (x * 2.0f - 2.0f) + c2) + 2.0f) * 0.5f;
    }
    inline float OutCirc(float x) {
        return std::sqrt(std::max(0.0f, 1.0f - (x - 1.0f) * (x - 1.0f)));
    }
    inline float InCirc(float x) {
        return 1.0f - std::sqrt(std::max(0.0f, 1.0f - x * x));
    }

    struct UseParams {
        float raise = 0, raiseStart = 0, raiseMiddle = 0, raiseEnd = 0;
        float sway = 0, lower = 0, raiseBack = 0, swayIntensity = 0, swaySlow = 0, swayFast = 0;

        static UseParams Of(const UseTiming& timing, float time) {
            const float finishRaise = timing.delay;
            const float finishSway = finishRaise + timing.dismount;
            const float finishLower = finishRaise + timing.knockback;
            const float finishRaiseBack = finishRaise + timing.damage;
            UseParams u;
            u.raise = Progress(time, 0.0f, finishRaise);
            u.sway = Progress(time, finishSway - 20.0f, finishSway);
            u.lower = OutCubic(InOutElastic(Progress(time - 20.0f, finishLower - 40.0f, finishLower)));
            u.raiseBack = Progress(time, finishRaiseBack - 5.0f, finishRaiseBack);
            u.raiseStart = Progress(u.raise, 0.0f, 0.5f);
            u.raiseMiddle = Progress(u.raise, 0.5f, 0.8f);
            u.raiseEnd = Progress(u.raise, 0.8f, 1.0f);
            u.swayIntensity = 2.0f * OutCirc(u.sway) - 2.0f * InCirc(u.raiseBack);
            constexpr float degrees = std::numbers::pi_v<float> / 180.0f;
            u.swaySlow = std::sin(time * 19.0f * degrees) * u.swayIntensity;
            u.swayFast = std::sin(time * 30.0f * degrees) * u.swayIntensity;
            return u;
        }
    };

    struct ArmAngles {
        float x = 0, y = 0, z = 0;
    };

    inline ArmAngles ThirdPersonArmUse(std::string_view item, float ticks, bool right, float headPitch,
                                       float headYaw, bool glidingOrSwimming) {
        const float invert = right ? 1.0f : -1.0f;
        constexpr float radians = std::numbers::pi_v<float> / 180.0f;
        float y = -0.1f * invert + headYaw;
        float x = -std::numbers::pi_v<float> / 2.0f + headPitch + 0.8f;
        if (glidingOrSwimming)
            x -= 0.9599311f;
        y = radians * std::clamp(y / radians, -60.0f, 60.0f);
        x = radians * std::clamp(x / radians, -120.0f, 30.0f);
        float z = 0.0f;
        if (ticks > 0.0f) {
            const auto u = UseParams::Of(Timing(item), ticks);
            y += -invert * u.swayFast * radians * u.swayIntensity;
            z = -invert * u.swaySlow * radians * u.swayIntensity * 0.5f;
            x += radians * (-40.0f * u.raiseStart + 30.0f * u.raiseMiddle - 20.0f * u.raiseEnd +
                            20.0f * u.lower + 10.0f * u.raiseBack + 0.6f * u.swaySlow * u.swayIntensity);
        }
        return {x, y, z};
    }

    inline float ThirdPersonAttackArm(float swing) {
        const float prepare = InOutSine(Progress(swing, 0.0f, 0.05f));
        const float attack = InQuad(Progress(swing, 0.05f, 0.2f));
        const float retract = InOutExpo(Progress(swing, 0.4f, 1.0f));
        return std::numbers::pi_v<float> / 180.0f * (90.0f * prepare - 120.0f * attack + 30.0f * retract);
    }

    inline float HitFeedback(float ticksSince) {
        return 0.4f *
               (OutQuart(Progress(ticksSince, 1.0f, 3.0f)) - InOutSine(Progress(ticksSince, 3.0f, 10.0f)));
    }

}
