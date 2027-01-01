#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/StatusEffect.hpp"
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
    using inventory::SameStack;

    namespace {
        constexpr int kTakeStack = 0;
        constexpr int kTakeOne = 1;
        constexpr int kQuickMove = 2;
        constexpr int kMaxRequestCount = 255;
    }

    void bedrock::InventoryState::InventoryMover::PrepareCreativeOutput(ItemStackRequestActionsEntry& craft,
                                                                        uint32_t entryId,
                                                                        const session::ItemStackInfo& output,
                                                                        const ItemV4& raw) {
        craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
        craft.legacyTypeId = LegacyActionId(craft.typeId);
        craft.itemId = entryId;
        craft.timesCrafted = 1;
        request.actions.push_back(craft);
        SetRequestOutput(output, raw);
    }

    uint32_t bedrock::InventoryState::CreativeEntryFor(const session::ItemStackInfo& info) const {
        for (const session::CreativeItem& candidate : game.Carried().creative.items)
            if (candidate.info.name == info.name && candidate.info.aux == info.aux &&
                candidate.info.blockRuntimeId == info.blockRuntimeId)
                return candidate.entryId;
        for (const session::CreativeItem& candidate : game.Carried().creative.items)
            if (candidate.info.name == info.name && candidate.info.aux == info.aux)
                return candidate.entryId;
        return 0;
    }

    void bedrock::InventoryState::CreativeClone(int addr) {
        session::ItemStackInfo info;
        if (addr < 0 || addr >= inventory::kPlayerSlots)
            return;
        info = Info(addr);
        if (info.Empty())
            return;
        if (const uint32_t entry = CreativeEntryFor(info))
            CreativeTake(entry, kTakeStack);
    }

    void bedrock::InventoryState::CreativePlace(int addr) {
        session::ItemStackInfo info;
        info = game.Carried().inventory.cursor;
        if (info.Empty() || addr < 0 || addr >= inventory::kInventoryCount)
            return;
        const uint32_t entry = CreativeEntryFor(info);
        if (!entry)
            return;
        Enqueue([this, entry, addr](ItemStackRequest& request) {
            const auto found = std::ranges::find_if(game.Carried().creative.items,
                                                    [&](const session::CreativeItem& candidate) {
                                                        return candidate.entryId == entry;
                                                    });
            const auto rawIt = creativeRaw.find(entry);
            if (found == game.Carried().creative.items.end() || rawIt == creativeRaw.end())
                return false;
            auto& dst = Info(addr);
            session::ItemStackInfo out = found->info;
            out.count = StackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            if (!dst.Empty() && !SameStack(Raw(addr), raw))
                return false;
            InventoryMover mover{*this, request};
            ItemStackRequestActionsEntry craft;
            mover.PrepareCreativeOutput(craft, entry, out, raw);
            const int room = out.count - dst.count;
            const bool moved = room > 0 && mover.Move(inventory::kOutput, addr, room);
            mover.ClearRequestOutput();
            return moved;
        });
    }

    void bedrock::InventoryState::CreativeTake(uint32_t entryId, int mode) {
        Enqueue([this, entryId, mode](ItemStackRequest& request) {
            const auto found = std::ranges::find_if(game.Carried().creative.items,
                                                    [&](const session::CreativeItem& candidate) {
                                                        return candidate.entryId == entryId;
                                                    });
            const auto rawIt = creativeRaw.find(entryId);
            if (found == game.Carried().creative.items.end() || rawIt == creativeRaw.end())
                return false;
            session::ItemStackInfo out = found->info;
            out.count = mode == kTakeOne ? 1 : StackLimit(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            auto& cursor = Info(inventory::kCursor);
            const ItemV4& cursorRaw = Raw(inventory::kCursor);
            if (mode != kQuickMove && !cursor.Empty() &&
                (!SameStack(cursorRaw, raw) || cursor.count + out.count > StackLimit(cursor.name)))
                return false;
            InventoryMover mover{*this, request};
            ItemStackRequestActionsEntry craft;
            mover.PrepareCreativeOutput(craft, entryId, out, raw);
            bool ok = true;
            if (mode == kQuickMove) {
                ok = mover.QuickMove(inventory::kOutput, {kHotbarRange, kMainRange});
            } else {
                ok = mover.Move(inventory::kOutput, inventory::kCursor, out.count);
            }
            mover.ClearRequestOutput();
            return ok;
        });
    }

    void bedrock::InventoryState::DestroyCursor() {
        Enqueue([this](ItemStackRequest& request) {
            auto& cursor = Info(inventory::kCursor);
            auto& raw = Raw(inventory::kCursor);
            if (cursor.Empty())
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Destroy;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(std::min(cursor.count, kMaxRequestCount));
            StackAddress(action.source, inventory::kCursor, raw);
            request.actions.push_back(action);
            cursor = session::ItemStackInfo{};
            raw = ItemV4{};
            return true;
        });
    }

    void bedrock::InventoryState::DropCursor(bool whole) {
        Enqueue([this, whole](ItemStackRequest& request) {
            auto& cursor = Info(inventory::kCursor);
            auto& raw = Raw(inventory::kCursor);
            if (cursor.Empty() || raw.networkId == 0 || raw.count != cursor.count || LockedInSlot(raw))
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(whole ? std::min(cursor.count, kMaxRequestCount) : 1);
            StackAddress(action.source, inventory::kCursor, raw);
            request.actions.push_back(action);
            if (legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = static_cast<decltype(dropped.count)>(action.count);
                legacyDrops.push_back(std::move(dropped));
            }
            cursor.count -= action.count;
            raw.count = static_cast<uint16_t>(raw.count - action.count);
            if (cursor.count <= 0) {
                cursor = session::ItemStackInfo{};
                raw = ItemV4{};
            } else if (!legacyInventory) {
                NameByRequest(raw, request);
            }
            return true;
        });
    }

    namespace {
        bool DroppableSlot(const session::InventoryView& view, int slot) {
            if (slot < 0 || slot >= inventory::kTotal || slot == inventory::kOutput ||
                slot == inventory::kCursor)
                return false;
            return ContainerSlotAvailable(view, slot);
        }
    }

    bool bedrock::InventoryState::CanDrop(int slot) {
        return DroppableSlot(game.Carried().inventory, slot) && !Info(slot).Empty() &&
               !LockedInSlot(Raw(slot));
    }

    bool bedrock::InventoryState::SendDropRequest(int slot, int count) {
        uint64_t generation;
        if (!CanDrop(slot))
            return false;
        generation = containerGeneration;
        Enqueue([this, slot, count, generation](ItemStackRequest& request) {
            if ((slot >= inventory::kCraft0 && generation != containerGeneration) ||
                !DroppableSlot(game.Carried().inventory, slot))
                return false;
            auto& shown = Info(slot);
            auto& raw = Raw(slot);
            if (shown.Empty() || raw.networkId == 0 || raw.count != shown.count || LockedInSlot(raw))
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(
                std::min({shown.count, kMaxRequestCount, count <= 0 ? kMaxRequestCount : count}));
            action.randomly = false;
            StackAddress(action.source, slot, raw);
            request.actions.push_back(action);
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
            } else if (!legacyInventory) {
                NameByRequest(raw, request);
            }
            if (FeedsOutput(slot))
                RecomputeOutput();
            return true;
        });
        return true;
    }

    bool bedrock::InventoryState::SwapSlots(int a, int b) {
        if (a < 0 || a >= inventory::kInventoryCount || b < 0 || b >= inventory::kInventoryCount || a == b)
            return false;
        if ((Info(a).Empty() && Info(b).Empty()) || LockedInSlot(Raw(a)) || LockedInSlot(Raw(b)))
            return false;
        Enqueue([this, a, b](ItemStackRequest& request) {
            InventoryMover mover{*this, request};
            if (Info(a).Empty() && Info(b).Empty())
                return false;
            return mover.Swap(a, b);
        });
        return true;
    }

    void bedrock::InventoryState::DropSlot(int addr, bool whole) {
        SendDropRequest(addr, whole ? 0 : 1);
    }

    void bedrock::InventoryState::ReturnCursor() {
        std::vector<int> held{inventory::kCursor};
        for (int address = inventory::kCraft0; address < inventory::kPlayerSlots; ++address)
            if (inventory::IsCraftAddr(address))
                held.push_back(address);
        if (game.Carried().inventory.smithingOpen)
            for (int slot = 0; slot < inventory::kSmithingSlots; ++slot)
                held.push_back(inventory::kChest0 + slot);
        if (game.Carried().inventory.beaconOpen)
            held.push_back(inventory::kChest0);
        for (const int src : held) {
            Enqueue([this, src](ItemStackRequest& request) {
                InventoryMover mover{*this, request};
                const bool ok = mover.QuickMove(src, {kHotbarRange, kMainRange});
                if (FeedsOutput(src))
                    RecomputeOutput();
                return ok;
            });
        }
    }
}
