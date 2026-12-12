#include "network/JavaInventory.hpp"
#include "network/Java1201Traits.hpp"

namespace perlin::java {
    namespace {
        constexpr Workstation workstations[] = {
            {WindowKind::Grindstone, "minecraft:grindstone", 3, {{{49, 19}, {49, 40}, {129, 34}}}},
            {WindowKind::Lectern, "minecraft:lectern", 1, {}},
            {WindowKind::Loom, "minecraft:loom", 4, {{{13, 26}, {33, 26}, {23, 45}, {143, 58}}}},
            {WindowKind::Smithing, "minecraft:smithing", 4, {{{8, 48}, {26, 48}, {44, 48}, {98, 48}}}},
            {WindowKind::Cartography, "minecraft:cartography_table", 3, {{{15, 15}, {15, 52}, {145, 39}}}},
            {WindowKind::Stonecutter, "minecraft:stonecutter", 2, {{{20, 33}, {143, 33}}}},
        };
    }

    const Workstation* WorkstationFor(WindowKind kind) {
        for (const auto& station : workstations) {
            if (station.kind == kind)
                return &station;
        }

        return nullptr;
    }

    const Workstation* WorkstationFor(std::string_view type) {
        for (const auto& station : workstations) {
            if (station.type == type)
                return &station;
        }

        return nullptr;
    }

    int StackLimit(int id) {
        if (id >= 4096) {
            const auto* traits = v763::ItemProperties(id - 4096);
            return traits ? traits->stackLimit : 1;
        }

        if ((id >= 256 && id <= 259) || (id >= 267 && id <= 279) || (id >= 283 && id <= 286) ||
            (id >= 290 && id <= 294) || (id >= 298 && id <= 317) || (id >= 219 && id <= 234) ||
            (id >= 2256 && id <= 2267))
            return 1;
        switch (id) {
        case 261:
        case 282:
        case 326:
        case 327:
        case 328:
        case 329:
        case 333:
        case 335:
        case 342:
        case 343:
        case 346:
        case 354:
        case 355:
        case 359:
        case 373:
        case 386:
        case 398:
        case 403:
        case 407:
        case 408:
        case 413:
        case 417:
        case 418:
        case 419:
        case 422:
        case 436:
        case 438:
        case 441:
        case 442:
        case 443:
        case 444:
        case 445:
        case 446:
        case 447:
        case 448:
        case 449:
        case 453:
            return 1;
        case 323:
        case 325:
        case 332:
        case 344:
        case 368:
        case 387:
        case 416:
        case 425:
            return 16;
        default:
            return 64;
        }
    }
    // Items with a maximum damage: their metadata is durability, not a subtype.
    bool Damageable(int id) {
        if (id >= 4096) {
            const auto* traits = v763::ItemProperties(id - 4096);
            return traits && traits->durability != 0;
        }

        return (id >= 256 && id <= 259) || id == 261 || (id >= 267 && id <= 279) ||
               (id >= 283 && id <= 286) || (id >= 290 && id <= 294) || (id >= 298 && id <= 317) ||
               id == 346 || id == 359 || id == 398 || id == 442 || id == 443;
    }

    void Inventory::ResetPlayer() {
        Close();
        player = {};

        action = playerAction = 0;
    }

    int Inventory::Size() const {
        if (kind == WindowKind::Lectern)
            return Own();

        if (window)
            return static_cast<int>(container.size()) + 36;

        return PlayerSize();
    }

    int Inventory::Own() const {
        return window ? static_cast<int>(container.size()) : 9;
    }

    int Inventory::PlayerWire(int slot) const {
        if (kind == WindowKind::Lectern || slot < 0)
            return -1;

        if (!window)
            return slot < Size() ? slot : -1;

        if (slot < 9 || slot >= 45)
            return -1;

        return Own() + slot - 9;
    }

    Slot* Inventory::At(int slot) {
        if (slot < 0 || slot >= Size())
            return nullptr;

        if (!window)
            return &player[slot];

        if (slot < Own())
            return &container[slot];

        return &player[slot - Own() + 9];
    }

    const Slot* Inventory::At(int slot) const {
        return const_cast<Inventory*>(this)->At(slot);
    }

