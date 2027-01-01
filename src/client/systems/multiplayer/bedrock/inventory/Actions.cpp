#include "client/systems/multiplayer/OffhandParity.hpp"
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
    using inventory::SameRaw;
    using inventory::SameStack;
    namespace bedrock::actions {
        int StackLimit(const std::string& full) {
            return ServerBlocks::Instance().ItemRules(full).maxStack;
        }

        int ArmorSlotOf(const std::string& full) {
            return static_cast<int>(ServerBlocks::Instance().ItemRules(full).armorSlot);
        }

        bool OffhandAllowed(const std::string& full, bool parity) {
            return offhand::Allowed(full, parity);
        }

        const std::vector<uint8_t>* NbtOf(const ItemV4& item) {
            if (const auto* with = std::get_if<ItemExtraDataWithBlockingTick>(&item.extra))
                return with->nbt ? &with->nbt->nbt.bytes : nullptr;
            if (const auto* without = std::get_if<ItemExtraDataWithoutBlockingTick>(&item.extra))
                return without->nbt ? &without->nbt->nbt.bytes : nullptr;
            return nullptr;
        }

        bool LockedInSlot(const ItemV4& raw) {
            const auto* nbt = NbtOf(raw);
            return nbt && ParseItemNbt(*nbt).lockedInSlot;
        }

        uint8_t LegacyActionId(ItemStackRequestActionsEntryTypeId id) {
            // Legacy protocols insert PlaceInContainer and TakeOutContainer
            // between Create and LabTableCombine.
            constexpr auto firstShifted = ItemStackRequestActionsEntryTypeId::LabTableCombine;
            const auto value = static_cast<uint32_t>(id);
            return static_cast<uint8_t>(id >= firstShifted ? value + 2 : value);
        }

        void NameByRequest(ItemV4& raw, const ItemStackRequest& request) {
            raw.stackId = request.requestId;
            raw.hasStackId = true;
        }
    }

    void bedrock::InventoryState::StackAddress(StackRequestSlotInfo& s, int a, const ItemV4& raw) {
        auto& slots = game.Carried().inventory;

        using C = ContainerSlotType;
        C type = a < inventory::kHotbarCount ? C::Hotbar : C::Inventory;
        int slot = a;
        if (a >= inventory::kArmor0 && a < inventory::kOffhand) {
            type = C::Armor;
            slot = a - inventory::kArmor0;
        } else if (a == inventory::kOffhand) {
            type = C::Offhand;
            slot = 1;
        } else if (a >= inventory::kCraft0 && a < inventory::kOutput) {
            type = C::CraftingInput;
            slot = inventory::kPersonalGridSlot + a - inventory::kCraft0;
        } else if (a >= inventory::kWork0 && a < inventory::kPlayerSlots) {
            type = C::CraftingInput;
            slot = inventory::kWorkbenchGridSlot + a - inventory::kWork0;
        } else if (a == inventory::kCursor) {
            type = C::Cursor;
            slot = 0;
        } else if (a >= inventory::kChest0 && a < inventory::kChest0 + 3 && slots.furnaceKind >= 0) {
            const int furnaceSlot = a - inventory::kChest0;
            type = furnaceSlot == 1         ? C::FurnaceFuel
                   : furnaceSlot == 2       ? C::FurnaceOutput
                   : slots.furnaceKind == 1 ? C::BlastFurnaceIngredient
                   : slots.furnaceKind == 2 ? C::SmokerIngredient
                                            : C::FurnaceIngredient;
            slot = furnaceSlot;
        } else if (slots.smithingOpen && a >= inventory::kChest0 &&
                   a < inventory::kChest0 + inventory::kSmithingSlots) {
            constexpr C types[]{C::SmithingTableTemplate, C::SmithingTableInput, C::SmithingTableMaterial};
            type = types[a - inventory::kChest0];
            slot = inventory::kSmithingUiSlots[a - inventory::kChest0];
        } else if (slots.beaconOpen && a == inventory::kChest0) {
            type = C::BeaconPayment;
            slot = inventory::kBeaconUiSlot;
        } else if (a >= inventory::kChest0 && a < inventory::kTotal) {
            type = chestSlotType;
            slot = a - inventory::kChest0;
        } else if (a >= inventory::kHorse0 && a < inventory::kChest0) {
            const int horseSlot = a - inventory::kHorse0;
            if (horseSlot < inventory::kHorseEquipmentCount) {
                type = C::HorseEquip;
                slot = horseSlot;
            } else {
                type = C::Container;
                slot = horseSlot - inventory::kHorseEquipmentCount;
            }
        }
        s.slotType.containerId = type;
        s.slotType.dynamicContainerId.reset();
        // Menus of servers have hundreds of slots. The game sends the low byte, the stack ID tells the rest.
        s.slot = static_cast<uint8_t>(slot);
        s.stackId = raw.stackId.value_or(0);
    }

    bool bedrock::InventoryState::Refuses(int address, const session::ItemStackInfo& item) const {
        if (address < inventory::kChest0 || address >= inventory::kTotal || item.Empty())
            return false;
        if (game.Carried().inventory.beaconOpen)
            return address != inventory::kChest0 || !PaysBeacon(item);
        if (game.Carried().inventory.smithingOpen) {
            const auto slot = static_cast<size_t>(address - inventory::kChest0);
            return slot >= inventory::kSmithingSlots ||
                   std::ranges::none_of(smithingRecipes, [&](const SmithingRecipe& recipe) {
                       return recipe.in[slot].Matches(item);
                   });
        }
        return chestSlotType == ContainerSlotType::Shulker && item.name.ends_with("shulker_box");
    }

    bool bedrock::InventoryState::InventoryMover::Move(int src, int dst, int n) {
        if (src == dst || items.Refuses(dst, items.Info(src)))
            return false;
        auto& sourceInfo = items.Info(src);
        auto& destinationInfo = items.Info(dst);
        auto& sourceRaw = items.Raw(src);
        auto& destinationRaw = items.Raw(dst);
        if (sourceInfo.Empty() || sourceRaw.networkId == 0 || sourceRaw.count != sourceInfo.count ||
            destinationRaw.count != destinationInfo.count ||
            (destinationInfo.Empty() != (destinationRaw.networkId == 0)) || LockedInSlot(sourceRaw) ||
            LockedInSlot(destinationRaw) ||
            (!destinationInfo.Empty() && !SameStack(sourceRaw, destinationRaw)))
            return false;
        n = inventory::TransferCount(n, sourceInfo.count, destinationInfo.count,
                                     items.CapacityOf(dst, StackLimit(sourceInfo.name)));
        if (n == 0)
            return false;
        ItemStackRequestActionsEntry action;
        const ItemStackRequestActionsEntryTypeId type = dst == inventory::kCursor
                                                            ? ItemStackRequestActionsEntryTypeId::Take
                                                            : ItemStackRequestActionsEntryTypeId::Place;
        action.typeId = type;
        action.legacyTypeId = LegacyActionId(type);
        action.count = static_cast<uint8_t>(n);
        if (src == inventory::kOutput)
            action.source = inventory::OutputSource(request, items.game.ServerBrand(),
                                                    items.game.Carried().inventory.smithingOpen);
        else
            items.StackAddress(action.source, src, sourceRaw);
        items.StackAddress(action.destination, dst, destinationRaw);
        // A stack that finds its own place in the inventory goes to the hotbar and the rest as one.
        if (quickMoving && src >= inventory::kInventoryCount && dst < inventory::kInventoryCount)
            action.destination.slotType.containerId = ContainerSlotType::HotbarAndInventory;
        request.actions.push_back(action);
        const bool renames = !items.legacyInventory;
        if (destinationInfo.Empty()) {
            const bool split = n != sourceInfo.count;
            destinationInfo = sourceInfo;
            destinationRaw = sourceRaw;
            destinationInfo.count = n;
            destinationRaw.count = static_cast<uint16_t>(n);
            if (split || renames)
                NameByRequest(destinationRaw, request);
        } else {
            destinationInfo.count += n;
            destinationRaw.count = static_cast<uint16_t>(destinationRaw.count + n);
            if (renames)
                NameByRequest(destinationRaw, request);
        }
        sourceInfo.count -= n;
        sourceRaw.count = static_cast<uint16_t>(sourceRaw.count - n);
        if (sourceInfo.count <= 0) {
            sourceInfo = session::ItemStackInfo{};
            sourceRaw = ItemV4{};
        } else if (renames) {
            NameByRequest(sourceRaw, request);
        }
        return true;
    }

    bool bedrock::InventoryState::InventoryMover::Swap(int a, int b) {
        if (a == b || items.Raw(a).count != items.Info(a).count ||
            items.Raw(b).count != items.Info(b).count || LockedInSlot(items.Raw(a)) ||
            LockedInSlot(items.Raw(b)) || items.Refuses(b, items.Info(a)) ||
            items.Refuses(a, items.Info(b)) ||
            items.Info(a).count > items.CapacityOf(b, StackLimit(items.Info(a).name)) ||
            items.Info(b).count > items.CapacityOf(a, StackLimit(items.Info(b).name)))
            return false;
        ItemStackRequestActionsEntry act;
        act.typeId = ItemStackRequestActionsEntryTypeId::Swap;
        act.legacyTypeId = LegacyActionId(act.typeId);
        items.StackAddress(act.source, a, items.Raw(a));
        items.StackAddress(act.destination, b, items.Raw(b));
        request.actions.push_back(act);
        std::swap(items.Info(a), items.Info(b));
        std::swap(items.Raw(a), items.Raw(b));
        if (!items.legacyInventory)
            for (ItemV4* raw : {&items.Raw(a), &items.Raw(b)})
                if (raw->count != 0)
                    NameByRequest(*raw, request);
        return true;
    }

    bool bedrock::InventoryState::InventoryMover::QuickMove(int src,
                                                            const std::vector<std::pair<int, int>>& ranges,
                                                            int limit) {
        auto& sourceInfo = items.Info(src);
        if (sourceInfo.Empty())
            return false;
        quickMoving = true;
        const int max = StackLimit(sourceInfo.name);
        const int initial = sourceInfo.count;
        const int target = limit < 0 ? 0 : std::max(0, initial - limit);
        // Fill matching stacks before occupying empty slots, preserving range order.
        for (int pass = 0; pass < 2 && sourceInfo.count > target; pass++)
            for (const auto& [from, to] : ranges)
                for (int d = from; d <= to && sourceInfo.count > target; d++) {
                    if (d == src)
                        continue;
                    auto& destinationInfo = items.Info(d);
                    if (pass == 0) {
                        if (destinationInfo.Empty() || !SameStack(items.Raw(d), items.Raw(src)) ||
                            destinationInfo.count >= max)
                            continue;
                        Move(src, d, std::min(sourceInfo.count - target, max - destinationInfo.count));
                    } else if (destinationInfo.Empty()) {
                        Move(src, d, std::min(sourceInfo.count - target, max));
                    }
                }
        quickMoving = false;
        return sourceInfo.count < initial;
    }

    void bedrock::InventoryState::InventoryMover::CraftPrelude(session::ItemStackInfo outInfo,
                                                               const ItemV4& outRaw, uint32_t recipeId,
                                                               uint8_t crafts) {
        ItemStackRequestActionsEntry craft;
        craft.typeId = ItemStackRequestActionsEntryTypeId::CraftRecipe;
        craft.legacyTypeId = LegacyActionId(craft.typeId);
        craft.recipeNetworkId = recipeId;
        craft.timesCrafted = crafts;
        request.actions.push_back(craft);
        ItemStackRequestActionsEntry results;
        results.typeId = ItemStackRequestActionsEntryTypeId::ResultsDeprecated;
        results.legacyTypeId = LegacyActionId(results.typeId);
        ItemStackRequestInstanceDescriptor descriptor;
        descriptor.type = ItemStackRequestInstanceDescriptorType::Name;
        descriptor.legacyType = 1;
        descriptor.name = outInfo.name;
        descriptor.metadata = static_cast<int32_t>(outRaw.metadata);
        descriptor.count = static_cast<int16_t>(outInfo.count);
        descriptor.blockRuntimeId = outRaw.blockRuntimeId;
        results.resultItems.push_back(descriptor);
        results.timesCrafted = crafts;
        request.actions.push_back(results);
        const auto [first, count] = items.CraftInputs();
        for (int address = first; address < first + count; ++address) {
            if (items.Info(address).Empty())
                continue;
            ItemStackRequestActionsEntry consume;
            consume.typeId = ItemStackRequestActionsEntryTypeId::Consume;
            consume.legacyTypeId = LegacyActionId(consume.typeId);
            consume.count = crafts;
            items.StackAddress(consume.source, address, items.Raw(address));
            request.actions.push_back(consume);
            auto& ingredient = items.Info(address);
            auto& rawIngredient = items.Raw(address);
            ingredient.count -= crafts;
            rawIngredient.count = static_cast<uint16_t>(rawIngredient.count - crafts);
            if (ingredient.count <= 0) {
                ingredient = session::ItemStackInfo{};
                rawIngredient = ItemV4{};
            } else if (!items.legacyInventory) {
                NameByRequest(rawIngredient, request);
            }
        }
    }

}
