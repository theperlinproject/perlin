#pragma once
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin::player_movement {
    namespace Flag {
        constexpr uint32_t Ascend = 0;
        constexpr uint32_t Descend = 1;
        constexpr uint32_t JumpDown = 3;
        constexpr uint32_t SprintDown = 4;
        constexpr uint32_t Jumping = 6;
        constexpr uint32_t Sneaking = 8;
        constexpr uint32_t SneakDown = 9;
        constexpr uint32_t UpLeft = 14;
        constexpr uint32_t UpRight = 15;
        constexpr uint32_t WantUp = 16;
        constexpr uint32_t WantDown = 17;
        constexpr uint32_t Sprinting = 20;
        constexpr uint32_t StartSprinting = 25;
        constexpr uint32_t StopSprinting = 26;
        constexpr uint32_t StartSwimming = 29;
        constexpr uint32_t StopSwimming = 30;
        constexpr uint32_t StartSneaking = 27;
        constexpr uint32_t StopSneaking = 28;
        constexpr uint32_t StartJumping = 31;
        constexpr uint32_t StartGliding = 32;
        constexpr uint32_t StopGliding = 33;
        constexpr uint32_t StartCrawling = 40;
        constexpr uint32_t StopCrawling = 41;
        constexpr uint32_t HorizontalCollision = 49;
        constexpr uint32_t VerticalCollision = 50;
        constexpr uint32_t DownLeft = 51;
        constexpr uint32_t DownRight = 52;
        constexpr uint32_t StartSpinAttack = 56;
        constexpr uint32_t StopSpinAttack = 57;
        constexpr uint32_t JumpReleasedRaw = 59;
        constexpr uint32_t JumpPressedRaw = 60;
        constexpr uint32_t JumpCurrentRaw = 61;
        constexpr uint32_t SneakReleasedRaw = 62;
        constexpr uint32_t SneakPressedRaw = 63;
        constexpr uint32_t SneakCurrentRaw = 64;
    }
    float BedrockPitch(float cameraPitch);
    void ApplyMotion(physics::State& state, const std::optional<std::array<double, 3>>& motion);
    void ApplyTeleport(physics::State& state, const std::optional<GameSession::ServerMotion>& teleport);
    GameSession::EffectUpdate AgeEffectUpdate(GameSession::EffectUpdate update, uint64_t beforeTick);

}
