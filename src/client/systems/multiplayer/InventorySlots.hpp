#pragma once
#include "protocol/Types.hpp"
#include <string_view>

namespace perlin::inventory {

    inline constexpr int kHotbarCount = 9;
    inline constexpr int kMainCount = 27;
    inline constexpr int kInventoryCount = kHotbarCount + kMainCount;
    inline constexpr int kArmor0 = kInventoryCount;
    inline constexpr int kOffhand = 40;
    inline constexpr int kCraft0 = 41;
    inline constexpr int kOutput = 45;
    inline constexpr int kCursor = 46;
    inline constexpr int kWork0 = 47;
    inline constexpr int kPlayerSlots = 56;
    inline constexpr int kExtraCount = kPlayerSlots - kInventoryCount;

    inline constexpr int kHorse0 = kPlayerSlots;
    inline constexpr int kHorseCount = 17;
    inline constexpr int kHorseEquipmentCount = 2;
    inline constexpr int kChest0 = kHorse0 + kHorseCount;
    inline constexpr int kChestCount = 54;
    inline constexpr int kMaxContainerSlots = 1024;
    // Requests and answers name a slot with one byte, larger numbers wrap.
    inline constexpr int kStackRequestSlots = 256;
    inline constexpr int kTotal = kChest0 + kMaxContainerSlots;

    // Bedrock numbers both crafting grids in the UI container. Stack
    // requests and legacy transactions use the same offsets.
    inline constexpr int kPersonalGridSlot = 28;
    inline constexpr int kWorkbenchGridSlot = 32;
    inline constexpr int kCreatedItemSlot = 50;

    // The container slots of an open smithing table, in the order of its recipes.
    enum SmithingSlot { kSmithingTemplate, kSmithingBase, kSmithingAddition, kSmithingSlots };
    // Where the UI container keeps them.
    inline constexpr int kSmithingUiSlots[kSmithingSlots]{53, 51, 52};

    constexpr bool IsCraftAddr(int address) {
        return (address >= kCraft0 && address < kOutput) || (address >= kWork0 && address < kPlayerSlots);
    }

    constexpr int CraftingInputAddress(int slot) {
        constexpr int workbenchCells = kPlayerSlots - kWork0;
        if (slot >= kPersonalGridSlot && slot < kWorkbenchGridSlot)
            return kCraft0 + slot - kPersonalGridSlot;
        if (slot >= kWorkbenchGridSlot && slot < kWorkbenchGridSlot + workbenchCells)
            return kWork0 + slot - kWorkbenchGridSlot;
        return -1;
    }

    // The payment of a beacon is the only slot of its container.
    inline constexpr int kBeaconUiSlot = 27;

    // The container address of a smithing slot of the UI container, or -1.
    constexpr int SmithingInputAddress(int slot) {
        for (int i = 0; i < kSmithingSlots; ++i)
            if (kSmithingUiSlots[i] == slot)
                return kChest0 + i;
        return -1;
    }

    inline proto::StackRequestSlotInfo OutputSource(const proto::ItemStackRequest& request,
                                                    std::string_view serverBrand, bool smithing = false) {
        using C = proto::ContainerSlotType;
        using A = proto::ItemStackRequestActionsEntryTypeId;
        // Perlite validates slot 50 against the action that produced it. Other Bedrock
        // servers use the shared created-item container for both kinds of output.
        const bool recipe = !request.actions.empty() && request.actions.front().typeId == A::CraftRecipe;
        proto::StackRequestSlotInfo source;
        source.slotType.containerId = !recipe || serverBrand != "Perlite" ? C::CreativeOutput
                                      : smithing                          ? C::SmithingTableResult
                                                                          : C::CraftingOutput;
        source.slot = kCreatedItemSlot;
        source.stackId = request.requestId;
        return source;
    }

    struct ContainerState {
        bool chestOpen = false;
        bool horseOpen = false;
        int furnaceKind = -1;
        int chestSlots = kChestCount;
        bool smithingOpen = false;
        bool beaconOpen = false;
    };

    // A single slot update establishes a lower bound, not the size of the whole window.
    constexpr int PendingSlotCount(int current, int received, bool whole, bool furnace) {
        if (furnace || received <= 0)
            return current;
        return whole || received > current ? received : current;
    }

    constexpr int ResponseAddress(proto::ContainerSlotType type, int slot, const ContainerState& state) {
        using C = proto::ContainerSlotType;
        if (slot < 0 || slot >= kStackRequestSlots)
            return -1;
        switch (type) {
        case C::HotbarAndInventory:
            return slot < kInventoryCount ? slot : -1;
        case C::Hotbar:
            return slot < kHotbarCount ? slot : -1;
        case C::Inventory:
            // Counted from the start of the hotbar, as in the requests.
            return slot >= kHotbarCount && slot < kInventoryCount ? slot : -1;
        case C::Armor:
            return slot < 4 ? kArmor0 + slot : -1;
        case C::Offhand:
            return slot <= 1 ? kOffhand : -1;
        case C::CraftingInput:
            return CraftingInputAddress(slot);
        case C::CraftingOutput:
        case C::CreativeOutput:
        case C::SmithingTableResult:
            return kOutput;
        case C::Cursor:
            return slot == 0 ? kCursor : -1;
        case C::FurnaceIngredient:
        case C::BlastFurnaceIngredient:
        case C::SmokerIngredient:
            return state.furnaceKind >= 0 && slot == 0 ? kChest0 : -1;
        case C::FurnaceFuel:
            return state.furnaceKind >= 0 && slot == 1 ? kChest0 + 1 : -1;
        case C::FurnaceOutput:
            return state.furnaceKind >= 0 && slot == 2 ? kChest0 + 2 : -1;
        case C::SmithingTableTemplate:
        case C::SmithingTableInput:
        case C::SmithingTableMaterial:
            return state.smithingOpen ? SmithingInputAddress(slot) : -1;
        case C::BeaconPayment:
            return state.beaconOpen && slot == kBeaconUiSlot ? kChest0 : -1;
        case C::HorseEquip:
            return state.horseOpen && slot < kHorseEquipmentCount ? kHorse0 + slot : -1;
        case C::Container:
            if (state.horseOpen)
                return slot < kHorseCount - kHorseEquipmentCount ? kHorse0 + kHorseEquipmentCount + slot : -1;
            [[fallthrough]];
        case C::Shulker:
        case C::Barrel:
        case C::VirtualContainer:
            return state.chestOpen && slot < state.chestSlots ? kChest0 + slot : -1;
        default:
            return -1;
        }
    }

}
