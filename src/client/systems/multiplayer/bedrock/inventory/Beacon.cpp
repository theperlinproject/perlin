#include "client/systems/blocks/BeaconShape.hpp"
#include "client/systems/blocks/BlockEntities.hpp"
#include "client/systems/multiplayer/InventoryTransactions.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

#include <algorithm>
#include <string_view>

namespace perlin {
    using namespace proto;
    using session::BeaconChoice;

    namespace {
        ItemStackRequestActionsEntry ActionOf(ItemStackRequestActionsEntryTypeId type) {
            ItemStackRequestActionsEntry action;
            action.typeId = type;
            action.legacyTypeId = bedrock::actions::LegacyActionId(type);
            return action;
        }
    }

    bool bedrock::InventoryState::PaysBeacon(const session::ItemStackInfo& item) {
        static constexpr std::string_view payments[]{"iron_ingot", "gold_ingot", "diamond", "emerald",
                                                     "netherite_ingot"};
        std::string_view name = item.name;
        if (name.starts_with("minecraft:"))
            name.remove_prefix(10);
        return std::ranges::contains(payments, name);
    }

    int bedrock::InventoryState::CapacityOf(int address, int itemCapacity) const {
        if (game.Carried().inventory.beaconOpen && address == inventory::kChest0)
            return 1;
        return inventory::SlotCapacity(address, itemCapacity);
    }

    void bedrock::InventoryState::OpenBeacon(int x, int y, int z) {
        auto& slots = game.Carried().inventory;
        slots.chestTitle = "container.beacon";
        slots.beacon = {.layers = ShapeOfBeacon(game.NetLevel(), x, y, z).layers};
        BlockEntity block;
        if (game.BlockEntities().Get(x, y, z, block)) {
            slots.beacon.primary = block.beaconEffects[0];
            slots.beacon.secondary = block.beaconEffects[1];
        }
        SetChestSize(1);
        game.Carried().window.chestJustOpened = true;
        std::ranges::fill(slots.chest, session::ItemStackInfo{});
        std::ranges::fill(chestRaw, ItemV4{});
    }

    void bedrock::InventoryState::SelectBeaconEffect(int button) {
        BeaconChoice& chosen = game.Carried().inventory.beacon;
        for (const auto& offered : java::BeaconButtons(chosen.layers, chosen.primary, chosen.secondary)) {
            if (offered.id != button || !offered.enabled || offered.selected)
                continue;
            constexpr int secondTier = 3;
            if (offered.tier == secondTier) {
                chosen.secondary = offered.effect;
            } else {
                // A second level goes along with the effect it strengthens.
                if (chosen.secondary == chosen.primary)
                    chosen.secondary = 0;
                chosen.primary = offered.effect;
            }
            return;
        }
    }

    bool bedrock::InventoryState::ConfirmBeacon() {
        const auto& slots = game.Carried().inventory;
        if (!slots.beaconOpen || slots.beacon.primary == 0 || Info(inventory::kChest0).Empty())
            return false;
        Enqueue([this, chosen = slots.beacon](ItemStackRequest& request) {
            auto& payment = Info(inventory::kChest0);
            auto& raw = Raw(inventory::kChest0);
            if (!game.Carried().inventory.beaconOpen || payment.Empty())
                return false;
            auto pay = ActionOf(ItemStackRequestActionsEntryTypeId::BeaconPayment);
            pay.primaryEffect = chosen.primary;
            pay.secondaryEffect = chosen.secondary;
            request.actions.push_back(pay);
            auto destroy = ActionOf(ItemStackRequestActionsEntryTypeId::Destroy);
            destroy.count = 1;
            StackAddress(destroy.source, inventory::kChest0, raw);
            request.actions.push_back(destroy);
            payment = {};
            raw = {};
            return true;
        });
        return true;
    }
}
