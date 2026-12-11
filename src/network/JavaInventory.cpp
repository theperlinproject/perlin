#include "network/JavaInventory.hpp"

namespace perlin::java {
    void Inventory::ResetPlayer() {
        Close();
        player = {};
        if (offhand)
            offhand.emplace();

        action = playerAction = 0;
    }

    int Inventory::Size() const {
        if (window)
            return static_cast<int>(container.size()) + 36;

        return offhand ? 46 : 45;
    }

    int Inventory::Own() const {
        return window ? static_cast<int>(container.size()) : 9;
    }

    int Inventory::PlayerWire(int slot) const {
        if (slot < 0)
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
            return slot == 45 ? &*offhand : &player[slot];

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
            else if (slot == 40 && offhand)
                slot = 45;
            else if (slot < 9 || slot >= 36)
                return false;

            id = 0;
        }

        if (id == 0 && slot == 45 && offhand) {
            *offhand = std::move(value);
            return true;
        }

        if (id == 0 && slot >= 0 && slot < 45) {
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
            if (slots.size() != player.size() + offhand.has_value())
                return false;

            if (offhand)
                *offhand = std::move(slots.back());

            std::move(slots.begin(), slots.begin() + player.size(), player.begin());
            return true;
        }

        if (id != window || slots.size() != static_cast<size_t>(Size()))
            return false;

        PutStacks(slots);
        return true;
    }

    bool Inventory::SwapOffhand(int slot) {
        auto* target = At(slot);
        if (!offhand || !target || target == &*offhand || !CanTake(slot))
            return false;

        if (!Empty(*offhand) && (!Valid(slot, *offhand) || offhand->count > Limit(slot, *offhand)))
            return false;

        std::swap(*offhand, *target);
        return true;
    }
}
