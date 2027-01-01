#include "server/player/StackRequests.hpp"

#include "network/session/Session.hpp"
#include "plugin/PluginEvents.hpp"
#include "server/TickRate.hpp"
#include "server/level/DroppedItems.hpp"
#include "server/player/PlayerList.hpp"
#include "server/player/component/StackAnswers.hpp"
#include "world/container/ContainerKind.hpp"
#include "world/container/ContainerWindows.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::server {
    namespace {
        using Slot = proto::ContainerSlotType;

        constexpr size_t kEnchantSlot = 14;
        constexpr size_t kFurnaceResult = 2;

        // The slots that belong to the player, whatever window is open.
        bool PlayersOwn(Slot slot) {
            return slot == Slot::HotbarAndInventory || slot == Slot::Hotbar || slot == Slot::Inventory ||
                   slot == Slot::Armor || slot == Slot::Offhand || slot == Slot::Cursor ||
                   slot == Slot::CraftingInput;
        }

        float ExperienceOf(const std::string& smelted) {
            if (smelted.ends_with("_ingot") || smelted == "minecraft:netherite_scrap")
                return smelted.contains("gold") ? 1.0f : smelted.contains("netherite") ? 2.0f : 0.7f;
            if (smelted == "minecraft:diamond" || smelted == "minecraft:emerald" ||
                smelted == "minecraft:green_dye" || smelted == "minecraft:lime_dye")
                return 1.0f;
            if (smelted == "minecraft:redstone")
                return 0.3f;
            if (smelted == "minecraft:lapis_lazuli" || smelted == "minecraft:quartz")
                return 0.2f;
            if (smelted.starts_with("minecraft:cooked_") || smelted == "minecraft:baked_potato" ||
                smelted == "minecraft:dried_kelp" || smelted.ends_with("terracotta"))
                return 0.35f;
            if (smelted == "minecraft:charcoal" || smelted == "minecraft:sponge")
                return 0.15f;
            return 0.1f;
        }
    }

    StackRequests::StackRequests(const TickRate& rate, const PlayerList& players, ContainerWindows& windows,
                                 DroppedItems& items, PluginEvents& events)
        : rate(rate), players(players), windows(windows), items(items), events(events) {}

    bool StackRequests::DropAllowed(Session& who, const RequestResult& result) {
        return std::ranges::none_of(std::span(result.dropped).first(result.explicitDrops),
                                    [&](const ItemStack& stack) {
                                        return events.ItemDrop(who, stack);
                                    });
    }

    void StackRequests::RewardSmelting(Session& who, const ItemStack& before) {
        const auto& container = who.Inventory().container;
        if (before.Empty() || container.size() <= kFurnaceResult)
            return;
        const ItemStack& now = container[kFurnaceResult];
        const int left = now.networkId == before.networkId ? now.count : 0;
        if (left >= before.count)
            return;
        const float total =
            ExperienceOf(ItemNameOf(before.networkId)) * static_cast<float>(before.count - left);
        // A part of a point is given now and then.
        const float whole = std::floor(total);
        const bool lucky = std::uniform_real_distribution<float>(0.0f, 1.0f)(rng) < total - whole;
        who.AddExperience(static_cast<int>(whole) + (lucky ? 1 : 0));
    }

    proto::ItemStackResponsesEntry StackRequests::Answer(Session& who, const proto::ItemStackRequest& request,
                                                         Changes& changes) {
        auto& inventory = who.Inventory();
        if (rate.Paused() || !who.CanAct()) {
            changes.refresh = true;
            return MakeResponse(inventory, request.requestId, {});
        }
        const bool furnace = container::Cooks(inventory.containerKind) && inventory.container.size() == 3;
        const ItemStack smelted = furnace ? inventory.container[kFurnaceResult] : ItemStack{};
        const ItemStack enchanting = inventory.craft[kEnchantSlot];
        inventory.levels = who.XpLevel();
        inventory.beaconLayers = windows.BeaconLayers(who);
        PlayerInventory staged = inventory;
        RequestResult result = ApplyStackRequest(staged, request, who.Creative());
        if (!result.ok || !DropAllowed(who, result)) {
            changes.refresh = true;
            return MakeResponse(inventory, request.requestId, {});
        }
        inventory = std::move(staged);
        changes.refresh |= result.inventoryRefresh;
        for (const auto& [slot, index] : result.touched) {
            changes.armor |= slot == Slot::Armor;
            changes.container |= !PlayersOwn(slot);
        }
        if (result.levelsSpent > 0)
            who.AddLevels(-result.levelsSpent);
        if (result.enchanted)
            inventory.enchantSeed = static_cast<uint32_t>(rng());
        const ItemStack& toEnchant = inventory.craft[kEnchantSlot];
        if (inventory.containerKind == container::Enchanting &&
            (result.enchanted || !toEnchant.Same(enchanting) || toEnchant.count != enchanting.count))
            who.SendEnchantOffers();
        if (furnace)
            RewardSmelting(who, smelted);
        if (result.beacon)
            windows.SetBeacon(who, result.beacon->first, result.beacon->second);
        auto answer = MakeResponse(inventory, request.requestId, result);
        // Plugins were asked about what the player drops, not about what found no room.
        for (size_t i = 0; i < result.dropped.size(); ++i)
            items.SpawnFrom(who, result.dropped[i], i >= result.explicitDrops);
        return answer;
    }

    void StackRequests::Handle(Session& who, std::span<const proto::ItemStackRequest> requests) {
        if (requests.empty())
            return;
        auto& recent = who.Get<player::StackAnswers>().recent;
        proto::ItemStackResponsePacket reply;
        Changes changes;
        for (const proto::ItemStackRequest& request : requests) {
            const auto known =
                std::ranges::find(recent, request.requestId, &proto::ItemStackResponsesEntry::requestId);
            if (request.requestId < 0 && known != recent.end()) {
                reply.responses.push_back(*known);
                changes.refresh = true;
                continue;
            }
            const bool acts = !rate.Paused() && who.CanAct();
            reply.responses.push_back(Answer(who, request, changes));
            if (request.requestId >= 0 || !acts)
                continue;
            if (recent.size() >= 64)
                recent.erase(recent.begin());
            recent.push_back(reply.responses.back());
        }
        if (changes.armor)
            players.ShowArmor(who);
        if (changes.container)
            windows.Sync(who);
        who.Send(reply);
        if (changes.refresh)
            who.ResyncStackWindows();
    }
}
