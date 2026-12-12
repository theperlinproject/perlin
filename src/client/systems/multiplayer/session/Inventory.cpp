#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    bool GameSession::InvBusy() const {
        if (IsJava())
            return JavaInvBusy();
        return BedrockInvBusy();
    }

    void GameSession::InvPump() {
        // Preserve queued clicks and container closes for resume; an in-flight
        // request can still be acknowledged by the running network pump.
        if (IsEmbeddedPaused())
            return;
        if (IsJava())
            JavaInventoryPump();
        else
            BedrockInvPump();
    }

    void GameSession::InvFillRecipe(int index) {
        if (!IsJava())
            BedrockInvFillRecipe(index);
        else if (javaPlay.modern)
            JavaFillRecipe(index);
    }

    void GameSession::InvCreativeClone(int addr) {
        if (IsJava())
            JavaInvCreativeClone(addr);
        else
            BedrockInvCreativeClone(addr);
    }

    void GameSession::InvCreativePlace(int addr) {
        if (IsJava())
            JavaClick(addr, 0, 0);
        else
            BedrockInvCreativePlace(addr);
    }

    void GameSession::InvCreativeTake(uint32_t entryId, int mode) {
        if (!IsJava())
            BedrockInvCreativeTake(entryId, mode);
    }

    void GameSession::InvDestroyCursor() {
        if (IsJava())
            JavaClick(-999, 0, 0);
        else
            BedrockInvDestroyCursor();
    }

    void GameSession::InvDropCursor(bool whole) {
        if (IsJava())
            JavaClick(-999, whole ? 0 : 1, 0);
        else
            BedrockInvDropCursor(whole);
    }

    bool GameSession::SendDropRequest(int slot, int count) {
        if (IsJava())
            return JavaClick(slot, count <= 0 ? 1 : 0, 4);
        return BedrockSendDropRequest(slot, count);
    }

    bool GameSession::SwapInventorySlots(int a, int b) {
        if (IsJava())
            return JavaSwapInventorySlots(a, b);
        return BedrockSwapInventorySlots(a, b);
    }

    void GameSession::InvDropSlot(int addr, bool whole) {
        if (IsJava())
            JavaClick(addr, whole ? 1 : 0, 4);
        else
            BedrockInvDropSlot(addr, whole);
    }

    void GameSession::InvReturnCursor() {
        if (!IsJava())
            BedrockInvReturnCursor();
    }

    GameSession::FurnaceProgress GameSession::Furnace() const {
        if (IsJava())
            return JavaFurnace();
        return BedrockFurnace();
    }

    void GameSession::InvClick(int addr, bool right) {
        if (IsJava())
            JavaInvClick(addr, right);
        else
            BedrockInvClick(addr, right);
    }

    void GameSession::InvShiftClick(int addr) {
        if (IsJava())
            JavaClick(addr, 0, 1);
        else
            BedrockInvShiftClick(addr);
    }

    void GameSession::InvHotbarKey(int addr, int hotbar) {
        if (IsJava())
            JavaInvHotbarKey(addr, hotbar);
        else
            BedrockInvHotbarKey(addr, hotbar);
    }

    void GameSession::InvSwapOffhand(int addr) {
        if (!IsJava())
            BedrockInvSwapOffhand(addr);
        else if (javaPlay.modern && addr != kInvOffhand)
            JavaClick(addr, 40, 2);
    }

    void GameSession::SwapOffhand() {
        if (IsJava())
            JavaSwapOffhand();
        else
            BedrockSwapOffhand();
    }

    void GameSession::InvSpread(const std::vector<int>& slots, int mode) {
        if (IsJava())
            JavaInvSpread(slots, mode);
        else
            BedrockInvSpread(slots, mode);
    }
}
