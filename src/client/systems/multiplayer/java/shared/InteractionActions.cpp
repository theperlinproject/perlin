#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::JavaSendUseItemInAir(const float eye[3], bool held) {
        const float click[3] = {0, 0, 0};
        return SendJavaPlace(-1, -1, -1, 255, click);
    }

    bool GameSession::JavaSendInteractEntity(uint64_t targetRuntimeId, const float eye[3],
                                             const float click[3]) {
        // Minecraft.rightClickMouse: INTERACT_AT with the hit offset; a non-marker armor
        // stand accepts it on the client, any other entity is then sent INTERACT.
        entity::Entity target;
        if (!entities.Find(targetRuntimeId, target))
            return false;
        if (!SendJavaInteractAt(targetRuntimeId, static_cast<float>(click[0] - target.pos.x),
                                static_cast<float>(click[1] - target.pos.y),
                                static_cast<float>(click[2] - target.pos.z)))
            return false;
        if (target.type == "minecraft:armor_stand" && target.boxWidth > 0.f)
            return true;
        return SendJavaInteract(targetRuntimeId);
    }

    bool GameSession::JavaSendCreditsFinished() {
        java::Writer p;
        p.Var(0);
        return SendJava(0x16, p);
    }

    bool GameSession::JavaSendDropSelected(int count) {
        if (count < 0)
            return false;
        java::Writer p;
        p.U8(count == 0 || count > 1 ? 3 : 4);
        p.Position(0, 0, 0);
        p.U8(0);
        return SendJava(0x07, p);
    }

    bool GameSession::JavaOpenMountInventory() {
        if (!JavaRidingHorse())
            return false;
        java::Writer p;
        p.Var(static_cast<uint32_t>(motionState.runtimeId));
        p.Var(6);
        p.Var(0);
        return SendJava(0x0b, p);
    }

    bool GameSession::JavaTakeServerClosedInventory() {
        std::lock_guard lock(statusMutex);
        return std::exchange(javaPlay.serverClosed, false);
    }
}
