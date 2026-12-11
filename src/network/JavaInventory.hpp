#pragma once
#include <functional>
#include "network/JavaSlot.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace perlin::java {
    inline bool Empty(const Slot& s) {
        return s.id < 0 || s.count <= 0;
    }
    inline void WriteSlot(Writer& out, const Slot& s) {
        if (Empty(s)) {
            out.U16(0xffff);
            return;
        }
        out.U16(static_cast<uint16_t>(s.id));
        out.U8(static_cast<uint8_t>(s.count));
        out.U16(static_cast<uint16_t>(s.damage));
        if (s.encoded.size() > 5)
            out.Raw(std::span<const uint8_t>(s.encoded).subspan(5));
        else
            out.U8(0);
    }
    inline std::span<const uint8_t> SlotTag(const Slot& s) {
        return s.encoded.size() > 5 ? std::span<const uint8_t>(s.encoded).subspan(5)
                                    : std::span<const uint8_t>{};
    }
    // ItemStack.areItemStackTagsEqual: no tag only equals no tag.
    inline bool SameTag(const Slot& a, const Slot& b) {
        const auto x = SlotTag(a), y = SlotTag(b);
        if (x.size() <= 1 && y.size() <= 1)
            return true;
        return std::ranges::equal(x, y);
    }
    inline bool SameStack(const Slot& a, const Slot& b) {
        if (Empty(a) || Empty(b) || a.id != b.id || a.damage != b.damage)
            return false;
        return SameTag(a, b);
    }
    inline void Count(Slot& s, int count) {
        if (count <= 0)
            s = {};
        else {
            s.count = count;
            if (s.encoded.size() > 2)
                s.encoded[2] = static_cast<uint8_t>(count);
        }
    }
    // A copy of a stack with a different count, as ItemStack.splitStack produces.
    inline Slot WithCount(const Slot& s, int count) {
        Slot r = s;
        Count(r, count);
        return r;
    }
    inline Slot MakeStack(int id, int count, int damage) {
        Slot s;
        s.id = id;
        s.count = count;
        s.damage = damage;
        Writer w;
        w.U16(static_cast<uint16_t>(id));
        w.U8(static_cast<uint8_t>(count));
        w.U16(static_cast<uint16_t>(damage));
        w.U8(0);
        s.encoded = std::move(w.bytes);
        return s;
    }
    // ItemArmor.armorType: 0 helmet, 1 chestplate, 2 leggings, 3 boots.
    inline int ArmorType(int id) {
        if (id >= 298 && id <= 317)
            return (id - 298) % 4;
        if (id == 443) // elytra occupies the chest slot
            return 1;
        return -1;
    }
    // Player window slot accepting the item: ItemArmor by type, and pumpkins or skulls on the head.
    inline int ArmorSlot(int id) {
        if (const int type = ArmorType(id); type >= 0)
            return 5 + type;
        if (id == 86 || id == 397)
            return 5;
        return -1;
    }
    inline int StackLimit(int id) {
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
    inline bool Damageable(int id) {
        return (id >= 256 && id <= 259) || id == 261 || (id >= 267 && id <= 279) ||
               (id >= 283 && id <= 286) || (id >= 290 && id <= 294) || (id >= 298 && id <= 317) ||
               id == 346 || id == 359 || id == 398 || id == 442 || id == 443;
    }
    // ItemStack.isStackable.
    inline bool Stackable(const Slot& s) {
        return StackLimit(s.id) > 1 && (!Damageable(s.id) || s.damage == 0);
    }
    // ItemStack.isItemEqual: same item and same damage value.
    inline bool ItemEqual(const Slot& a, const Slot& b) {
        return !Empty(a) && !Empty(b) && a.id == b.id && a.damage == b.damage;
    }
    // Item.getHasSubtypes is false for damageable items; other legacy items compare metadata.
    inline bool SameKind(const Slot& a, const Slot& b) {
        return a.id == b.id && (Damageable(a.id) || a.damage == b.damage) && SameTag(a, b);
    }
    // TileEntityFurnace.getItemBurnTime > 0.
    inline bool FurnaceFuel(int id) {
        switch (id) {
        case 5:
        case 17:
        case 162:
        case 126:
        case 53:
        case 134:
        case 135:
        case 136:
        case 163:
        case 164:
        case 85:
        case 188:
        case 189:
        case 190:
        case 191:
        case 192:
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
        case 54:
        case 146:
        case 58:
        case 47:
        case 84:
        case 25:
        case 72:
        case 96:
        case 151:
        case 178:
        case 99:
        case 100:
        case 173:
        case 6:
        case 268:
        case 269:
        case 270:
        case 271:
        case 290:
        case 280:
        case 263:
        case 327:
        case 369:
            return true;
        default:
            return false;
        }
    }
    // FurnaceRecipes.getSmeltingResult != null.
    inline bool Smeltable(int id, int damage) {
        switch (id) {
        case 15:
        case 14:
        case 56:
        case 12:
        case 4:
        case 82:
        case 81:
        case 17:
        case 162:
        case 129:
        case 87:
        case 16:
        case 73:
        case 74:
        case 21:
        case 153:
        case 319:
        case 363:
        case 365:
        case 411:
        case 423:
        case 392:
        case 337:
            return true;
        case 98:
            return damage == 0;
        case 19:
            return damage == 1;
        case 349:
            return damage == 0 || damage == 1;
        default:
            return false;
        }
    }
    // Item.isPotionIngredient.
    inline bool PotionIngredient(int id, int damage) {
        switch (id) {
        case 372:
        case 370:
        case 348:
        case 331:
        case 376:
        case 378:
        case 353:
        case 382:
        case 375:
        case 289:
        case 377:
        case 396:
        case 414:
            return true;
        case 349:
            return damage == 3;
        default:
            return false;
        }
    }
    inline bool HoldsPotion(int id) {
        return id == 373 || id == 374;
    }
    enum class WindowKind {
        Player,
        Chest,
        Workbench,
        Furnace,
        Hopper,
        Dispenser,
        Brewing,
        Enchanting,
        Anvil,
        Beacon,
        Villager,
        Horse,
        Creative,
        Other
    };
    struct WindowSpec {
        WindowKind kind = WindowKind::Other;
        int slots = 0;
    };
    // NetHandlerPlayClient.handleOpenWindow. Any other type with slots is a generic container
    // shown as a chest; a type without slots opens no screen.
    inline std::optional<WindowSpec> DescribeWindow(std::string_view type, int advertised, bool modern = false) {
        if (type == "minecraft:crafting_table")
            return WindowSpec{WindowKind::Workbench, 10};
        if (type == "minecraft:furnace")
            return WindowSpec{WindowKind::Furnace, 3};
        if (type == "minecraft:hopper")
            return WindowSpec{WindowKind::Hopper, 5};
        if (type == "minecraft:dispenser" || type == "minecraft:dropper")
            return WindowSpec{WindowKind::Dispenser, 9};
        if (type == "minecraft:brewing_stand")
            return WindowSpec{WindowKind::Brewing, modern ? 5 : 4};
        if (type == "minecraft:anvil")
            return WindowSpec{WindowKind::Anvil, 3};
        if (type == "minecraft:villager")
            return WindowSpec{WindowKind::Villager, 3};
        if (type == "minecraft:enchanting_table")
            return WindowSpec{WindowKind::Enchanting, 2};
        if (type == "minecraft:beacon")
            return WindowSpec{WindowKind::Beacon, 1};
        if (type == "EntityHorse")
            return advertised >= 2 && advertised <= 255
                       ? std::optional<WindowSpec>{WindowSpec{WindowKind::Horse, advertised}}
                       : std::nullopt;
        if (advertised < 1 || advertised > 255)
            return std::nullopt;
        return WindowSpec{WindowKind::Chest, advertised};
    }
    // Protocol 47 player window: output, 2x2 craft, armor, main, hotbar.
    // Other windows append the same 27 main and 9 hotbar slots after their own slots.
    struct Inventory {
        std::array<Slot, 46> player{};
        bool hasOffhand = false;
        int PlayerSize() const { return hasOffhand ? 46 : 45; }
        std::vector<Slot> container;
        Slot cursor;
        WindowKind kind = WindowKind::Player;
        uint8_t window = 0;
        uint16_t action = 0;
        int property[10]{};
        int dragEvent = 0, dragMode = 0;
        std::vector<int> dragSlots;
        // Each Container object counts its own transactions from 1. The player's own
        // container lives as long as the player entity, a new window starts again.
        uint16_t playerAction = 0;
        bool horseArmor = true;
        // Slot.canTakeStack overrides (the anvil output) and the client-side side effects of
        // taking an output (SlotMerchantResult, the anvil output slot), set by the session.
        std::function<bool(int)> canTake;
        std::function<void(int, const Slot&)> pickupHook;
        bool CanTake(int slot) const { return !canTake || canTake(slot); }
        void Open(uint8_t id, WindowSpec spec) {
            if (!window)
                playerAction = action;
            window = id;
            kind = spec.kind;
            container.assign(spec.slots, {});
            action = 0;
            std::fill(std::begin(property), std::end(property), 0);
            dragEvent = dragMode = 0;
            dragSlots.clear();
        }
        // EntityPlayer.closeScreen: the open container becomes the player's own container again.
        void Close() {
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
        // A new player entity (respawn) has an empty inventory and a new player container.
        void ResetPlayer();
        int Size() const;
        int Own() const;
        int PlayerWire(int slot) const;
        Slot* At(int slot);
        const Slot* At(int slot) const;
        bool Set(int id, int slot, Slot value);
        bool SetAll(int id, std::vector<Slot> slots);
        bool SwapOffhand(int slot);

        // Container.putStacksInSlots: assigns as many slots as both sides have.
        void PutStacks(std::vector<Slot>& slots) {
            const int n = std::min(Size(), static_cast<int>(slots.size()));
            for (int i = 0; i < n; ++i)
                *At(i) = std::move(slots[static_cast<size_t>(i)]);
        }

        // --- Slot behaviour of the open container (Slot subclasses in 1.8.9) ---
        bool CraftResult(int slot) const {
            return slot == 0 && (kind == WindowKind::Player || kind == WindowKind::Workbench);
        }
        bool Output(int slot) const {
            return CraftResult(slot) || (kind == WindowKind::Furnace && slot == 2) ||
                   ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
        }
        // InventoryCraftResult and InventoryMerchant's result give the whole stack on any decrStackSize.
        bool WholeTake(int slot) const {
            return CraftResult(slot) ||
                   ((kind == WindowKind::Anvil || kind == WindowKind::Villager) && slot == 2);
        }
        // Whether a slot belongs to the player's InventoryPlayer (main, hotbar and player-window armor).
        bool PlayerSlot(int slot) const { return window ? slot >= Own() : slot >= 5; }
        bool Valid(int slot, const Slot& stack) const {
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
                return PotionIngredient(stack.id, stack.damage) ||
                       (hasOffhand && stack.id == 437);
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
        // Slot.getItemStackLimit.
        int Limit(int slot, const Slot& stack) const {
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
        // SlotCrafting.onPickupFromSlot consumes one item from each matrix slot. The result
        // is recomputed by CraftingManager; a filled pattern keeps the same recipe.
        void PickupCrafting(int slot, const Slot& result) {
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
        void OnPickup(int slot, const Slot& taken) {
            PickupCrafting(slot, taken);
            if (pickupHook && !CraftResult(slot) && Output(slot))
                pickupHook(slot, taken);
        }
        // ItemStack.splitStack on the slot (InventoryCraftResult returns the whole stack).
        Slot Decr(int slot, int amount) {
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
        // Container.mergeItemStack (no slot validity or slot limit checks).
        bool MergeStack(Slot& stack, int start, int end, bool reverse) {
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
                for (int i = reverse ? end - 1 : start; reverse ? i >= start : i < end;
                     i += reverse ? -1 : 1) {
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
        // Container.transferStackInSlot for each 1.8.9 container.
        Slot Transfer(int index) {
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
            const auto merge = [&](int a, int b, bool r) { return MergeStack(moving, a, b, r); };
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
                } else if (hasOffhand && before.id == 442 && index != 45 && Empty(player[45])) {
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
                        if (!merge(5, 41, true)) return {};
                    } else if (before.id == 377) {
                        if (!merge(4, 5, false) && !merge(3, 4, false)) return {};
                    } else if (Valid(3, before)) {
                        if (!merge(3, 4, false)) return {};
                    } else if (Valid(0, before) && before.count == 1) {
                        if (!merge(0, 3, false)) return {};
                    } else if (index < 32) {
                        if (!merge(32, 41, false)) return {};
                    } else if (!merge(5, 32, false)) return {};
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
        // InventoryPlayer index (hotbar 0..8, main 9..35) to window slot.
        int MainWire(int i) const {
            return window ? (i < 9 ? Own() + 27 + i : Own() + i - 9) : (i < 9 ? 36 + i : i);
        }
        int FirstEmptyMain() const {
            for (int i = 0; i < 36; ++i)
                if (Empty(*At(MainWire(i))))
                    return i;
            return -1;
        }
        // InventoryPlayer.addItemStackToInventory.
        bool AddToPlayer(Slot& stack, bool creative) {
            if (Empty(stack))
                return false;
            if (Damageable(stack.id) && stack.damage > 0) {
                if (const int j = FirstEmptyMain(); j >= 0) {
                    *At(MainWire(j)) = stack;
                    stack = {};
                    return true;
                }
                if (creative) {
                    stack = {};
                    return true;
                }
                return false;
            }
            int before = stack.count;
            for (;;) {
                before = Empty(stack) ? 0 : stack.count;
                // storePartialItemStack: a matching partial stack first, else the first empty slot.
                int j = -1;
                for (int i = 0; i < 36 && j < 0; ++i) {
                    const auto* s = At(MainWire(i));
                    if (!Empty(*s) && Stackable(*s) && s->count < StackLimit(s->id) && s->count < 64 &&
                        SameKind(*s, stack))
                        j = i;
                }
                if (j < 0)
                    j = FirstEmptyMain();
                if (j < 0)
                    break;
                auto* dst = At(MainWire(j));
                const int existing = Empty(*dst) ? 0 : dst->count;
                const int k = std::min({stack.count, StackLimit(stack.id) - existing, 64 - existing});
                if (k <= 0)
                    break;
                *dst = WithCount(Empty(*dst) ? stack : *dst, existing + k);
                Count(stack, stack.count - k);
                if (Empty(stack) || stack.count >= before)
                    break;
            }
            const int left = Empty(stack) ? 0 : stack.count;
            if (left == before && creative) {
                stack = {};
                return true;
            }
            return left < before;
        }
        // Container.canAddItemToSlot.
        bool CanAdd(int slot, const Slot& stack, bool sizeMatters) const {
            const auto* s = At(slot);
            bool ok = !s || Empty(*s);
            if (s && !Empty(*s) && !Empty(stack) && ItemEqual(stack, *s) && SameTag(*s, stack))
                ok |= s->count + (sizeMatters ? 0 : stack.count) <= StackLimit(stack.id);
            return ok;
        }
        // Container.slotClick (1.8.9). The returned stack is the value sent in C0E and
        // compared by the server; it is not the post-click slot or cursor.
        Slot Click(int slot, int button, int mode, bool creative = false) {
            Slot result;
            if (mode == 5) {
                const int previous = dragEvent;
                dragEvent = button & 3;
                if ((previous != 1 || dragEvent != 2) && previous != dragEvent) {
                    ResetDrag();
                } else if (Empty(cursor)) {
                    ResetDrag();
                } else if (dragEvent == 0) {
                    dragMode = (button >> 2) & 3;
                    if (dragMode == 0 || dragMode == 1 || (dragMode == 2 && creative)) {
                        dragEvent = 1;
                        dragSlots.clear();
                    } else
                        ResetDrag();
                } else if (dragEvent == 1) {
                    if (At(slot) && CanAdd(slot, cursor, true) && Valid(slot, cursor) &&
                        cursor.count > static_cast<int>(dragSlots.size()) && !CraftResult(slot) &&
                        (kind != WindowKind::Creative || slot >= Own()) &&
                        std::ranges::find(dragSlots, slot) == dragSlots.end())
                        dragSlots.push_back(slot);
                } else if (dragEvent == 2) {
                    if (!dragSlots.empty()) {
                        const Slot original = cursor;
                        int remaining = cursor.count;
                        for (int at : dragSlots) {
                            auto* target = At(at);
                            if (target && CanAdd(at, cursor, true) && Valid(at, cursor) &&
                                cursor.count >= static_cast<int>(dragSlots.size()) && !CraftResult(at)) {
                                const int existing = Empty(*target) ? 0 : target->count;
                                int size = dragMode == 0
                                               ? static_cast<int>(static_cast<float>(original.count) /
                                                                  static_cast<float>(dragSlots.size()))
                                           : dragMode == 1 ? 1
                                                           : StackLimit(original.id);
                                size += existing;
                                size = std::min({size, StackLimit(original.id), Limit(at, original)});
                                remaining -= size - existing;
                                *target = WithCount(original, size);
                            }
                        }
                        cursor = remaining > 0 ? WithCount(original, remaining) : Slot{};
                    }
                    ResetDrag();
                } else
                    ResetDrag();
                return result;
            }
            if (dragEvent != 0) {
                ResetDrag();
                return result;
            }
            if ((mode == 0 || mode == 1) && (button == 0 || button == 1)) {
                if (slot == -999) {
                    if (!Empty(cursor)) {
                        if (button == 0)
                            cursor = {};
                        else
                            Count(cursor, cursor.count - 1);
                    }
                    return result;
                }
                if (slot < 0)
                    return result;
                auto* s = At(slot);
                if (!s)
                    return result;
                if (mode == 1) {
                    if (!CanTake(slot))
                        return result;
                    // Shift click repeats while the slot keeps the same item (retrySlotClick).
                    for (int guard = 0; guard < 256; ++guard) {
                        const Slot moved = Transfer(slot);
                        if (Empty(moved))
                            break;
                        if (guard == 0)
                            result = moved;
                        if (Empty(*s) || s->id != moved.id)
                            break;
                    }
                    return result;
                }
                if (!Empty(*s))
                    result = *s;
                if (Empty(*s)) {
                    if (!Empty(cursor) && Valid(slot, cursor)) {
                        const int n = std::min(button == 0 ? cursor.count : 1, Limit(slot, cursor));
                        if (cursor.count >= n) {
                            *s = WithCount(cursor, n);
                            Count(cursor, cursor.count - n);
                        }
                    }
                } else if (!CanTake(slot)) {
                } else if (Empty(cursor)) {
                    const int n = button == 0 ? s->count : (s->count + 1) / 2;
                    const Slot taken = Decr(slot, n);
                    cursor = taken;
                    OnPickup(slot, cursor);
                } else if (Valid(slot, cursor)) {
                    if (s->id == cursor.id && s->damage == cursor.damage && SameTag(*s, cursor)) {
                        int n = button == 0 ? cursor.count : 1;
                        n = std::min({n, Limit(slot, cursor) - s->count, StackLimit(cursor.id) - s->count});
                        if (n < 0)
                            n = 0;
                        Count(cursor, cursor.count - n);
                        Count(*s, s->count + n);
                    } else if (cursor.count <= Limit(slot, cursor))
                        std::swap(*s, cursor);
                } else if (s->id == cursor.id && StackLimit(cursor.id) > 1 &&
                           (Damageable(s->id) || s->damage == cursor.damage) && SameTag(*s, cursor)) {
                    const int n = s->count;
                    if (n > 0 && n + cursor.count <= StackLimit(cursor.id)) {
                        Count(cursor, cursor.count + n);
                        const Slot taken = Decr(slot, n);
                        OnPickup(slot, taken);
                    }
                }
                return result;
            }
            if (hasOffhand && mode == 2 && button >= 0 && button < 9) {
                auto* target = At(slot);
                auto* hot = At(MainWire(button));
                if (!target || !hot || target == hot || (Empty(*hot) && Empty(*target)))
                    return result;
                if (Empty(*hot)) {
                    if (CanTake(slot)) {
                        const Slot picked = *target;
                        *hot = picked;
                        *target = {};
                        OnPickup(slot, picked);
                    }
                } else if (Empty(*target)) {
                    if (Valid(slot, *hot)) {
                        const int n = std::min({hot->count, Limit(slot, *hot), StackLimit(hot->id)});
                        *target = WithCount(*hot, n);
                        Count(*hot, hot->count - n);
                    }
                } else if (CanTake(slot) && Valid(slot, *hot)) {
                    Slot picked = *target;
                    const int n = std::min({hot->count, Limit(slot, *hot), StackLimit(hot->id)});
                    if (hot->count <= n) {
                        *target = *hot;
                        *hot = picked;
                        OnPickup(slot, picked);
                    } else {
                        *target = WithCount(*hot, n);
                        Count(*hot, hot->count - n);
                        OnPickup(slot, picked);
                        // The reference inserts the displaced stack in the player inventory,
                        // dropping any overflow. Server inventory updates remain authoritative.
                        AddToPlayer(picked, creative);
                    }
                }
                return result;
            }
            if (mode == 2 && button >= 0 && button < 9) {
                auto* s = At(slot);
                if (!s || !CanTake(slot))
                    return result;
                const int hotWire = MainWire(button);
                const Slot hot = *At(hotWire);
                const bool own = PlayerSlot(slot);
                bool room = Empty(hot) || (own && Valid(slot, hot));
                int empty = -1;
                if (!room) {
                    empty = FirstEmptyMain();
                    room = empty > -1;
                }
                if (!Empty(*s) && room) {
                    const Slot picked = *s;
                    *At(hotWire) = picked;
                    if ((!own || !Valid(slot, hot)) && !Empty(hot)) {
                        if (empty > -1) {
                            Slot rest = hot;
                            AddToPlayer(rest, creative);
                            Decr(slot, picked.count);
                            *s = {};
                            OnPickup(slot, picked);
                        }
                    } else {
                        if (slot != hotWire) {
                            Decr(slot, picked.count);
                            *s = hot;
                        }
                        OnPickup(slot, picked);
                    }
                } else if (Empty(*s) && !Empty(hot) && Valid(slot, hot)) {
                    *At(hotWire) = {};
                    *s = hot;
                }
                return result;
            }
            if (mode == 3 && creative && Empty(cursor) && slot >= 0) {
                if (const auto* s = At(slot); s && !Empty(*s))
                    cursor = WithCount(*s, StackLimit(s->id));
                return result;
            }
            if (mode == 4 && Empty(cursor) && slot >= 0) {
                if (const auto* s = At(slot); s && !Empty(*s) && CanTake(slot)) {
                    const Slot thrown = Decr(slot, button == 0 ? 1 : s->count);
                    OnPickup(slot, thrown);
                }
                return result;
            }
            if (mode == 6 && slot >= 0) {
                const auto* s = At(slot);
                if (!Empty(cursor) && (!s || Empty(*s) || !CanTake(slot))) {
                    const int size = Size();
                    const int first = button == 0 ? 0 : size - 1, step = button == 0 ? 1 : -1;
                    for (int pass = 0; pass < 2; ++pass) {
                        for (int i = first; i >= 0 && i < size && cursor.count < StackLimit(cursor.id);
                             i += step) {
                            auto* from = At(i);
                            if (!Empty(*from) && CanAdd(i, cursor, true) && CanTake(i) && !CraftResult(i) &&
                                (kind != WindowKind::Creative || i >= Size() - 9) &&
                                (pass != 0 || from->count != StackLimit(from->id))) {
                                const int n = std::min(StackLimit(cursor.id) - cursor.count, from->count);
                                const Slot taken = Decr(i, n);
                                Count(cursor, cursor.count + n);
                                OnPickup(i, taken);
                            }
                        }
                    }
                }
                return result;
            }
            return result;
        }
        void ResetDrag() {
            dragEvent = 0;
            dragSlots.clear();
        }
        Writer ClickPacket(int slot, int button, int mode, const Slot& clicked, uint16_t number) const {
            Writer p;
            p.U8(window);
            p.U16(static_cast<uint16_t>(slot));
            p.U8(static_cast<uint8_t>(button));
            p.U16(number);
            p.U8(static_cast<uint8_t>(mode));
            WriteSlot(p, clicked);
            return p;
        }
    };
}