    bool Inventory::Set(int id, int slot, Slot value) {
        if (id == -1 && slot == -1) {
            cursor = std::move(value);
            return true;
        }

        // Direct inventory indices differ from the slots in the player menu.
        if (id == -2) {
            if (slot >= 0 && slot < 9)
                slot += 36;
            else if (slot >= 36 && slot < 40)
                slot = 44 - slot;
            else if (slot == 40 && hasOffhand)
                slot = 45;
            else if (slot < 9 || slot >= 36)
                return false;

            id = 0;
        }

        if (id == 0 && slot >= 0 && slot < PlayerSize()) {
            player[slot] = std::move(value);
            return true;
        }

        if (id != window || !window)
            return false;

        auto* target = At(slot);
        if (!target)
            return false;

        *target = std::move(value);
        return true;
    }

    bool Inventory::SetAll(int id, std::vector<Slot> slots) {
        if (id == 0) {
            if (slots.size() != static_cast<size_t>(PlayerSize()))
                return false;

            std::move(slots.begin(), slots.end(), player.begin());
            return true;
        }

        if (id != window || slots.size() != static_cast<size_t>(Size()))
            return false;

        PutStacks(slots);
        return true;
    }

    bool Inventory::SwapOffhand(int slot) {
        auto* target = At(slot);
        auto& offhand = player[45];
        if (!hasOffhand || !target || target == &offhand || !CanTake(slot))
            return false;

        if (!Empty(offhand) && (!Valid(slot, offhand) || offhand.count > Limit(slot, offhand)))
            return false;

        std::swap(offhand, *target);
        const bool craft = takeCraftingResult && CraftResult(slot);
        if ((WorkstationFor(kind) || craft) && Output(slot) && !Empty(offhand))
            OnPickup(slot, offhand);

        return true;
    }

    void Inventory::Open(uint8_t id, WindowSpec spec) {
        if (!window)
            playerAction = action;
        window = id;
        kind = spec.kind;
        container.assign(spec.slots, {});
        action = 0;
        std::fill(std::begin(property), std::end(property), 0);
        if (kind == WindowKind::Loom || kind == WindowKind::Stonecutter)
            property[0] = -1;

        dragEvent = dragMode = 0;
        dragSlots.clear();
    }

    bool Inventory::Output(int slot) const {
        if (const auto* menu = WorkstationFor(kind))
            return kind != WindowKind::Lectern && slot == menu->slots - 1;

        return CraftResult(slot) || (kind == WindowKind::Furnace && slot == 2) ||
               ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
    }

    bool Inventory::WholeTake(int slot) const {
        if (WorkstationFor(kind))
            return Output(slot);

        return CraftResult(slot) ||
               ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
    }

    bool Inventory::Valid(int slot, const Slot& stack) const {
        if (kind == WindowKind::Lectern)
            return false;

        if (WorkstationFor(kind) && !PlayerSlot(slot)) {
            if (slot < 0 || slot >= Own() - 1 || Empty(stack))
                return false;

            return kind == WindowKind::Stonecutter || (acceptsInput && acceptsInput(slot, stack));
        }

        if (Empty(stack))
            return false;
        if (PlayerSlot(slot)) {
            if (!window && slot >= 5 && slot <= 8)
                return ArmorSlot(stack.id) == slot;
            return true;
        }
        if (Output(slot))
            return false;
        switch (kind) {
        case WindowKind::Furnace:
            return slot != 1 || FurnaceFuel(stack.id) || stack.id == 325;
        case WindowKind::Brewing:
            if (slot < 3)
                return HoldsPotion(stack.id) || (hasOffhand && (stack.id == 438 || stack.id == 441));
            if (slot == 4 && hasOffhand)
                return stack.id == 377;
            // Modern potions use PotionType NBT, including dragon breath.
            return PotionIngredient(stack.id, stack.damage) || (hasOffhand && stack.id == 437);
        case WindowKind::Enchanting:
            return slot == 0 || (stack.id == 351 && stack.damage == 4);
        case WindowKind::Beacon:
            return stack.id == 388 || stack.id == 264 || stack.id == 266 || stack.id == 265;
        case WindowKind::Horse:
            if (slot == 0)
                return stack.id == 329 && Empty(container[0]);
            if (slot == 1)
                return horseArmor && stack.id >= 417 && stack.id <= 419;
            return true;
        default:
            return true;
        }
    }

    void Inventory::OnPickup(int slot, const Slot& taken) {
        if (WorkstationFor(kind) && Output(slot)) {
            // The loom keeps the pattern item. Only the banner and dye are consumed.
            const int inputs = kind == WindowKind::Loom ? 2 : slot;
            for (int i = 0; i < inputs; ++i) {
                auto& input = container[i];
                if (kind == WindowKind::Grindstone)
                    input = {};
                else if (!Empty(input))
                    Count(input, input.count - 1);
            }

            container[slot] = {};
            if (kind == WindowKind::Loom || kind == WindowKind::Stonecutter) {
                const bool exhausted =
                    Empty(container[0]) || (kind == WindowKind::Loom && Empty(container[1]));
                if (exhausted)
                    property[0] = -1;
                else
                    container[slot] = taken;
            }

            return;
        }

        if (takeCraftingResult && CraftResult(slot)) {
            takeCraftingResult(*this, taken);
            return;
        }

        PickupCrafting(slot, taken);
        if (pickupHook && !CraftResult(slot) && Output(slot))
            pickupHook(slot, taken);
    }

