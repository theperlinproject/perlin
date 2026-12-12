#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                         const float eye[3], int use, const int dest[3], bool repeat) {
        if (IsJava())
            return SendJavaPlace(bx, by, bz, face, click);
        return BedrockSendUseItemOnBlock(bx, by, bz, face, click, eye, use, dest, repeat);
    }

    bool GameSession::SendUseItemInAir(const float eye[3], bool held) {
        if (IsJava())
            return JavaSendUseItemInAir(eye, held);
        return BedrockSendUseItemInAir(eye, held);
    }

    bool GameSession::SendReleaseItem(const float eye[3]) {
        if (IsJava())
            return SendJavaReleaseItem();
        return BedrockSendReleaseItem(eye);
    }

    bool GameSession::SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) {
        if (IsJava())
            return SendJavaAttack(targetRuntimeId);
        return BedrockSendAttackEntity(targetRuntimeId, eye, click);
    }

    bool GameSession::SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) {
        if (IsJava())
            return JavaSendInteractEntity(targetRuntimeId, eye, click);
        return BedrockSendInteractEntity(targetRuntimeId, eye, click);
    }

    bool GameSession::SendLeaveVehicle() {
        if (IsJava())
            return false; // Java riders dismount with the sneak flag of C0C.
        return BedrockSendLeaveVehicle();
    }

    bool GameSession::SendPickBlock(int bx, int by, int bz) {
        if (IsJava())
            return JavaPickBlock(bx, by, bz);
        return BedrockSendPickBlock(bx, by, bz);
    }

    bool GameSession::SendCreditsFinished() {
        if (IsJava())
            return JavaSendCreditsFinished();
        return BedrockSendCreditsFinished();
    }

    bool GameSession::SendPickEntity(uint64_t runtimeId) {
        if (IsJava())
            return JavaPickEntity(runtimeId);
        return BedrockSendPickEntity(runtimeId);
    }

    bool GameSession::SendDropSelected(int count) {
        if (IsJava())
            return JavaSendDropSelected(count);
        return BedrockSendDropSelected(count);
    }

    bool GameSession::OpenInventory() {
        if (IsJava())
            return OpenJavaInventory();
        return BedrockOpenInventory();
    }

    bool GameSession::OpenMountInventory() {
        // EntityPlayerSP.sendHorseInventory: C0B OPEN_INVENTORY while riding a horse.
        if (IsJava())
            return JavaOpenMountInventory();
        return BedrockOpenMountInventory();
    }

    bool GameSession::CloseInventory() {
        if (IsJava())
            return CloseJavaInventory();
        return BedrockCloseInventory();
    }

    bool GameSession::TakeServerClosedInventory() {
        if (IsJava())
            return JavaTakeServerClosedInventory();
        return BedrockTakeServerClosedInventory();
    }
}
