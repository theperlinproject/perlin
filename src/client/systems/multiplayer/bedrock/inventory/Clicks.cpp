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
    namespace {
        bool ContainerSlotAvailable(const GameSession::InventoryView& view, int address) {
            if (address >= inventory::kChest0) {
                const bool open = view.chestOpen || view.furnaceKind >= 0;
                return open && address - inventory::kChest0 < view.chestSlots;
            }
            if (address >= inventory::kHorse0)
                return view.horseOpen && address - inventory::kHorse0 < 2 + view.horseChestSlots;
            return true;
        }
    }

    void bedrock::InventoryState::ClickSlot(int addr, bool right) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor)
            return;
        Enqueue([this, addr, right](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(game.inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            auto& slotItem = InfoLocked(addr);
            auto& cursor = InfoLocked(inventory::kCursor);
            const ItemV4& slotRaw = RawLocked(addr);
            const ItemV4& cursorRaw = RawLocked(inventory::kCursor);
            if (addr == inventory::kOutput) {
                if (slotItem.Empty() || craftedRecipe < 0 ||
                    craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                if (!cursor.Empty() &&
                    (!SameStack(cursorRaw, slotRaw) ||
                     cursor.count + slotItem.count > inventory::VanillaStackLimit(cursor.name)))
                    return false;
                const session::ItemStackInfo outInfo = slotItem;
                const ItemV4 outRaw = slotRaw;
                mover.CraftPrelude(outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                                   game.inventoryWindow.workbenchOpen);
                game.inventory.output = outInfo;
                extraRaw[inventory::kOutput - 36] = outRaw;
                extraRaw[inventory::kOutput - 36].stackId = r.requestId;
                extraRaw[inventory::kOutput - 36].hasStackId = true;
                const bool moved = mover.Move(inventory::kOutput, inventory::kCursor, outInfo.count);
                RecomputeOutputLocked();
                return moved;
            }
            const bool cursorEmpty = cursor.Empty(), slotEmpty = slotItem.Empty();
            if (game.inventory.furnaceKind >= 0 && addr == inventory::kChest0 + 2 && !cursorEmpty &&
                (slotEmpty || !SameStack(slotRaw, cursorRaw)))
                return false;
            if (!cursorEmpty) {
                if (addr >= inventory::kArmor0 && addr < inventory::kOffhand &&
                    ArmorSlotOf(cursor.name) != addr - inventory::kArmor0)
                    return false;
                if (addr == inventory::kOffhand && !OffhandAllowed(cursor.name))
                    return false;
                if (addr == inventory::kHorse0 && !cursor.name.contains("saddle"))
                    return false;
                if (addr == inventory::kHorse0 + 1 && !cursor.name.contains("horse_armor") &&
                    !cursor.name.contains("carpet"))
                    return false;
            }
            const int max = cursorEmpty ? 64 : inventory::VanillaStackLimit(cursor.name);
            if (!right) {
                if (cursorEmpty) {
                    if (slotEmpty)
                        return false;
                    mover.Move(addr, inventory::kCursor, slotItem.count);
                } else if (slotEmpty) {
                    mover.Move(inventory::kCursor, addr, cursor.count);
                } else if (SameStack(slotRaw, cursorRaw)) {
                    const int n = std::min(cursor.count, max - slotItem.count);
                    if (n <= 0)
                        return false;
                    mover.Move(inventory::kCursor, addr, n);
                } else {
                    mover.Swap(inventory::kCursor, addr);
                }
            } else {
                if (cursorEmpty) {
                    if (slotEmpty)
                        return false;
                    mover.Move(addr, inventory::kCursor, (slotItem.count + 1) / 2);
                } else if (slotEmpty) {
                    mover.Move(inventory::kCursor, addr, 1);
                } else if (SameStack(slotRaw, cursorRaw)) {
                    if (slotItem.count >= max)
                        return false;
                    mover.Move(inventory::kCursor, addr, 1);
                } else {
                    mover.Swap(inventory::kCursor, addr);
                }
            }
            if (game.IsCraftAddr(addr))
                RecomputeOutputLocked();
            return !r.actions.empty();
        });
    }

    void bedrock::InventoryState::ShiftClick(int addr) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor)
            return;
        Enqueue([this, addr](ItemStackRequest& r) {
            auto& slots = game.inventory;

            if (!ContainerSlotAvailable(game.inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            auto& slotItem = InfoLocked(addr);
            if (slotItem.Empty())
                return false;
            const std::vector<std::pair<int, int>> mainThenHotbar = {{9, 35}, {0, 8}};
            bool ok = false;
            if (addr == inventory::kOutput) {
                if (craftedRecipe < 0 || craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                session::ItemStackInfo outInfo = slotItem;
                ItemV4 outRaw = RawLocked(addr);
                int room = 0;
                for (int d = 0; d < 36; ++d) {
                    const auto& dst = InfoLocked(d);
                    const auto& raw = RawLocked(d);
                    if (raw.count == dst.count && dst.Empty() == (raw.networkId == 0) && !LockedInSlot(raw) &&
                        (dst.Empty() || SameStack(raw, outRaw)))
                        room += std::max(0, inventory::VanillaStackLimit(outInfo.name) - dst.count);
                }
                // Perlite accepts up to 64 recipe executions in one request. A
                // normal crafting-grid stack also holds at most 64 ingredients.
                int crafts = std::min(64, room / outInfo.count);
                for (int i = 0; i < (game.inventoryWindow.workbenchOpen ? 9 : 4); ++i) {
                    const int input = CraftGridAddress(game.inventoryWindow.workbenchOpen, i);
                    const auto& stack = InfoLocked(input);
                    if (!stack.Empty()) {
                        const auto& raw = RawLocked(input);
                        if (raw.networkId == 0 || raw.count != stack.count || LockedInSlot(raw))
                            return false;
                        crafts = std::min(crafts, stack.count);
                    }
                }
                if (crafts == 0)
                    return false;
                mover.CraftPrelude(outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                                   game.inventoryWindow.workbenchOpen, static_cast<uint8_t>(crafts));
                outInfo.count *= crafts;
                outRaw.count = static_cast<uint16_t>(outInfo.count);
                slots.output = outInfo;
                extraRaw[inventory::kOutput - 36] = outRaw;
                extraRaw[inventory::kOutput - 36].stackId = r.requestId;
                extraRaw[inventory::kOutput - 36].hasStackId = true;
                ok = mover.QuickMove(inventory::kOutput, {{0, 8}, {9, 35}}) && slots.output.Empty();
                slots.output = session::ItemStackInfo{};
                extraRaw[inventory::kOutput - 36] = ItemV4{};
                RecomputeOutputLocked();
                return ok;
            }
            if (addr >= inventory::kChest0) {
                ok = mover.QuickMove(addr, {{0, 8}, {9, 35}});
            } else if (addr < 36 && slots.furnaceKind >= 0) {
                const std::string n =
                    slotItem.name.starts_with("minecraft:") ? slotItem.name.substr(10) : slotItem.name;
                const bool fuel = n == "coal" || n == "charcoal" || n == "coal_block" || n == "lava_bucket" ||
                                  n == "blaze_rod" || n == "stick" || n.ends_with("_planks") ||
                                  n.contains("_log") || n == "dried_kelp_block" || n == "bamboo";
                const int target = fuel ? inventory::kChest0 + 1 : inventory::kChest0;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && slots.chestOpen && slots.chestSlots > 0) {
                ok = mover.QuickMove(addr, {{inventory::kChest0, inventory::kChest0 + slots.chestSlots - 1}});
            } else if (addr >= inventory::kHorse0) {
                ok = mover.QuickMove(addr, mainThenHotbar);
            } else if (addr < 36 && slots.horseOpen &&
                       ((slotItem.name.contains("saddle") && slots.horse[0].Empty()) ||
                        ((slotItem.name.contains("horse_armor") || slotItem.name.contains("carpet")) &&
                         slots.horse[1].Empty()))) {
                const int target =
                    slotItem.name.contains("saddle") ? inventory::kHorse0 : inventory::kHorse0 + 1;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && slots.horseOpen && slots.horseChestSlots > 0) {
                ok = mover.QuickMove(
                    addr, {{inventory::kHorse0 + 2, inventory::kHorse0 + 1 + slots.horseChestSlots}});
            } else if (addr < 36) {
                const int slot = ArmorSlotOf(slotItem.name);
                if (slot >= 0 && InfoLocked(inventory::kArmor0 + slot).Empty())
                    ok = mover.QuickMove(addr, {{inventory::kArmor0 + slot, inventory::kArmor0 + slot}});
                if (!ok)
                    ok = mover.QuickMove(addr, addr < 9 ? std::vector<std::pair<int, int>>{{9, 35}}
                                                        : std::vector<std::pair<int, int>>{{0, 8}});
            } else {
                ok = mover.QuickMove(addr, mainThenHotbar);
            }
            if (game.IsCraftAddr(addr))
                RecomputeOutputLocked();
            return ok;
        });
    }

    bool bedrock::InventoryState::SelectHotbarSlot(int slot) {
        if (slot < 0 || slot > 8)
            return false;
        MobEquipmentPacket packet;
        {
            std::lock_guard lock(game.statusMutex);
            game.inventory.selected = slot;
            packet.item = inventoryRaw[slot];
        }
        packet.runtimeEntityId = game.motionState.runtimeId;
        packet.slot = static_cast<uint8_t>(slot);
        packet.selectedSlot = packet.slot;
        packet.windowId = WindowID::Inventory;
        return game.Send(packet);
    }

    void bedrock::InventoryState::HotbarKey(int addr, int hotbar) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor || hotbar < 0 || hotbar > 8 ||
            addr == hotbar)
            return;
        Enqueue([this, addr, hotbar](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(game.inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            const session::ItemStackInfo addressItem = InfoLocked(addr), hotbarItem = InfoLocked(hotbar);
            const bool addrEmpty = addressItem.Empty(), hotbarEmpty = hotbarItem.Empty();
            if (addrEmpty && hotbarEmpty)
                return false;
            if (addr == inventory::kOutput) {
                if (addrEmpty || craftedRecipe < 0 || craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                if ((!hotbarEmpty && !SameStack(RawLocked(hotbar), RawLocked(inventory::kOutput))) ||
                    hotbarItem.count + addressItem.count > inventory::VanillaStackLimit(addressItem.name) ||
                    LockedInSlot(RawLocked(hotbar)))
                    return false;
                const session::ItemStackInfo outInfo = addressItem;
                ItemV4 outRaw = RawLocked(addr);
                mover.CraftPrelude(outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                                   game.inventoryWindow.workbenchOpen);
                game.inventory.output = outInfo;
                extraRaw[inventory::kOutput - 36] = outRaw;
                extraRaw[inventory::kOutput - 36].stackId = r.requestId;
                extraRaw[inventory::kOutput - 36].hasStackId = true;
                const bool ok = mover.QuickMove(inventory::kOutput, {{hotbar, hotbar}});
                game.inventory.output = session::ItemStackInfo{};
                extraRaw[inventory::kOutput - 36] = ItemV4{};
                RecomputeOutputLocked();
                return ok;
            }
            const auto fits = [&](const session::ItemStackInfo& item) {
                if (item.Empty())
                    return true;
                if (addr >= inventory::kArmor0 && addr < inventory::kOffhand)
                    return ArmorSlotOf(item.name) == addr - inventory::kArmor0;
                if (addr == inventory::kOffhand)
                    return OffhandAllowed(item.name);
                if (addr == inventory::kHorse0)
                    return item.name.contains("saddle");
                if (addr == inventory::kHorse0 + 1)
                    return item.name.contains("horse_armor") || item.name.contains("carpet");
                if (game.inventory.furnaceKind >= 0 && addr == inventory::kChest0 + 2)
                    return false;
                return true;
            };
            if (!fits(hotbarItem))
                return false;
            if (hotbarEmpty)
                mover.Move(addr, hotbar, addressItem.count);
            else if (addrEmpty)
                mover.Move(hotbar, addr, hotbarItem.count);
            else
                mover.Swap(hotbar, addr);
            if (game.IsCraftAddr(addr))
                RecomputeOutputLocked();
            return true;
        });
    }

    void bedrock::InventoryState::SwapOffhand(int addr) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kOffhand ||
            addr == inventory::kCursor || addr == inventory::kOutput)
            return;
        Enqueue([this, addr](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(game.inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            const auto& slotItem = InfoLocked(addr);
            const auto& offhandItem = InfoLocked(inventory::kOffhand);
            if (slotItem.Empty() && offhandItem.Empty())
                return false;
            if (!slotItem.Empty() && !OffhandAllowed(slotItem.name))
                return false;
            if (!offhandItem.Empty() && addr >= inventory::kArmor0 && addr < inventory::kOffhand &&
                ArmorSlotOf(offhandItem.name) != addr - inventory::kArmor0)
                return false;
            mover.Swap(addr, inventory::kOffhand);
            if (game.IsCraftAddr(addr))
                RecomputeOutputLocked();
            return true;
        });
    }

    void bedrock::InventoryState::SwapOffhand() {
        int slot = 0;
        {
            std::lock_guard lock(game.statusMutex);
            slot = std::clamp(game.inventory.selected, 0, 8);
        }
        SwapOffhand(slot);
    }

    void bedrock::InventoryState::Spread(const std::vector<int>& slots, int mode) {
        if (slots.empty())
            return;
        Enqueue([this, slots, mode](ItemStackRequest& r) {
            InventoryMover mover{*this, r};
            auto& cursor = InfoLocked(inventory::kCursor);
            if (cursor.Empty())
                return false;
            const ItemV4 cursorRaw = RawLocked(inventory::kCursor);
            const int max = inventory::VanillaStackLimit(cursor.name);
            std::vector<int> valid;
            for (int a : slots) {
                if (a < 0 || (a >= inventory::kPlayerSlots && a < inventory::kChest0) ||
                    a >= inventory::kTotal || a == inventory::kCursor || a == inventory::kOutput)
                    continue;
                if (a >= inventory::kArmor0 && a < inventory::kOffhand &&
                    ArmorSlotOf(cursor.name) != a - inventory::kArmor0)
                    continue;
                if (a == inventory::kOffhand && !OffhandAllowed(cursor.name))
                    continue;
                const session::ItemStackInfo& slotItem = InfoLocked(a);
                if (!slotItem.Empty() && !SameStack(RawLocked(a), cursorRaw))
                    continue;
                if (a >= inventory::kChest0 &&
                    (!(game.inventory.chestOpen || game.inventory.furnaceKind >= 0) ||
                     a - inventory::kChest0 >= game.inventory.chestSlots ||
                     (game.inventory.furnaceKind >= 0 && a == inventory::kChest0 + 2)))
                    continue;
                if (std::ranges::find(valid, a) == valid.end())
                    valid.push_back(a);
            }
            if (valid.empty())
                return false;
            const int total = cursor.count;
            const int each = mode == 1 ? 1 : std::max(1, total / static_cast<int>(valid.size()));
            for (int a : valid) {
                if (InfoLocked(inventory::kCursor).Empty())
                    break;
                const int room = max - InfoLocked(a).count;
                const int n = std::min({each, room, InfoLocked(inventory::kCursor).count});
                if (n <= 0)
                    continue;
                mover.Move(inventory::kCursor, a, n);
            }
            for (int a : valid)
                if (game.IsCraftAddr(a)) {
                    RecomputeOutputLocked();
                    break;
                }
            return !r.actions.empty();
        });
    }

}
