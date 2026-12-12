#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;
    uint32_t GameSession::CreativeEntryFor(const ItemStackInfo& info) const {
        std::lock_guard lock(statusMutex);
        for (const CreativeItem& c : creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux &&
                c.info.blockRuntimeId == info.blockRuntimeId)
                return c.entryId;
        for (const CreativeItem& c : creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux)
                return c.entryId;
        return 0;
    }

    void GameSession::BedrockInvCreativeClone(int addr) {
        ItemStackInfo info;
        {
            std::lock_guard lock(statusMutex);
            if (addr < 0 || addr >= kInvSlots)
                return;
            info = InvInfoLocked(addr);
        }
        if (info.Empty())
            return;
        if (const uint32_t entry = CreativeEntryFor(info))
            InvCreativeTake(entry, 0);
    }

    void GameSession::BedrockInvCreativePlace(int addr) {
        ItemStackInfo info;
        {
            std::lock_guard lock(statusMutex);
            info = inventory.cursor;
        }
        if (info.Empty() || addr < 0 || addr >= 36)
            return;
        const uint32_t entry = CreativeEntryFor(info);
        if (!entry)
            return;
        InvEnqueue([this, entry, addr](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(creative.items, [&](const CreativeItem& c) {
                return c.entryId == entry;
            });
            const auto rawIt = inventoryState.creativeRaw.find(entry);
            if (found == creative.items.end() || rawIt == inventoryState.creativeRaw.end())
                return false;
            auto& dst = InvInfoLocked(addr);
            ItemStackInfo out = found->info;
            out.count = inventory::VanillaStackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            if (!dst.Empty() && !SameStack(InvRawLocked(addr), raw))
                return false;
            InventoryMover mover{*this, r};
            ItemStackRequestActionsEntry craft;
            craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
            craft.legacyTypeId = LegacyActionId(craft.typeId);
            craft.itemId = entry;
            craft.timesCrafted = 1;
            r.actions.push_back(craft);
            inventory.output = out;
            inventoryState.extraRaw[kInvOutput - 36] = raw;
            inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
            inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
            const int room = out.count - dst.count;
            const bool moved = room > 0 && mover.Move(kInvOutput, addr, room);
            inventory.output = ItemStackInfo{};
            inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
            return moved;
        });
    }

    void GameSession::BedrockInvCreativeTake(uint32_t entryId, int mode) {
        InvEnqueue([this, entryId, mode](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(creative.items, [&](const CreativeItem& c) {
                return c.entryId == entryId;
            });
            const auto rawIt = inventoryState.creativeRaw.find(entryId);
            if (found == creative.items.end() || rawIt == inventoryState.creativeRaw.end())
                return false;
            ItemStackInfo out = found->info;
            out.count = mode == 1 ? 1 : inventory::VanillaStackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            auto& C = InvInfoLocked(kInvCursor);
            const ItemV4& cRaw = InvRawLocked(kInvCursor);
            if (mode != 2 && !C.Empty() &&
                (!SameStack(cRaw, raw) || C.count + out.count > inventory::VanillaStackLimit(C.name)))
                return false;
            InventoryMover mover{*this, r};
            ItemStackRequestActionsEntry craft;
            craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
            craft.legacyTypeId = LegacyActionId(craft.typeId);
            craft.itemId = entryId;
            craft.timesCrafted = 1;
            r.actions.push_back(craft);
            inventory.output = out;
            inventoryState.extraRaw[kInvOutput - 36] = raw;
            inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
            inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
            bool ok = true;
            if (mode == 2) {
                ok = mover.QuickMove(kInvOutput, {{0, 8}, {9, 35}});
            } else {
                ok = mover.Move(kInvOutput, kInvCursor, out.count);
            }
            inventory.output = ItemStackInfo{};
            inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
            return ok;
        });
    }

    void GameSession::BedrockInvDestroyCursor() {
        InvEnqueue([this](ItemStackRequest& r) {
            auto& C = InvInfoLocked(kInvCursor);
            auto& raw = InvRawLocked(kInvCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Destroy;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(std::min(C.count, 255));
            StackAddress(a.source, kInvCursor, raw);
            r.actions.push_back(a);
            C = ItemStackInfo{};
            raw = ItemV4{};
            return true;
        });
    }

    void GameSession::BedrockInvDropCursor(bool whole) {
        InvEnqueue([this, whole](ItemStackRequest& r) {
            auto& C = InvInfoLocked(kInvCursor);
            auto& raw = InvRawLocked(kInvCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(whole ? std::min(C.count, 255) : 1);
            StackAddress(a.source, kInvCursor, raw);
            r.actions.push_back(a);
            if (inventoryState.legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = static_cast<decltype(dropped.count)>(a.count);
                inventoryState.legacyDrops.push_back(std::move(dropped));
            }
            C.count -= a.count;
            raw.count = static_cast<uint16_t>(raw.count - a.count);
            if (C.count <= 0) {
                C = ItemStackInfo{};
                raw = ItemV4{};
            }
            return true;
        });
    }

    bool GameSession::BedrockSendDropRequest(int slot, int count) {
        if (slot < 0 || slot >= 36)
            return false;
        {
            std::lock_guard lock(statusMutex);
            if (InvInfoLocked(slot).Empty() || LockedInSlot(InvRawLocked(slot)))
                return false;
        }
        InvEnqueue([this, slot, count](ItemStackRequest& r) {
            auto& shown = InvInfoLocked(slot);
            auto& raw = InvRawLocked(slot);
            if (shown.Empty() || raw.count != shown.count || LockedInSlot(raw))
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(std::min({shown.count, 255, count <= 0 ? 255 : count}));
            action.randomly = false;
            StackAddress(action.source, slot, raw);
            r.actions.push_back(action);
            if (inventoryState.legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = action.count;
                inventoryState.legacyDrops.push_back(std::move(dropped));
            }
            shown.count -= action.count;
            raw.count = static_cast<uint16_t>(raw.count - action.count);
            if (shown.count == 0) {
                shown = {};
                raw = {};
            }
            return true;
        });
        return true;
    }

    bool GameSession::BedrockSwapInventorySlots(int a, int b) {
        if (a < 0 || a >= 36 || b < 0 || b >= 36 || a == b)
            return false;
        {
            std::lock_guard lock(statusMutex);
            if ((InvInfoLocked(a).Empty() && InvInfoLocked(b).Empty()) || LockedInSlot(InvRawLocked(a)) ||
                LockedInSlot(InvRawLocked(b)))
                return false;
        }
        InvEnqueue([this, a, b](ItemStackRequest& r) {
            InventoryMover mover{*this, r};
            if (InvInfoLocked(a).Empty() && InvInfoLocked(b).Empty())
                return false;
            return mover.Swap(a, b);
        });
        return true;
    }

    void GameSession::BedrockInvDropSlot(int addr, bool whole) {
        if (addr < 0 || addr >= 36)
            return;
        DropInventorySlot(addr, whole);
    }

    void GameSession::BedrockInvReturnCursor() {
        for (int src : {kInvCursor, kInvCraft0, kInvCraft0 + 1, kInvCraft0 + 2, kInvCraft0 + 3, kInvWork0,
                        kInvWork0 + 1, kInvWork0 + 2, kInvWork0 + 3, kInvWork0 + 4, kInvWork0 + 5,
                        kInvWork0 + 6, kInvWork0 + 7, kInvWork0 + 8}) {
            InvEnqueue([this, src](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                const bool ok = mover.QuickMove(src, {{0, 8}, {9, 35}});
                if (src >= kInvCraft0)
                    InvRecomputeOutputLocked();
                return ok;
            });
        }
    }
}

namespace perlin {
    bool GameSession::TakeHorseOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = inventoryState.horseJustOpened;
        inventoryState.horseJustOpened = false;
        return v;
    }

}
