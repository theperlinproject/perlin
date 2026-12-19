#pragma once

#include "client/systems/multiplayer/MoveInput.hpp"
#include <cstdint>

namespace perlin::session {
    class PlayerActions {
    public:
        virtual bool SendMove(const movement::MoveInput& input) = 0;
        virtual bool SendSwingArm(const char* source = "build") = 0;
        virtual bool SendBreakAction(uint32_t action, int bx, int by, int bz, int face) = 0;
        virtual bool RequestRespawn() = 0;
        virtual bool StopSleeping() = 0;
        virtual bool SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                        const float eye[3], int use, const int dest[3],
                                        bool repeat = false) = 0;
        virtual bool SendUseItemInAir(const float eye[3], bool held) = 0;
        virtual bool SendSpearAttack(const float eye[3], const float aimPoint[3]) = 0;
        virtual bool SendReleaseItem(const float eye[3]) = 0;
        virtual bool SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) = 0;
        virtual bool SendInteractEntity(uint64_t targetRuntimeId, const float eye[3],
                                        const float click[3]) = 0;
        virtual bool SendLeaveVehicle() = 0;
        virtual bool SendPickBlock(int bx, int by, int bz) = 0;
        virtual bool SendPickEntity(uint64_t runtimeId) = 0;
        virtual bool SendCreditsFinished() = 0;
        virtual bool DropSelected(int count) = 0;

    protected:
        ~PlayerActions() = default;
    };
}
