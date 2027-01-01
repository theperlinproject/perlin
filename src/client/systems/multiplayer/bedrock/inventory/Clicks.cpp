#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/item/Items.hpp"
#include "world/movement/StatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include <memory>
#include <utility>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameStack;

    namespace {
        constexpr int kFurnaceInput = inventory::kChest0;
        constexpr int kFurnaceFuel = inventory::kChest0 + 1;
        constexpr int kFurnaceOutput = inventory::kChest0 + 2;
        constexpr int kHorseStorage = inventory::kHorse0 + inventory::kHorseEquipmentCount;
        constexpr int kMaxCraftsPerRequest = 64;
        constexpr int kSpreadOnePerSlot = 1;
        constexpr auto kSwapOpenTimeout = std::chrono::seconds(1);
    }

    void bedrock::InventoryState::ClickSlot(int addr, bool right) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor)
            return;
        Enqueue([this, addr, right](ItemStackRequest& request) {
            if (!ContainerSlotAvailable(game.Carried().inventory, addr))
                return false;
            InventoryMover mover{*this, request};
            auto& slotItem = Info(addr);
            auto& cursor = Info(inventory::kCursor);
            const ItemV4& slotRaw = Raw(addr);
            const ItemV4& cursorRaw = Raw(inventory::kCursor);
            if (addr == inventory::kOutput) {
                if (slotItem.Empty() || !craftedRecipe)
                    return false;
                if (!cursor.Empty() && (!SameStack(cursorRaw, slotRaw) ||
                                        cursor.count + slotItem.count > StackLimit(cursor.name)))
                    return false;
                const session::ItemStackInfo outInfo = slotItem;
                const ItemV4 outRaw = slotRaw;
                mover.CraftPrelude(outInfo, outRaw, *craftedRecipe);
                mover.SetRequestOutput(outInfo, outRaw);
                const bool moved = mover.Move(inventory::kOutput, inventory::kCursor, outInfo.count);
                RecomputeOutput();
                return moved;
            }
            const bool cursorEmpty = cursor.Empty(), slotEmpty = slotItem.Empty();
            if (game.Carried().inventory.furnaceKind >= 0 && addr == kFurnaceOutput && !cursorEmpty &&
                (slotEmpty || !SameStack(slotRaw, cursorRaw)))
                return false;
            if (!cursorEmpty) {
                if (addr >= inventory::kArmor0 && addr < inventory::kOffhand &&
                    ArmorSlotOf(cursor.name) != addr - inventory::kArmor0)
                    return false;
                if (addr == inventory::kOffhand && !OffhandAllowed(cursor.name, game.Carried().offhandParity))
                    return false;
                if (addr == inventory::kHorse0 && !cursor.name.contains("saddle"))
                    return false;
                if (addr == inventory::kHorse0 + 1 && !cursor.name.contains("horse_armor") &&
                    !cursor.name.contains("carpet"))
                    return false;
            }
            const int stackLimit = cursorEmpty ? 64 : StackLimit(cursor.name);
            if (cursorEmpty) {
                if (slotEmpty)
                    return false;
                const int pickup = right ? (slotItem.count + 1) / 2 : slotItem.count;
                mover.Move(addr, inventory::kCursor, pickup);
            } else if (slotEmpty) {
                mover.Move(inventory::kCursor, addr, right ? 1 : cursor.count);
            } else if (!SameStack(slotRaw, cursorRaw)) {
                mover.Swap(inventory::kCursor, addr);
            } else if (right) {
                if (slotItem.count >= stackLimit)
                    return false;
                mover.Move(inventory::kCursor, addr, 1);
            } else {
                const int count = std::min(cursor.count, stackLimit - slotItem.count);
                if (count <= 0)
                    return false;
                mover.Move(inventory::kCursor, addr, count);
            }
            if (FeedsOutput(addr))
                RecomputeOutput();
            return !request.actions.empty();
        });
    }

    void bedrock::InventoryState::ShiftClick(int addr) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor)
            return;
        Enqueue([this, addr](ItemStackRequest& request) {
            auto& slots = game.Carried().inventory;

            if (!ContainerSlotAvailable(game.Carried().inventory, addr))
                return false;
            InventoryMover mover{*this, request};
            auto& slotItem = Info(addr);
            if (slotItem.Empty())
                return false;
            const std::vector<std::pair<int, int>> mainThenHotbar = {kMainRange, kHotbarRange};
            bool ok = false;
            if (addr == inventory::kOutput) {
                if (!craftedRecipe)
                    return false;
                session::ItemStackInfo outInfo = slotItem;
                ItemV4 outRaw = Raw(addr);
                int room = 0;
                for (int d = 0; d < inventory::kInventoryCount; ++d) {
                    const auto& dst = Info(d);
                    const auto& raw = Raw(d);
                    if (raw.count == dst.count && dst.Empty() == (raw.networkId == 0) && !LockedInSlot(raw) &&
                        (dst.Empty() || SameStack(raw, outRaw)))
                        room += std::max(0, StackLimit(outInfo.name) - dst.count);
                }
                // Perlite accepts up to 64 recipe executions in one request. A
                // normal crafting-grid stack also holds at most 64 ingredients.
                // A smithing table changes one piece at a time.
                int crafts = std::min(slots.smithingOpen ? 1 : kMaxCraftsPerRequest, room / outInfo.count);
                const auto [first, count] = CraftInputs();
                for (int input = first; input < first + count; ++input) {
                    const auto& stack = Info(input);
                    if (!stack.Empty()) {
                        const auto& raw = Raw(input);
                        if (raw.networkId == 0 || raw.count != stack.count || LockedInSlot(raw))
                            return false;
                        crafts = std::min(crafts, stack.count);
                    }
                }
                if (crafts == 0)
                    return false;
                mover.CraftPrelude(outInfo, outRaw, *craftedRecipe, static_cast<uint8_t>(crafts));
                outInfo.count *= crafts;
                outRaw.count = static_cast<uint16_t>(outInfo.count);
                mover.SetRequestOutput(outInfo, outRaw);
                ok = mover.QuickMove(inventory::kOutput, {kHotbarRange, kMainRange}) && slots.output.Empty();
                mover.ClearRequestOutput();
                RecomputeOutput();
                return ok;
            }
            if (addr >= inventory::kChest0) {
                ok = mover.QuickMove(addr, {kHotbarRange, kMainRange});
            } else if (addr < inventory::kInventoryCount && slots.furnaceKind >= 0) {
                constexpr std::string_view kNamespace = "minecraft:";
                const std::string itemName = slotItem.name.starts_with(kNamespace)
                                                 ? slotItem.name.substr(kNamespace.size())
                                                 : slotItem.name;
                const bool fuel = itemName == "coal" || itemName == "charcoal" || itemName == "coal_block" ||
                                  itemName == "lava_bucket" || itemName == "blaze_rod" ||
                                  itemName == "stick" || itemName.ends_with("_planks") ||
                                  itemName.contains("_log") || itemName == "dried_kelp_block" ||
                                  itemName == "bamboo";
                const int target = fuel ? kFurnaceFuel : kFurnaceInput;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (const int target = addr < inventory::kInventoryCount ? SmithingSlotFor(slotItem) : -1;
                       target >= 0) {
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < inventory::kInventoryCount && slots.beaconOpen && PaysBeacon(slotItem)) {
                ok = mover.QuickMove(addr, {{inventory::kChest0, inventory::kChest0}});
            } else if (addr < inventory::kInventoryCount && slots.chestOpen && slots.chestSlots > 0) {
                ok = mover.QuickMove(addr, {{inventory::kChest0, inventory::kChest0 + slots.chestSlots - 1}});
            } else if (addr >= inventory::kHorse0) {
                ok = mover.QuickMove(addr, mainThenHotbar);
            } else if (addr < inventory::kInventoryCount && slots.horseOpen &&
                       ((slotItem.name.contains("saddle") && slots.horse[0].Empty()) ||
                        ((slotItem.name.contains("horse_armor") || slotItem.name.contains("carpet")) &&
                         slots.horse[1].Empty()))) {
                const int target =
                    slotItem.name.contains("saddle") ? inventory::kHorse0 : inventory::kHorse0 + 1;
                ok = mover.QuickMove(addr, {{target, target}});
            } else if (addr < inventory::kInventoryCount && slots.horseOpen && slots.horseChestSlots > 0) {
                ok = mover.QuickMove(addr, {{kHorseStorage, kHorseStorage - 1 + slots.horseChestSlots}});
            } else if (addr < inventory::kInventoryCount) {
                const int slot = ArmorSlotOf(slotItem.name);
                if (slot >= 0 && Info(inventory::kArmor0 + slot).Empty())
                    ok = mover.QuickMove(addr, {{inventory::kArmor0 + slot, inventory::kArmor0 + slot}});
                if (items::find(slotItem.name).quickMovesToOffhand)
                    ok = mover.QuickMove(addr, {{inventory::kOffhand, inventory::kOffhand}});
                if (!slotItem.Empty())
                    ok |= mover.QuickMove(addr, addr < inventory::kHotbarCount
                                                    ? std::vector<std::pair<int, int>>{kMainRange}
                                                    : std::vector<std::pair<int, int>>{kHotbarRange});
            } else {
                ok = mover.QuickMove(addr, mainThenHotbar);
            }
            if (FeedsOutput(addr))
                RecomputeOutput();
            if (!ok)
                Log("inventory",
                    "shift click moved nothing: slot {} has {} x{} (sent as x{}), locked {}, chest {}", addr,
                    slotItem.name, slotItem.count, Raw(addr).count, LockedInSlot(Raw(addr)), slots.chestOpen);
            return ok;
        });
    }

    void bedrock::InventoryState::AutoPlaceOne(int addr) {
        if (addr < inventory::kChest0 || addr >= inventory::kTotal)
            return;
        Enqueue([this, addr](ItemStackRequest& request) {
            if (!ContainerSlotAvailable(game.Carried().inventory, addr))
                return false;
            InventoryMover mover{*this, request};
            return mover.QuickMove(addr, {kHotbarRange, kMainRange}, 1);
        });
    }

    bool bedrock::InventoryState::SelectHotbarSlot(int slot) {
        if (slot < 0 || slot >= inventory::kHotbarCount)
            return false;
        game.Carried().inventory.selected = slot;
        return game.bedrockPlayer.ReportEquipment();
    }

    void bedrock::InventoryState::HotbarKey(int addr, int hotbar) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kCursor || hotbar < 0 ||
            hotbar >= inventory::kHotbarCount || addr == hotbar)
            return;
        Enqueue([this, addr, hotbar](ItemStackRequest& request) {
            if (!ContainerSlotAvailable(game.Carried().inventory, addr))
                return false;
            InventoryMover mover{*this, request};
            const session::ItemStackInfo addressItem = Info(addr), hotbarItem = Info(hotbar);
            const bool addrEmpty = addressItem.Empty(), hotbarEmpty = hotbarItem.Empty();
            if (addrEmpty && hotbarEmpty)
                return false;
            if (addr == inventory::kOutput) {
                if (addrEmpty || !craftedRecipe)
                    return false;
                if ((!hotbarEmpty && !SameStack(Raw(hotbar), Raw(inventory::kOutput))) ||
                    hotbarItem.count + addressItem.count > StackLimit(addressItem.name) ||
                    LockedInSlot(Raw(hotbar)))
                    return false;
                const session::ItemStackInfo outInfo = addressItem;
                ItemV4 outRaw = Raw(addr);
                mover.CraftPrelude(outInfo, outRaw, *craftedRecipe);
                mover.SetRequestOutput(outInfo, outRaw);
                const bool ok = mover.QuickMove(inventory::kOutput, {{hotbar, hotbar}});
                mover.ClearRequestOutput();
                RecomputeOutput();
                return ok;
            }
            const auto fits = [&](const session::ItemStackInfo& item) {
                if (item.Empty())
                    return true;
                if (addr >= inventory::kArmor0 && addr < inventory::kOffhand)
                    return ArmorSlotOf(item.name) == addr - inventory::kArmor0;
                if (addr == inventory::kOffhand)
                    return OffhandAllowed(item.name, game.Carried().offhandParity);
                if (addr == inventory::kHorse0)
                    return item.name.contains("saddle");
                if (addr == inventory::kHorse0 + 1)
                    return item.name.contains("horse_armor") || item.name.contains("carpet");
                if (game.Carried().inventory.furnaceKind >= 0 && addr == kFurnaceOutput)
                    return false;
                return true;
            };
            if (!fits(hotbarItem))
                return false;
            if (hotbarEmpty)
                mover.Move(addr, hotbar, addressItem.count);
            else if (addrEmpty)
                mover.Move(hotbar, addr, hotbarItem.count);
            else if (SameStack(Raw(addr), Raw(hotbar)) && hotbarItem.count < StackLimit(addressItem.name)) {
                if (!mover.Move(addr, hotbar, addressItem.count))
                    return false;
            } else
                mover.Swap(hotbar, addr);
            if (FeedsOutput(addr))
                RecomputeOutput();
            return true;
        });
    }

    void bedrock::InventoryState::SwapOffhand(int addr) {
        if (addr < 0 || addr >= inventory::kTotal || addr == inventory::kOffhand ||
            addr == inventory::kCursor || addr == inventory::kOutput)
            return;
        Enqueue([this, addr](ItemStackRequest& request) {
            if (!ContainerSlotAvailable(game.Carried().inventory, addr))
                return false;
            InventoryMover mover{*this, request};
            const auto& slotItem = Info(addr);
            const auto& offhandItem = Info(inventory::kOffhand);
            if (slotItem.Empty() && offhandItem.Empty())
                return false;
            if (!slotItem.Empty() && !OffhandAllowed(slotItem.name, game.Carried().offhandParity))
                return false;
            if (!offhandItem.Empty() && addr >= inventory::kArmor0 && addr < inventory::kOffhand &&
                ArmorSlotOf(offhandItem.name) != addr - inventory::kArmor0)
                return false;
            if (!offhandItem.Empty() &&
                ((addr == inventory::kHorse0 && !offhandItem.name.contains("saddle")) ||
                 (addr == inventory::kHorse0 + 1 && !offhandItem.name.contains("horse_armor") &&
                  !offhandItem.name.contains("carpet")) ||
                 (game.Carried().inventory.furnaceKind >= 0 && addr == kFurnaceOutput)))
                return false;
            // The server refuses a swap with an empty slot.
            const int count = slotItem.Empty() ? offhandItem.count : slotItem.count;
            const bool moved = slotItem.Empty()      ? mover.Move(inventory::kOffhand, addr, count)
                               : offhandItem.Empty() ? mover.Move(addr, inventory::kOffhand, count)
                                                     : mover.Swap(addr, inventory::kOffhand);
            if (!moved)
                return false;
            if (FeedsOutput(addr))
                RecomputeOutput();
            return true;
        });
    }

    void bedrock::InventoryState::SwapOffhand() {
        int slot = 0;
        slot = std::clamp(game.Carried().inventory.selected, 0, inventory::kHotbarCount - 1);
        if (legacyInventory || game.Carried().window.open) {
            SwapOffhand(slot);
            return;
        }
        const auto& held = Info(slot);
        if ((held.Empty() && Info(inventory::kOffhand).Empty()) ||
            (!held.Empty() && !OffhandAllowed(held.name, game.Carried().offhandParity)))
            return;
        // The server refuses item requests while the inventory is closed.
        if (SwapWaitsForInventory())
            return;
        offhandSwapSlot = slot;
        openedForSwap = true;
        if (!AskForInventory()) {
            offhandSwapSlot.reset();
            openedForSwap = false;
        }
    }

    bool bedrock::InventoryState::SwapWaitsForInventory() const {
        return offhandSwapSlot && ownInventoryAskedAt &&
               std::chrono::steady_clock::now() - *ownInventoryAskedAt < kSwapOpenTimeout;
    }

    void bedrock::InventoryState::FinishOffhandSwap(bool ownInventory) {
        const auto slot = std::exchange(offhandSwapSlot, std::nullopt);
        const bool closeAfter = std::exchange(openedForSwap, false);
        if (!slot || !ownInventory)
            return;
        // Set first, so that the close follows the swap even when that has to wait.
        closeWanted = closeAfter;
        SwapOffhand(*slot);
        game.PumpInventory();
    }

    bedrock::InventoryState::SpreadPlan bedrock::InventoryState::PlanSpread(const std::vector<int>& slots,
                                                                            int mode) {
        SpreadPlan plan;
        const auto& cursor = Info(inventory::kCursor);
        if (cursor.Empty())
            return plan;
        const ItemV4& cursorRaw = Raw(inventory::kCursor);
        for (int address : slots) {
            if (address < 0 || (address >= inventory::kPlayerSlots && address < inventory::kChest0) ||
                address >= inventory::kTotal || address == inventory::kCursor ||
                address == inventory::kOutput || !ContainerSlotAvailable(game.Carried().inventory, address))
                continue;
            if (address >= inventory::kArmor0 && address < inventory::kOffhand &&
                ArmorSlotOf(cursor.name) != address - inventory::kArmor0)
                continue;
            if (address == inventory::kOffhand && !OffhandAllowed(cursor.name, game.Carried().offhandParity))
                continue;
            if (Refuses(address, cursor) || (!Info(address).Empty() && !SameStack(Raw(address), cursorRaw)))
                continue;
            if (address >= inventory::kChest0 &&
                (!game.Carried().ChestOpen() ||
                 address - inventory::kChest0 >= game.Carried().inventory.chestSlots ||
                 (game.Carried().inventory.furnaceKind >= 0 && address == kFurnaceOutput)))
                continue;
            if (std::ranges::find(plan.targets, address) == plan.targets.end())
                plan.targets.push_back(address);
        }
        if (!plan.targets.empty())
            plan.each = mode == kSpreadOnePerSlot
                            ? 1
                            : std::max(1, cursor.count / static_cast<int>(plan.targets.size()));
        return plan;
    }

    bool bedrock::InventoryState::SpreadInto(const SpreadPlan& plan, size_t target,
                                             ItemStackRequest& request) {
        const auto& cursor = Info(inventory::kCursor);
        if (target >= plan.targets.size() || cursor.Empty())
            return false;
        const int address = plan.targets[target];
        const int room = StackLimit(cursor.name) - Info(address).count;
        const int count = std::min({plan.each, room, cursor.count});
        InventoryMover mover{*this, request};
        if (count <= 0 || !mover.Move(inventory::kCursor, address, count))
            return false;
        if (FeedsOutput(address))
            RecomputeOutput();
        return true;
    }

    void bedrock::InventoryState::Spread(const std::vector<int>& slots, int mode) {
        if (slots.empty())
            return;
        if (legacyInventory) {
            Enqueue([this, slots, mode](ItemStackRequest& request) {
                const SpreadPlan plan = PlanSpread(slots, mode);
                bool moved = false;
                for (size_t target = 0; target < plan.targets.size(); ++target)
                    moved |= SpreadInto(plan, target, request);
                return moved;
            });
            return;
        }
        // Like the game, every slot gets a request of its own and all of them share one packet.
        const auto plan = std::make_shared<SpreadPlan>();
        std::vector<Action> transfers;
        for (size_t target = 0; target < slots.size(); ++target)
            transfers.push_back([this, slots, mode, plan, target](ItemStackRequest& request) {
                if (target == 0)
                    *plan = PlanSpread(slots, mode);
                return SpreadInto(*plan, target, request);
            });
        EnqueueDrag(std::move(transfers));
    }
}