    Slot Inventory::Transfer(int index) {
        if (WorkstationFor(kind))
            return TransferWorkstation(index);

        auto* slot = At(index);
        if (!slot || Empty(*slot))
            return {};
        Slot moving = *slot;
        const Slot before = moving;
        const int n = Own(), end = Size();
        const auto tail = [&](bool sameSizeNull, bool pickup) -> Slot {
            const int left = Empty(moving) ? 0 : moving.count;
            if (left == 0)
                *slot = {};
            else
                *slot = moving;
            if (sameSizeNull && left == before.count)
                return {};
            if (pickup)
                OnPickup(index, CraftResult(index) ? before : moving);
            return before;
        };
        const auto merge = [&](int start, int end, bool reverse) {
            return MergeStack(moving, start, end, reverse);
        };

        switch (kind) {
        case WindowKind::Player: {
            if (index == 0) {
                if (!merge(9, 45, true))
                    return {};
            } else if (index >= 1 && index < 9) {
                if (!merge(9, 45, false))
                    return {};
            } else if (const int type = ArmorType(before.id); type >= 0 && Empty(player[5 + type])) {
                if (!merge(5 + type, 6 + type, false))
                    return {};
            } else if (hasOffhand && before.id == shieldId && index != 45 && Empty(player[45])) {
                if (!merge(45, 46, false))
                    return {};
            } else if (index >= 9 && index < 36) {
                if (!merge(36, 45, false))
                    return {};
            } else if (index >= 36 && index < 45) {
                if (!merge(9, 36, false))
                    return {};
            } else if (!merge(9, 45, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Workbench: {
            if (index == 0) {
                if (!merge(10, 46, true))
                    return {};
            } else if (index >= 10 && index < 37) {
                if (!merge(37, 46, false))
                    return {};
            } else if (index >= 37 && index < 46) {
                if (!merge(10, 37, false))
                    return {};
            } else if (!merge(10, 46, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Furnace: {
            if (index == 2) {
                if (!merge(3, 39, true))
                    return {};
            } else if (index != 1 && index != 0) {
                if (Smeltable(before.id, before.damage)) {
                    if (!merge(0, 1, false))
                        return {};
                } else if (FurnaceFuel(before.id)) {
                    if (!merge(1, 2, false))
                        return {};
                } else if (index >= 3 && index < 30) {
                    if (!merge(30, 39, false))
                        return {};
                } else if (index >= 30 && index < 39 && !merge(3, 30, false))
                    return {};
            } else if (!merge(3, 39, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Brewing: {
            if (hasOffhand) {
                // ContainerBrewingStand: three bottles, ingredient, blaze powder, then 36 player slots.
                if (index < 5) {
                    if (!merge(5, 41, true))
                        return {};
                } else if (before.id == 377) {
                    if (!merge(4, 5, false) && !merge(3, 4, false))
                        return {};
                } else if (Valid(3, before)) {
                    if (!merge(3, 4, false))
                        return {};
                } else if (Valid(0, before) && before.count == 1) {
                    if (!merge(0, 3, false))
                        return {};
                } else if (index < 32) {
                    if (!merge(32, 41, false))
                        return {};
                } else if (!merge(5, 32, false))
                    return {};
                return tail(true, true);
            }
            if ((index < 0 || index > 2) && index != 3) {
                if (Empty(container[3]) && Valid(3, before)) {
                    if (!merge(3, 4, false))
                        return {};
                } else if (HoldsPotion(before.id)) {
                    if (!merge(0, 3, false))
                        return {};
                } else if (index >= 4 && index < 31) {
                    if (!merge(31, 40, false))
                        return {};
                } else if (index >= 31 && index < 40) {
                    if (!merge(4, 31, false))
                        return {};
                } else if (!merge(4, 40, false))
                    return {};
            } else if (!merge(4, 40, true))
                return {};
            return tail(true, true);
        }
        case WindowKind::Enchanting: {
            if (index == 0 || index == 1) {
                if (!merge(2, 38, true))
                    return {};
            } else if (before.id == 351 && before.damage == 4) {
                if (!merge(1, 2, true))
                    return {};
            } else {
                if (!Empty(container[0]) || !Valid(0, before))
                    return {};
                if (SlotTag(before).size() > 1 && before.count == 1) {
                    container[0] = before;
                    moving = {};
                } else {
                    container[0] = MakeStack(before.id, 1, before.damage);
                    Count(moving, moving.count - 1);
                }
            }
            return tail(true, true);
        }
        case WindowKind::Anvil: {
            if (index == 2) {
                if (!merge(3, 39, true))
                    return {};
            } else if (index != 0 && index != 1) {
                if (index >= 3 && index < 39 && !merge(0, 2, false))
                    return {};
            } else if (!merge(3, 39, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Villager: {
            if (index == 2) {
                if (!merge(3, 39, true))
                    return {};
            } else if (index != 0 && index != 1) {
                if (index >= 3 && index < 30) {
                    if (!merge(30, 39, false))
                        return {};
                } else if (index >= 30 && index < 39 && !merge(3, 30, false))
                    return {};
            } else if (!merge(3, 39, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Beacon: {
            if (index == 0) {
                if (!merge(1, 37, true))
                    return {};
            } else if (Empty(container[0]) && Valid(0, before) && before.count == 1) {
                if (!merge(0, 1, false))
                    return {};
            } else if (index >= 1 && index < 28) {
                if (!merge(28, 37, false))
                    return {};
            } else if (index >= 28 && index < 37) {
                if (!merge(1, 28, false))
                    return {};
            } else if (!merge(1, 37, false))
                return {};
            return tail(true, true);
        }
        case WindowKind::Horse: {
            if (index < n) {
                if (!merge(n, end, true))
                    return {};
            } else if (Valid(1, before) && Empty(container[1])) {
                if (!merge(1, 2, false))
                    return {};
            } else if (Valid(0, before)) {
                if (!merge(0, 1, false))
                    return {};
            } else if (n <= 2 || !merge(2, n, false))
                return {};
            return tail(false, false);
        }
        case WindowKind::Creative: {
            // ContainerCreative.transferStackInSlot deletes a hotbar stack and moves nothing.
            if (index >= end - 9 && index < end)
                *slot = {};
            return {};
        }
        case WindowKind::Hopper: {
            if (index < n) {
                if (!merge(n, end, true))
                    return {};
            } else if (!merge(0, n, false))
                return {};
            return tail(false, false);
        }
        default: { // ContainerChest and ContainerDispenser
            if (index < n) {
                if (!merge(n, end, true))
                    return {};
            } else if (!merge(0, n, false))
                return {};
            return tail(kind == WindowKind::Dispenser, kind == WindowKind::Dispenser);
        }
        }
    }

    void Inventory::RefreshWorkstation(const Inventory& previous) {
        const auto* menu = WorkstationFor(kind);
        if (!menu || menu->kind == WindowKind::Lectern || previous.kind != kind ||
            previous.container.size() != container.size() || Own() != menu->slots)
            return;

        // A server result only remains valid while the input items are unchanged.
        for (int i = 0; i < menu->slots - 1; ++i) {
            const auto& before = previous.container[i];
            const auto& after = container[i];
            if (before == after || SameStack(before, after))
                continue;

            container.back() = {};
            if (kind == WindowKind::Stonecutter || (kind == WindowKind::Loom && (i == 2 || Empty(after))))
                property[0] = -1;

            return;
        }
    }

    Slot Inventory::TransferWorkstation(int index) {
        auto* stack = At(index);
        if (!stack || Empty(*stack) || kind == WindowKind::Lectern)
            return {};

        const Slot before = *stack;
        const int first = Own();
        const int hotbar = first + 27;

        if (index < first) {
            if (!MergeStack(*stack, first, Size(), Output(index)))
                return {};

            if (Output(index))
                OnPickup(index, before);

            return before;
        }

        if (kind == WindowKind::Grindstone && (Empty(container[0]) || Empty(container[1]))) {
            if (!Valid(0, before) || !MergeStack(*stack, 0, 2, false))
                return {};

            return before;
        }

        bool accepted = false;
        for (int input = 0; kind != WindowKind::Grindstone && input < first - 1; ++input) {
            if (!acceptsInput || !acceptsInput(input, before))
                continue;

            accepted = true;
            if (MergeStack(*stack, input, input + 1, false))
                return before;
        }

        if (accepted)
            return {};

        const bool moved = index < hotbar ? MergeStack(*stack, hotbar, Size(), false)
                                          : MergeStack(*stack, first, hotbar, false);
        return moved ? before : Slot{};
    }
}
