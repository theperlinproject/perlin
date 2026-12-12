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

    void GameSession::BedrockInvClick(int addr, bool right) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr, right](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            auto& slotItem = InvInfoLocked(addr);
            auto& cursor = InvInfoLocked(kInvCursor);
            const ItemV4& slotRaw = InvRawLocked(addr);
            const ItemV4& cursorRaw = InvRawLocked(kInvCursor);
            if (addr == kInvOutput) {
                if (slotItem.Empty() || inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                if (!cursor.Empty() &&
                    (!SameStack(cursorRaw, slotRaw) ||
                     cursor.count + slotItem.count > inventory::VanillaStackLimit(cursor.name)))
                    return false;
                const ItemStackInfo outInfo = slotItem;
                const ItemV4 outRaw = slotRaw;
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                const bool moved = mover.Move(kInvOutput, kInvCursor, outInfo.count);
                InvRecomputeOutputLocked();
                return moved;
            }
            const bool cursorEmpty = cursor.Empty(), slotEmpty = slotItem.Empty();
            if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2 && !cursorEmpty &&
                (slotEmpty || !SameStack(slotRaw, cursorRaw)))
                return false;
            if (!cursorEmpty) {
                if (addr >= kInvArmor0 && addr < kInvOffhand && ArmorSlotOf(cursor.name) != addr - kInvArmor0)
                    return false;
                if (addr == kInvOffhand && !OffhandAllowed(cursor.name))
                    return false;
                if (addr == kInvHorse0 && !cursor.name.contains("saddle"))
                    return false;
                if (addr == kInvHorse0 + 1 && !cursor.name.contains("horse_armor") &&
                    !cursor.name.contains("carpet"))
                    return false;
            }
            const int max = cursorEmpty ? 64 : inventory::VanillaStackLimit(cursor.name);
            if (!right) {
                if (cursorEmpty) {
                    if (slotEmpty)
                        return false;
                    mover.Move(addr, kInvCursor, slotItem.count);
                } else if (slotEmpty) {
                    mover.Move(kInvCursor, addr, cursor.count);
                } else if (SameStack(slotRaw, cursorRaw)) {
                    const int n = std::min(cursor.count, max - slotItem.count);
                    if (n <= 0)
                        return false;
                    mover.Move(kInvCursor, addr, n);
                } else {
                    mover.Swap(kInvCursor, addr);
                }
            } else {
                if (cursorEmpty) {
                    if (slotEmpty)
                        return false;
                    mover.Move(addr, kInvCursor, (slotItem.count + 1) / 2);
                } else if (slotEmpty) {
                    mover.Move(kInvCursor, addr, 1);
                } else if (SameStack(slotRaw, cursorRaw)) {
                    if (slotItem.count >= max)
                        return false;
                    mover.Move(kInvCursor, addr, 1);
                } else {
                    mover.Swap(kInvCursor, addr);
                }
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return !r.actions.empty();
        });
    }

    void GameSession::BedrockInvShiftClick(int addr) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            auto& slotItem = InvInfoLocked(addr);
            if (slotItem.Empty())
                return false;
            const std::vector<std::pair<int, int>> mainThenHotbar = {{9, 35}, {0, 8}};
            bool ok = false;
            if (addr == kInvOutput) {
                if (inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                ItemStackInfo outInfo = slotItem;
                ItemV4 outRaw = InvRawLocked(addr);
                int room = 0;
                for (int d = 0; d < 36; ++d) {
                    const auto& dst = InvInfoLocked(d);
                    const auto& raw = InvRawLocked(d);
                    if (raw.count == dst.count && dst.Empty() == (raw.networkId == 0) && !LockedInSlot(raw) &&
                        (dst.Empty() || SameStack(raw, outRaw)))
                        room += std::max(0, inventory::VanillaStackLimit(outInfo.name) - dst.count);
                }
                // Perlite accepts up to 64 recipe executions in one request. A
                // normal crafting-grid stack also holds at most 64 ingredients.
                int crafts = std::min(64, room / outInfo.count);
                for (int i = 0; i < (inventoryState.workbenchOpen ? 9 : 4); ++i) {
                    const int input = CraftGridAddress(inventoryState.workbenchOpen, i);
                    const auto& stack = InvInfoLocked(input);
                    if (!stack.Empty()) {
                        const auto& raw = InvRawLocked(input);
                        if (raw.networkId == 0 || raw.count != stack.count || LockedInSlot(raw))
                            return false;
                        crafts = std::min(crafts, stack.count);
                    }
                }
                if (crafts == 0)
                    return false;
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen, static_cast<uint8_t>(crafts));
                outInfo.count *= crafts;
                outRaw.count = static_cast<uint16_t>(outInfo.count);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                ok = mover.QuickMove(kInvOutput, {{0, 8}, {9, 35}}) && inventory.output.Empty();
                inventory.output = ItemStackInfo{};
                inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            if (addr >= kInvChest0) {
                ok = mover.QuickMove(addr, {{0, 8}, {9, 35}});
            } else if (addr < 36 && inventory.furnaceKind >= 0) {
                const std::string n =
                    slotItem.name.starts_with("minecraft:") ? slotItem.name.substr(10) : slotItem.name;
                const bool fuel = n == "coal" || n == "charcoal" || n == "coal_block" || n == "lava_bucket" ||
                                  n == "blaze_rod" || n == "stick" || n.ends_with("_planks") ||
                                  n.contains("_log") || n == "dried_kelp_block" || n == "bamboo";
                const int target = fuel ? kInvChest0 + 1 : kInvChest0;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && inventory.chestOpen && inventory.chestSlots > 0) {
                ok = mover.QuickMove(addr, {{kInvChest0, kInvChest0 + inventory.chestSlots - 1}});
            } else if (addr >= kInvHorse0) {
                ok = mover.QuickMove(addr, mainThenHotbar);
            } else if (addr < 36 && inventory.horseOpen &&
                       ((slotItem.name.contains("saddle") && inventory.horse[0].Empty()) ||
                        ((slotItem.name.contains("horse_armor") || slotItem.name.contains("carpet")) &&
                         inventory.horse[1].Empty()))) {
                const int target = slotItem.name.contains("saddle") ? kInvHorse0 : kInvHorse0 + 1;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < 36 && inventory.horseOpen && inventory.horseChestSlots > 0) {
                ok = mover.QuickMove(addr, {{kInvHorse0 + 2, kInvHorse0 + 1 + inventory.horseChestSlots}});
            } else if (addr < 36) {
                const int slot = ArmorSlotOf(slotItem.name);
                if (slot >= 0 && InvInfoLocked(kInvArmor0 + slot).Empty())
                    ok = mover.QuickMove(addr, {{kInvArmor0 + slot, kInvArmor0 + slot}});
                if (!ok)
                    ok = mover.QuickMove(addr, addr < 9 ? std::vector<std::pair<int, int>>{{9, 35}}
                                                        : std::vector<std::pair<int, int>>{{0, 8}});
            } else {
                ok = mover.QuickMove(addr, mainThenHotbar);
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return ok;
        });
    }

    void GameSession::BedrockInvHotbarKey(int addr, int hotbar) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor || hotbar < 0 || hotbar > 8 || addr == hotbar)
            return;
        InvEnqueue([this, addr, hotbar](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            const ItemStackInfo addressItem = InvInfoLocked(addr), hotbarItem = InvInfoLocked(hotbar);
            const bool addrEmpty = addressItem.Empty(), hotbarEmpty = hotbarItem.Empty();
            if (addrEmpty && hotbarEmpty)
                return false;
            if (addr == kInvOutput) {
                if (addrEmpty || inventoryState.craftedRecipe < 0 ||
                    inventoryState.craftedRecipe >= static_cast<int>(inventoryState.recipes.size()))
                    return false;
                if ((!hotbarEmpty && !SameStack(InvRawLocked(hotbar), InvRawLocked(kInvOutput))) ||
                    hotbarItem.count + addressItem.count > inventory::VanillaStackLimit(addressItem.name) ||
                    LockedInSlot(InvRawLocked(hotbar)))
                    return false;
                const ItemStackInfo outInfo = addressItem;
                ItemV4 outRaw = InvRawLocked(addr);
                mover.CraftPrelude(
                    outInfo, outRaw,
                    inventoryState.recipes[static_cast<size_t>(inventoryState.craftedRecipe)].netId,
                    inventoryState.workbenchOpen);
                inventory.output = outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = outRaw;
                inventoryState.extraRaw[kInvOutput - 36].stackId = r.requestId;
                inventoryState.extraRaw[kInvOutput - 36].hasStackId = true;
                const bool ok = mover.QuickMove(kInvOutput, {{hotbar, hotbar}});
                inventory.output = ItemStackInfo{};
                inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            const auto fits = [&](const ItemStackInfo& item) {
                if (item.Empty())
                    return true;
                if (addr >= kInvArmor0 && addr < kInvOffhand)
                    return ArmorSlotOf(item.name) == addr - kInvArmor0;
                if (addr == kInvOffhand)
                    return OffhandAllowed(item.name);
                if (addr == kInvHorse0)
                    return item.name.contains("saddle");
                if (addr == kInvHorse0 + 1)
                    return item.name.contains("horse_armor") || item.name.contains("carpet");
                if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2)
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
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::BedrockInvSwapOffhand(int addr) {
        if (addr < 0 || addr >= kInvTotal || addr == kInvOffhand || addr == kInvCursor || addr == kInvOutput)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (!ContainerSlotAvailable(inventory, addr))
                return false;
            InventoryMover mover{*this, r};
            const auto& slotItem = InvInfoLocked(addr);
            const auto& offhandItem = InvInfoLocked(kInvOffhand);
            if (slotItem.Empty() && offhandItem.Empty())
                return false;
            if (!slotItem.Empty() && !OffhandAllowed(slotItem.name))
                return false;
            if (!offhandItem.Empty() && addr >= kInvArmor0 && addr < kInvOffhand &&
                ArmorSlotOf(offhandItem.name) != addr - kInvArmor0)
                return false;
            mover.Swap(addr, kInvOffhand);
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::BedrockSwapOffhand() {
        int slot = 0;
        {
            std::lock_guard lock(statusMutex);
            slot = std::clamp(inventory.selected, 0, 8);
        }
        InvSwapOffhand(slot);
    }

    GameSession::CreativeCatalog GameSession::Creative() const {
        std::lock_guard lock(statusMutex);
        return creative;
    }

    uint32_t GameSession::CreativeVersion() const {
        std::lock_guard lock(statusMutex);
        return creative.version;
    }

    void GameSession::BedrockInvSpread(const std::vector<int>& slots, int mode) {
        if (slots.empty())
            return;
        InvEnqueue([this, slots, mode](ItemStackRequest& r) {
            InventoryMover mover{*this, r};
            auto& cursor = InvInfoLocked(kInvCursor);
            if (cursor.Empty())
                return false;
            const ItemV4 cursorRaw = InvRawLocked(kInvCursor);
            const int max = inventory::VanillaStackLimit(cursor.name);
            std::vector<int> valid;
            for (int a : slots) {
                if (a < 0 || (a >= kInvSlots && a < kInvChest0) || a >= kInvTotal || a == kInvCursor ||
                    a == kInvOutput)
                    continue;
                if (a >= kInvArmor0 && a < kInvOffhand && ArmorSlotOf(cursor.name) != a - kInvArmor0)
                    continue;
                if (a == kInvOffhand && !OffhandAllowed(cursor.name))
                    continue;
                const ItemStackInfo& slotItem = InvInfoLocked(a);
                if (!slotItem.Empty() && !SameStack(InvRawLocked(a), cursorRaw))
                    continue;
                if (a >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                        a - kInvChest0 >= inventory.chestSlots ||
                                        (inventory.furnaceKind >= 0 && a == kInvChest0 + 2)))
                    continue;
                if (std::ranges::find(valid, a) == valid.end())
                    valid.push_back(a);
            }
            if (valid.empty())
                return false;
            const int total = cursor.count;
            const int each = mode == 1 ? 1 : std::max(1, total / static_cast<int>(valid.size()));
            for (int a : valid) {
                if (InvInfoLocked(kInvCursor).Empty())
                    break;
                const int room = max - InvInfoLocked(a).count;
                const int n = std::min({each, room, InvInfoLocked(kInvCursor).count});
                if (n <= 0)
                    continue;
                mover.Move(kInvCursor, a, n);
            }
            for (int a : valid)
                if (IsCraftAddr(a)) {
                    InvRecomputeOutputLocked();
                    break;
                }
            return !r.actions.empty();
        });
    }

}
