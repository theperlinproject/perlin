#include "network/java/JavaInventory.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"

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

    int Inventory::PlayerSize() const {
        return hasOffhand ? 46 : 45;
    }

    bool Inventory::CanTake(int slot) const {
        return !canTake || canTake(slot);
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

    void Inventory::Close() {
        if (window)
            action = playerAction;
        window = 0;
        kind = WindowKind::Player;
        container.clear();
        cursor = {};
        std::fill(std::begin(property), std::end(property), 0);
        dragEvent = dragMode = 0;
        dragSlots.clear();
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

    void Inventory::PutStacks(std::vector<Slot>& slots) {
        const int n = std::min(Size(), static_cast<int>(slots.size()));
        for (int i = 0; i < n; ++i)
            *At(i) = std::move(slots[static_cast<size_t>(i)]);
    }

    bool Inventory::CraftResult(int slot) const {
        return slot == 0 && (kind == WindowKind::Player || kind == WindowKind::Workbench);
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

    bool Inventory::PlayerSlot(int slot) const {
        return window ? slot >= Own() : slot >= 5;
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

    int Inventory::Limit(int slot, const Slot& stack) const {
        if (!window && slot >= 5 && slot <= 8)
            return 1;
        if (PlayerSlot(slot))
            return 64;
        switch (kind) {
        case WindowKind::Furnace:
            return slot == 1 && stack.id == 325 ? 1 : 64;
        case WindowKind::Brewing:
            return slot < 3 ? 1 : 64;
        case WindowKind::Enchanting:
            return slot == 0 ? 1 : 64;
        case WindowKind::Beacon:
            return 1;
        default:
            return 64;
        }
    }

    void Inventory::PickupCrafting(int slot, const Slot& result) {
        if (!CraftResult(slot))
            return;
        const int first = 1, last = kind == WindowKind::Player ? 5 : 10;
        bool same = true, any = false;
        for (int i = first; i < last; ++i) {
            auto* s = At(i);
            if (s && !Empty(*s)) {
                any = true;
                Count(*s, s->count - 1);
                if (Empty(*s))
                    same = false;
            }
        }
        auto* out = At(0);
        if (!out)
            return;
        *out = same && any && !Empty(result) ? result : Slot{};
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

    Slot Inventory::Decr(int slot, int amount) {
        auto* s = At(slot);
        if (!s || Empty(*s))
            return {};
        if (WholeTake(slot)) {
            Slot r = *s;
            *s = {};
            return r;
        }
        amount = std::min(amount, s->count);
        Slot r = WithCount(*s, amount);
        Count(*s, s->count - amount);
        return r;
    }

    bool Inventory::MergeStack(Slot& stack, int start, int end, bool reverse) {
        bool moved = false;
        if (Stackable(stack)) {
            for (int i = reverse ? end - 1 : start; !Empty(stack) && (reverse ? i >= start : i < end);
                 i += reverse ? -1 : 1) {
                auto* dst = At(i);
                if (!dst || Empty(*dst) || !SameKind(*dst, stack))
                    continue;
                const int max = StackLimit(stack.id), total = dst->count + stack.count;
                if (total <= max) {
                    Count(*dst, total);
                    stack = {};
                    moved = true;
                } else if (dst->count < max) {
                    Count(stack, stack.count - (max - dst->count));
                    Count(*dst, max);
                    moved = true;
                }
            }
        }
        if (!Empty(stack)) {
            for (int i = reverse ? end - 1 : start; reverse ? i >= start : i < end; i += reverse ? -1 : 1) {
                auto* dst = At(i);
                if (!dst || !Empty(*dst))
                    continue;
                *dst = stack;
                stack = {};
                moved = true;
                break;
            }
        }
        return moved;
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
}
