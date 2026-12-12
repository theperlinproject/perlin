#include "network/JavaInventory.hpp"
#include "network/Java1201Traits.hpp"

namespace perlin::java {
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
        if (window)
            return static_cast<int>(container.size()) + 36;

        return PlayerSize();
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
        return true;
    }
}
