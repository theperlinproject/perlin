#include "world/container/ContainerKind.hpp"
#include "world/container/kind/Beacon.hpp"
#include "world/crafting/Recipes.hpp"
#include "world/actor/projectile/FireworkRules.hpp"
#include "world/inventory/request/Actions.hpp"

#include <algorithm>

namespace perlin::server::stackrequest {
    namespace {
        bool Move(ItemStack& from, ItemStack& to, int count) {
            if (count <= 0 || from.count < count || from.Empty() || (!to.Empty() && !to.Same(from)) ||
                (to.Empty() ? 0 : to.count) + count > MaxStack(from.networkId))
                return false;
            if (to.Empty()) {
                to = from;
                to.count = 0;
            }
            to.count = static_cast<uint16_t>(to.count + count);
            from.count = static_cast<uint16_t>(from.count - count);
            if (from.count == 0)
                from = {};
            return true;
        }

        void TakeAway(ItemStack& from, int count) {
            from.count = static_cast<uint16_t>(from.count - count);
            if (from.count == 0)
                from = {};
        }

        // A shulker box does not go into a shulker box.
        bool BoxInBox(const StackWork& work, Slot to, const ItemStack& stack) {
            return work.inventory.containerKind == container::Shulker &&
                   (to == Slot::Container || to == Slot::Barrel || to == Slot::Shulker) && !stack.Empty() &&
                   container::ShulkerItem(stack.networkId);
        }

        bool FitsArmor(Slot to, int slot, const ItemStack& stack) {
            return to != Slot::Armor || stack.Empty() ||
                   (ArmorSlotFor(stack.networkId) == slot && stack.count == 1);
        }

        // A beacon takes one ingot or gem.
        bool FitsPayment(Slot to, const ItemStack& stack, int count) {
            return to != Slot::BeaconPayment || (BeaconBehaviour::Takes(stack) && count == 1);
        }

        bool TakesNothing(Slot type) {
            return type == Slot::FurnaceOutput || IsResult(type);
        }

        ItemStack* FindAtLeast(StackWork& work, const Action& action) {
            ItemStack* from = work.Find(action.source);
            return from && !from->Empty() && action.count > 0 && from->count >= action.count &&
                           !work.Bound(action.source.slotType.containerId, *from)
                       ? from
                       : nullptr;
        }
    }

    bool Transfer(StackWork& work, const Action& action) {
        const Slot fromType = action.source.slotType.containerId;
        const Slot toType = action.destination.slotType.containerId;
        ItemStack* from = work.Find(action.source);
        ItemStack* to = work.Find(action.destination);
        if (!from || !to || from == to || work.Bound(fromType, *from) || !work.MayTakeFrom(fromType) ||
            TakesNothing(toType) || BoxInBox(work, toType, *from))
            return false;
        if (toType == Slot::Armor &&
            (ArmorSlotFor(from->networkId) != static_cast<int>(action.destination.slot) ||
             action.count != 1 || !to->Empty()))
            return false;
        if (!FitsPayment(toType, *from, to->count + action.count))
            return false;
        if (!Move(*from, *to, action.count))
            return false;
        work.Touch(action.source);
        work.Touch(action.destination);
        return true;
    }

    bool Swap(StackWork& work, const Action& action) {
        const Slot oneType = action.source.slotType.containerId;
        const Slot otherType = action.destination.slotType.containerId;
        ItemStack* one = work.Find(action.source);
        ItemStack* other = work.Find(action.destination);
        if (!one || !other || one == other || work.Bound(oneType, *one) || work.Bound(otherType, *other) ||
            TakesNothing(oneType) || TakesNothing(otherType) || BoxInBox(work, otherType, *one) ||
            BoxInBox(work, oneType, *other) || !FitsArmor(otherType, action.destination.slot, *one) ||
            !FitsArmor(oneType, action.source.slot, *other) ||
            (!one->Empty() && !FitsPayment(otherType, *one, one->count)) ||
            (!other->Empty() && !FitsPayment(oneType, *other, other->count)))
            return false;
        std::swap(*one, *other);
        work.Touch(action.source);
        work.Touch(action.destination);
        return true;
    }

    bool Drop(StackWork& work, const Action& action) {
        ItemStack* from = FindAtLeast(work, action);
        if (!from || !work.MayTakeFrom(action.source.slotType.containerId))
            return false;
        ItemStack& dropped = work.result.dropped.emplace_back(*from);
        dropped.count = action.count;
        ++work.result.explicitDrops;
        TakeAway(*from, action.count);
        work.Touch(action.source);
        return true;
    }

    bool Destroy(StackWork& work, const Action& action) {
        // Clients destroy what they paid a beacon with. It was taken with the payment.
        if (work.result.beacon && action.source.slotType.containerId == Slot::BeaconPayment)
            return true;
        ItemStack* from = work.creative ? FindAtLeast(work, action) : nullptr;
        if (!from || !work.MayTakeFrom(action.source.slotType.containerId))
            return false;
        TakeAway(*from, action.count);
        work.Touch(action.source);
        return true;
    }

    bool Consume(StackWork& work, const Action& action) {
        const Slot type = action.source.slotType.containerId;
        ItemStack* from = FindAtLeast(work, action);
        if (!from || IsResult(type))
            return false;
        work.consumed.push_back({type, action.source.slot, *from, action.count});
        if (work.recipe && work.recipe->output == "firework_star" &&
            work.recipe->identifier.starts_with("minecraft:firework_star_")) {
            if (work.inventory.output.count != work.times || action.count % work.times != 0)
                return false;
            size_t slots = 0;
            fireworks::StarIngredients inputs;
            for (const auto& used : work.consumed) {
                slots += used.count / work.times;
                if (!inputs.Add(used.item, used.count / work.times))
                    return false;
            }
            if (slots == work.recipe->input.size() && !inputs.Finish(work.inventory.output))
                return false;
        }
        if (work.recipe && work.recipe->output == "firework_rocket" &&
            ItemNameOf(from->networkId) == "minecraft:firework_star") {
            if (work.inventory.output.count != work.times * work.recipe->outputCount ||
                action.count % work.times != 0)
                return false;
            for (int n = 0; n < action.count / work.times; ++n)
                fireworks::AddStar(work.inventory.output, *from);
        }
        if (work.recipe && work.recipe->dyesBox && container::ShulkerItem(from->networkId)) {
            const int32_t stackId = work.inventory.output.stackId;
            work.inventory.output = from->As(work.recipe->outputId);
            work.inventory.output.stackId = stackId;
        }
        TakeAway(*from, action.count);
        work.Touch(action.source);
        return true;
    }

    // The digging wears the tool. Here its slot is only confirmed.
    bool NoteMining(StackWork& work, const Action& action) {
        if (action.hotbarSlot < 0 || action.hotbarSlot >= PlayerInventory::kHotbar)
            return false;
        work.mined.push_back(action.hotbarSlot);
        return true;
    }
}
