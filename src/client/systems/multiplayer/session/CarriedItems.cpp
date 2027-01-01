#include "client/systems/multiplayer/session/CarriedItems.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace perlin::session {
    namespace {
        int enchantLevel(const ItemStackInfo& item, int enchant) {
            int highest = 0;
            for (const auto& [id, level] : item.enchants) {
                if (id == enchant) {
                    highest = std::max(highest, level);
                }
            }
            return highest;
        }
    }

    const ItemStackInfo* StackAt(const InventoryView& view, int address) {
        const auto in = [&](const auto& stacks, int first) -> const ItemStackInfo* {
            const int index = address - first;
            return index >= 0 && index < static_cast<int>(std::size(stacks)) ? &stacks[index] : nullptr;
        };
        if (address == inventory::kOffhand)
            return &view.offhand;
        if (address == inventory::kOutput)
            return &view.output;
        if (address == inventory::kCursor)
            return &view.cursor;
        if (address >= inventory::kChest0)
            return in(view.chest, inventory::kChest0);
        if (address >= inventory::kHorse0)
            return in(view.horse, inventory::kHorse0);
        if (address >= inventory::kWork0)
            return in(view.work, inventory::kWork0);
        if (address >= inventory::kCraft0)
            return in(view.craft, inventory::kCraft0);
        if (address >= inventory::kArmor0)
            return in(view.armor, inventory::kArmor0);
        return address >= inventory::kHotbarCount ? in(view.main, inventory::kHotbarCount)
                                                  : in(view.hotbar, 0);
    }

    const ItemStackInfo& CarriedItems::Held() const {
        return useOffhand ? inventory.offhand : inventory.hotbar[std::clamp(inventory.selected, 0, 8)];
    }

    bool CarriedItems::ChestOpen() const {
        return inventory.chestOpen || inventory.furnaceKind >= 0 || inventory.smithingOpen ||
               inventory.beaconOpen;
    }

    bool CarriedItems::ContainerJustOpened() const {
        return window.chestJustOpened || window.workbenchJustOpened;
    }

    int CarriedItems::WaterWalkSpeedEnchant(int depthStrider) const {
        int level = 0;
        for (const auto& item : inventory.armor)
            level = std::max(level, enchantLevel(item, depthStrider));
        return level;
    }

    int CarriedItems::SoulSpeedEnchant() const {
        return enchantLevel(inventory.armor[3], 36);
    }

    int CarriedItems::SwiftSneakEnchant() const {
        return enchantLevel(inventory.armor[2], 37);
    }

    void CarriedItems::SelectSlot(int slot) {
        inventory.selected = std::clamp(slot, 0, inventory::kHotbarCount - 1);
    }

    bool CarriedItems::TakeWorkbenchOpened() {
        return std::exchange(window.workbenchJustOpened, false);
    }

    bool CarriedItems::TakeChestOpened() {
        return std::exchange(window.chestJustOpened, false);
    }
}
