#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::JavaInvBusy() const {
        std::lock_guard lock(statusMutex);
        return !javaPlay.pendingClicks.empty() || !javaPlay.clicks.empty() || javaPlay.awaitWindowSync ||
               javaPlay.awaitCursorSync;
    }

    void GameSession::JavaInvCreativeClone(int addr) {
        if (playerState.gameType == 1)
            JavaClick(addr, 2, 3);
    }

    bool GameSession::JavaSwapInventorySlots(int a, int b) {
        if (b >= 0 && b < 9)
            return JavaClick(a, b, 2);
        if (a >= 0 && a < 9)
            return JavaClick(b, a, 2);
        return false;
    }

    GameSession::FurnaceProgress GameSession::JavaFurnace() const {
        std::lock_guard lock(statusMutex);
        FurnaceProgress out;
        if (javaPlay.inventory.kind != java::WindowKind::Furnace)
            return out;
        const auto& p = javaPlay.inventory.property;
        out.burn = p[1] > 0 ? std::clamp(float(p[0]) / p[1], 0.f, 1.f) : 0;
        out.cook = p[3] > 0 ? std::clamp(float(p[2]) / p[3], 0.f, 1.f) : 0;
        return out;
    }

    void GameSession::JavaInvClick(int addr, bool right) {
        // GuiContainer: a second left click on the same slot within 250 ms while holding
        // a stack is sent as PICKUP_ALL (mode 6) instead of a normal click.
        const auto now = std::chrono::steady_clock::now();
        bool collect = false;
        {
            std::lock_guard lock(statusMutex);
            const int wire = JavaWireSlotLocked(addr);
            collect = !right && addr == javaPlay.lastClickAddr &&
                      now - javaPlay.lastClickAt < std::chrono::milliseconds(250) &&
                      !java::Empty(javaPlay.inventory.cursor) && wire >= 0 &&
                      !javaPlay.inventory.CraftResult(wire);
        }
        if (collect) {
            javaPlay.lastClickAddr = -1;
            JavaClick(addr, 0, 6);
            return;
        }
        javaPlay.lastClickAddr = right ? -1 : addr;
        javaPlay.lastClickAt = now;
        JavaClick(addr, right ? 1 : 0, 0);
    }

    void GameSession::JavaInvHotbarKey(int addr, int hotbar) {
        if (hotbar >= 0 && hotbar <= 8)
            JavaClick(addr, hotbar, 2);
    }

    void GameSession::JavaSwapOffhand() {
        if (IsJava1122() || javaPlay.modern) {
            // CPacketPlayerDigging.SWAP_HELD_ITEMS, origin and DOWN. The server swaps stacks.
            SendJavaDigging(6, 0, 0, 0, 0);
        }
    }

    void GameSession::JavaInvSpread(const std::vector<int>& slots, int mode) {
        {
            std::lock_guard lock(statusMutex);
            if (!inventoryState.inventoryOpen || javaPlay.closeWanted || javaPlay.awaitWindowSync ||
                javaPlay.awaitCursorSync || java::Empty(javaPlay.inventory.cursor))
                return;
            std::vector<int> wire;
            for (int addr : slots) {
                const int at = JavaWireSlotLocked(addr);
                if (at >= 0 && javaPlay.inventory.At(at) && std::ranges::find(wire, at) == wire.end())
                    wire.push_back(at);
            }
            if (wire.empty() || javaPlay.clicks.size() + wire.size() + 2 > 128)
                return;
            const int button = mode == 1 ? 4 : 0;
            javaPlay.clicks.push_back({-999, button, 5});
            for (int at : wire)
                javaPlay.clicks.push_back({at, button + 1, 5});
            javaPlay.clicks.push_back({-999, button + 2, 5});
        }
        JavaInventoryPump();
    }
}
