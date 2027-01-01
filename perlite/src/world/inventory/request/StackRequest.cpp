#include "world/container/ContainerKind.hpp"
#include "world/crafting/Recipes.hpp"
#include "world/inventory/request/Actions.hpp"

#include <algorithm>

namespace perlin::server {
    using namespace stackrequest;

    namespace {
        using Type = proto::ItemStackRequestActionsEntryTypeId;

        bool Run(StackWork& work, const Action& action) {
            switch (action.typeId) {
            case Type::Take:
            case Type::Place:
                return Transfer(work, action);
            case Type::Swap:
                return Swap(work, action);
            case Type::Drop:
                return Drop(work, action);
            case Type::Destroy:
                return Destroy(work, action);
            case Type::Consume:
                return Consume(work, action);
            case Type::MineBlock:
                return NoteMining(work, action);
            case Type::CraftCreative:
                return TakeCreative(work, action);
            case Type::CraftRecipe:
            case Type::CraftRecipeAuto:
                return work.inventory.containerKind == container::Enchanting ? Enchant(work, action)
                                                                             : Craft(work, action);
            case Type::CraftGrindstoneRequest:
                return Grind(work, action);
            case Type::CraftLoomRequest:
                return Weave(work, action);
            case Type::BeaconPayment:
                return PayBeacon(work, action);
            case Type::Optional:
                return UseAnvil(work, action);
            case Type::NonImplemented:
            case Type::ResultsDeprecated:
                return true;
            default:
                return false;
            }
        }

        // Empty buckets and bottles: into the inventory, and what does not fit to the ground.
        void GiveByproducts(StackWork& work) {
            auto& inventory = work.inventory;
            const auto before = inventory.main;
            for (const RecipeOutput& by : work.recipe->byproducts) {
                ItemStack stack;
                stack.networkId = by.itemId;
                stack.meta = static_cast<uint16_t>(by.metadata);
                stack.count = static_cast<uint16_t>(by.count * work.times);
                stack.count = static_cast<uint16_t>(inventory.Give(stack));
                if (stack.count > 0)
                    work.result.dropped.push_back(stack);
            }
            for (size_t i = 0; i < before.size(); ++i)
                if (!inventory.main[i].Same(before[i]) || inventory.main[i].count != before[i].count)
                    work.Touch(Slot::HotbarAndInventory, static_cast<int>(i));
            work.result.inventoryRefresh = true;
        }
    }

    RequestResult ApplyStackRequest(PlayerInventory& inventory, const proto::ItemStackRequest& request,
                                    bool creative) {
        StackWork work(inventory, request, creative);
        const auto allowed = [&](const Action& action) {
            return Run(work, action);
        };
        // A made item must be paid for and taken in the same request. Nothing is kept of a refused one.
        const auto leftOver = [&] {
            return (work.recipe || work.offered) && !work.inventory.output.Empty();
        };
        if (request.actions.size() > 1024 || !std::ranges::all_of(request.actions, allowed) ||
            !PaidFor(work) || leftOver())
            return {};
        if (work.recipe && !work.recipe->byproducts.empty())
            GiveByproducts(work);
        work.inventory.output = {};
        for (const auto& [type, slot] : work.result.touched)
            if (ItemStack* stack = work.inventory.Resolve(type, slot); stack && !stack->Empty())
                stack->stackId = work.inventory.NewStackId();
        // After the new ids: the tool itself has not changed.
        for (const int slot : work.mined)
            work.Touch(Slot::Hotbar, slot);
        inventory = std::move(work.inventory);
        work.result.ok = true;
        return std::move(work.result);
    }

    proto::ItemStackResponsesEntry MakeResponse(PlayerInventory& inv, int32_t requestId,
                                                const RequestResult& result) {
        proto::ItemStackResponsesEntry entry;
        entry.requestId = requestId;
        entry.status = result.ok ? proto::ItemStackResponsesEntryStatus::Ok
                                 : proto::ItemStackResponsesEntryStatus::Error;
        if (!result.ok)
            return entry;
        std::vector<proto::ItemStackResponsesEntryContainersEntry> containers;
        for (const auto& [type, slot] : result.touched) {
            const ItemStack* s = inv.Resolve(type, slot);
            if (!s)
                continue;
            auto it = std::ranges::find_if(containers, [&](const auto& c) {
                return c.slotType.containerId == type;
            });
            if (it == containers.end()) {
                proto::ItemStackResponsesEntryContainersEntry c;
                c.slotType.containerId = type;
                containers.push_back(std::move(c));
                it = containers.end() - 1;
            }
            proto::ItemStackResponsesEntryContainersEntrySlotsEntry slotEntry;
            slotEntry.slot = static_cast<uint8_t>(slot);
            slotEntry.hotbarSlot = static_cast<uint8_t>(slot);
            slotEntry.count = s->Empty() ? 0 : static_cast<uint8_t>(std::min<int>(s->count, 255));
            slotEntry.itemStackId = s->Empty() ? 0 : s->stackId;
            slotEntry.customName = s->name;
            slotEntry.filteredCustomName = s->name;
            slotEntry.durabilityCorrection = s->damage;
            it->slots.push_back(std::move(slotEntry));
        }
        entry.containers = std::move(containers);
        return entry;
    }
}
