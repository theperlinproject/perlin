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
    uint32_t bedrock::InventoryState::CreativeEntryFor(const session::ItemStackInfo& info) const {
        std::lock_guard lock(game.statusMutex);
        for (const session::CreativeItem& c : game.creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux &&
                c.info.blockRuntimeId == info.blockRuntimeId)
                return c.entryId;
        for (const session::CreativeItem& c : game.creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux)
                return c.entryId;
        return 0;
    }

    void bedrock::InventoryState::CreativeClone(int addr) {
        session::ItemStackInfo info;
        {
            std::lock_guard lock(game.statusMutex);
            if (addr < 0 || addr >= inventory::kPlayerSlots)
                return;
            info = InfoLocked(addr);
        }
        if (info.Empty())
            return;
        if (const uint32_t entry = CreativeEntryFor(info))
            CreativeTake(entry, 0);
    }

    void bedrock::InventoryState::CreativePlace(int addr) {
        session::ItemStackInfo info;
        {
            std::lock_guard lock(game.statusMutex);
            info = game.inventory.cursor;
        }
        if (info.Empty() || addr < 0 || addr >= 36)
            return;
        const uint32_t entry = CreativeEntryFor(info);
        if (!entry)
            return;
        Enqueue([this, entry, addr](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(game.creative.items, [&](const session::CreativeItem& c) {
                return c.entryId == entry;
            });
            const auto rawIt = creativeRaw.find(entry);
            if (found == game.creative.items.end() || rawIt == creativeRaw.end())
                return false;
            auto& dst = InfoLocked(addr);
            session::ItemStackInfo out = found->info;
            out.count = inventory::VanillaStackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            if (!dst.Empty() && !SameStack(RawLocked(addr), raw))
                return false;
            InventoryMover mover{*this, r};
            ItemStackRequestActionsEntry craft;
            craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
            craft.legacyTypeId = LegacyActionId(craft.typeId);
            craft.itemId = entry;
            craft.timesCrafted = 1;
            r.actions.push_back(craft);
            game.inventory.output = out;
            extraRaw[inventory::kOutput - 36] = raw;
            extraRaw[inventory::kOutput - 36].stackId = r.requestId;
            extraRaw[inventory::kOutput - 36].hasStackId = true;
            const int room = out.count - dst.count;
            const bool moved = room > 0 && mover.Move(inventory::kOutput, addr, room);
            game.inventory.output = session::ItemStackInfo{};
            extraRaw[inventory::kOutput - 36] = ItemV4{};
            return moved;
        });
    }

    void bedrock::InventoryState::CreativeTake(uint32_t entryId, int mode) {
        Enqueue([this, entryId, mode](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(game.creative.items, [&](const session::CreativeItem& c) {
                return c.entryId == entryId;
            });
            const auto rawIt = creativeRaw.find(entryId);
            if (found == game.creative.items.end() || rawIt == creativeRaw.end())
                return false;
            session::ItemStackInfo out = found->info;
            out.count = mode == 1 ? 1 : inventory::VanillaStackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            auto& C = InfoLocked(inventory::kCursor);
            const ItemV4& cRaw = RawLocked(inventory::kCursor);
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
            game.inventory.output = out;
            extraRaw[inventory::kOutput - 36] = raw;
            extraRaw[inventory::kOutput - 36].stackId = r.requestId;
            extraRaw[inventory::kOutput - 36].hasStackId = true;
            bool ok = true;
            if (mode == 2) {
                ok = mover.QuickMove(inventory::kOutput, {{0, 8}, {9, 35}});
            } else {
                ok = mover.Move(inventory::kOutput, inventory::kCursor, out.count);
            }
            game.inventory.output = session::ItemStackInfo{};
            extraRaw[inventory::kOutput - 36] = ItemV4{};
            return ok;
        });
    }

    void bedrock::InventoryState::DestroyCursor() {
        Enqueue([this](ItemStackRequest& r) {
            auto& C = InfoLocked(inventory::kCursor);
            auto& raw = RawLocked(inventory::kCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Destroy;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(std::min(C.count, 255));
            StackAddress(a.source, inventory::kCursor, raw);
            r.actions.push_back(a);
            C = session::ItemStackInfo{};
            raw = ItemV4{};
            return true;
        });
    }

    void bedrock::InventoryState::DropCursor(bool whole) {
        Enqueue([this, whole](ItemStackRequest& r) {
            auto& C = InfoLocked(inventory::kCursor);
            auto& raw = RawLocked(inventory::kCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(whole ? std::min(C.count, 255) : 1);
            StackAddress(a.source, inventory::kCursor, raw);
            r.actions.push_back(a);
            if (legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = static_cast<decltype(dropped.count)>(a.count);
                legacyDrops.push_back(std::move(dropped));
            }
            C.count -= a.count;
            raw.count = static_cast<uint16_t>(raw.count - a.count);
            if (C.count <= 0) {
                C = session::ItemStackInfo{};
                raw = ItemV4{};
            }
            return true;
        });
    }

    bool bedrock::InventoryState::SendDropRequest(int slot, int count) {
        if (slot < 0 || slot >= 36)
            return false;
        {
            std::lock_guard lock(game.statusMutex);
            if (InfoLocked(slot).Empty() || LockedInSlot(RawLocked(slot)))
                return false;
        }
        Enqueue([this, slot, count](ItemStackRequest& r) {
            auto& shown = InfoLocked(slot);
            auto& raw = RawLocked(slot);
            if (shown.Empty() || raw.count != shown.count || LockedInSlot(raw))
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(std::min({shown.count, 255, count <= 0 ? 255 : count}));
            action.randomly = false;
            StackAddress(action.source, slot, raw);
            r.actions.push_back(action);
            if (legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = action.count;
                legacyDrops.push_back(std::move(dropped));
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

    bool bedrock::InventoryState::SwapSlots(int a, int b) {
        if (a < 0 || a >= 36 || b < 0 || b >= 36 || a == b)
            return false;
        {
            std::lock_guard lock(game.statusMutex);
            if ((InfoLocked(a).Empty() && InfoLocked(b).Empty()) || LockedInSlot(RawLocked(a)) ||
                LockedInSlot(RawLocked(b)))
                return false;
        }
        Enqueue([this, a, b](ItemStackRequest& r) {
            InventoryMover mover{*this, r};
            if (InfoLocked(a).Empty() && InfoLocked(b).Empty())
                return false;
            return mover.Swap(a, b);
        });
        return true;
    }

    void bedrock::InventoryState::DropSlot(int addr, bool whole) {
        if (addr < 0 || addr >= 36)
            return;
        SendDropRequest(addr, whole ? 0 : 1);
    }

    void bedrock::InventoryState::ReturnCursor() {
        for (int src :
             {inventory::kCursor, inventory::kCraft0, inventory::kCraft0 + 1, inventory::kCraft0 + 2,
              inventory::kCraft0 + 3, inventory::kWork0, inventory::kWork0 + 1, inventory::kWork0 + 2,
              inventory::kWork0 + 3, inventory::kWork0 + 4, inventory::kWork0 + 5, inventory::kWork0 + 6,
              inventory::kWork0 + 7, inventory::kWork0 + 8}) {
            Enqueue([this, src](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                const bool ok = mover.QuickMove(src, {{0, 8}, {9, 35}});
                if (src >= inventory::kCraft0)
                    RecomputeOutputLocked();
                return ok;
            });
        }
    }
}

namespace perlin {}
