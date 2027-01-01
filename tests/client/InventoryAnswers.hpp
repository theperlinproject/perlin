#pragma once
#include "client/systems/multiplayer/bedrock/GameSession.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace perlin::test {
    // The answer of a server that did what the client predicted: it lists every slot of the request.
    inline proto::ItemStackResponsesEntry Accepted(const session::InventoryView& view,
                                                   const proto::ItemStackRequest& request) {
        proto::ItemStackResponsesEntry answer;
        answer.status = proto::ItemStackResponsesEntryStatus::Ok;
        answer.requestId = request.requestId;
        answer.containers.emplace();
        const auto count = [&](int address) {
            if (address < inventory::kHotbarCount)
                return view.hotbar[address].count;
            if (address < inventory::kInventoryCount)
                return view.main[address - inventory::kHotbarCount].count;
            if (address < inventory::kOffhand)
                return view.armor[address - inventory::kArmor0].count;
            if (address == inventory::kOffhand)
                return view.offhand.count;
            if (address < inventory::kOutput)
                return view.craft[address - inventory::kCraft0].count;
            if (address == inventory::kCursor)
                return view.cursor.count;
            if (address < inventory::kPlayerSlots)
                return view.work[address - inventory::kWork0].count;
            if (address < inventory::kChest0)
                return view.horse[address - inventory::kHorse0].count;
            return view.chest[address - inventory::kChest0].count;
        };
        const auto list = [&](const proto::StackRequestSlotInfo& at) {
            const int address =
                inventory::ResponseAddress(at.slotType.containerId, at.slot,
                                           {view.chestOpen, view.horseOpen, view.furnaceKind, view.chestSlots,
                                            view.smithingOpen, view.beaconOpen});
            if (address < 0 || address == inventory::kOutput)
                return;
            proto::ItemStackResponsesEntryContainersEntry container;
            container.slotType.containerId = at.slotType.containerId;
            proto::ItemStackResponsesEntryContainersEntrySlotsEntry slot;
            slot.slot = at.slot;
            slot.hotbarSlot = at.slot;
            slot.count = static_cast<uint8_t>(count(address));
            container.slots.push_back(slot);
            answer.containers->push_back(container);
        };
        for (const auto& action : request.actions) {
            list(action.source);
            list(action.destination);
        }
        return answer;
    }
}
