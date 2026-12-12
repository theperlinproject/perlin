#include "network/java/JavaInventory.hpp"

namespace perlin::java {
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

    int Inventory::MainWire(int i) const {
        return window ? (i < 9 ? Own() + 27 + i : Own() + i - 9) : (i < 9 ? 36 + i : i);
    }

    int Inventory::FirstEmptyMain() const {
        for (int i = 0; i < 36; ++i)
            if (Empty(*At(MainWire(i))))
                return i;
        return -1;
    }

    bool Inventory::AddToPlayer(Slot& stack, bool creative) {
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

    bool Inventory::CanAdd(int slot, const Slot& stack, bool sizeMatters) const {
        const auto* s = At(slot);
        bool ok = !s || Empty(*s);
        if (s && !Empty(*s) && !Empty(stack) && ItemEqual(stack, *s) && SameTag(*s, stack))
            ok |= s->count + (sizeMatters ? 0 : stack.count) <= StackLimit(stack.id);
        return ok;
    }

    Slot Inventory::Click(int slot, int button, int mode, bool creative) {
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
                            int size = dragMode == 0 ? static_cast<int>(static_cast<float>(original.count) /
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

    void Inventory::ResetDrag() {
        dragEvent = 0;
        dragSlots.clear();
    }

    Writer Inventory::ClickPacket(int slot, int button, int mode, const Slot& clicked,
                                  uint16_t number) const {
        Writer p;
        p.U8(window);
        p.U16(static_cast<uint16_t>(slot));
        p.U8(static_cast<uint8_t>(button));
        p.U16(number);
        p.U8(static_cast<uint8_t>(mode));
        WriteSlot(p, clicked);
        return p;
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
