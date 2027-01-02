#include "world/actor/interaction/Boats.hpp"
#include "server/level/ActorWorlds.hpp"
#include "network/session/Session.hpp"
#include "network/session/handler/Handlers.hpp"
#include "server/blocks/BlockWorld.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/StackRequests.hpp"
#include "world/container/ContainerWindows.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::server::handler {
    void moveItemsByInput(const proto::PlayerAuthInputPacket& packet, Session& who, StackRequests& requests) {
        if (packet.itemStackRequest) {
            requests.Handle(who, {&*packet.itemStackRequest, 1});
        }
    }

    void moveItems(const proto::ItemStackRequestPacket& packet, Session& who, StackRequests& requests) {
        requests.Handle(who, packet.requests);
    }

    void selectSlot(const proto::MobEquipmentPacket& packet, Session& who, Equipment& equipment) {
        if (packet.windowId == proto::WindowID::Inventory) {
            equipment.SelectHotbar(who, packet.selectedSlot);
        }
    }

    void pickBlock(const proto::BlockPickRequestPacket& packet, Session& who, const BlockWorld& blocks,
                   Equipment& equipment) {
        const auto block = blocks.Read({who.DimensionId(), packet.x, packet.y, packet.z});
        const CatalogItem* item =
            block && who.InReach(packet.x, packet.y, packet.z)
                ? BlockCatalog::Instance().ItemByName(BlockRegistry::Instance().Name(*block))
                : nullptr;
        if (!item) {
            return;
        }
        auto& inventory = who.Inventory();
        const auto hotbar = std::span(inventory.main).first(PlayerInventory::kHotbar);
        const auto slotOf = [&](auto found) {
            return static_cast<int>(found - hotbar.begin());
        };
        const auto holding = std::ranges::find_if(hotbar, [&](const ItemStack& stack) {
            return !stack.Empty() && stack.networkId == item->networkId;
        });
        int slot = slotOf(holding);
        if (holding == hotbar.end()) {
            if (!who.Creative()) {
                return;
            }
            const auto free = std::ranges::find_if(hotbar, &ItemStack::Empty);
            slot = inventory.MainHeld().Empty() || free == hotbar.end() ? inventory.selected : slotOf(free);
            inventory.main[static_cast<size_t>(slot)] =
                inventory.MakeStack(item->networkId, MaxStack(item->networkId));
            who.SendSlot(slot);
        }
        equipment.SelectHotbar(who, slot);
        who.SendHeldSelection();
    }

    void openInventory(const proto::InteractPacket& packet, Session& who, ActorWorlds& actors,
                       ContainerWindows& windows) {
        if (packet.actionId == proto::InteractPacketActionId::LeaveVehicle) {
            auto& world = actors.In(who.DimensionId()).World();
            const auto boat = world.ctx().get<actor::Roster>().find(packet.targetEntityId);
            if (boat != entt::null && world.all_of<actor::Boat>(boat) && world.get<actor::Boat>(boat).driver == who.Id())
                actor::setDriver(world, boat, 0);
            return;
        }
        if (packet.actionId != proto::InteractPacketActionId::OpenInventory) {
            return;
        }
        {
            auto& world = actors.In(who.DimensionId()).World();
            const auto boat = world.ctx().get<actor::Roster>().find(packet.targetEntityId);
            if (boat != entt::null && world.all_of<actor::Boat>(boat) &&
                world.get<actor::Boat>(boat).driver == who.Id() && windows.OpenBoat(who, packet.targetEntityId))
                return;
        }
        proto::ContainerOpenPacket open;
        open.windowId = proto::WindowID::Inventory;
        open.windowType = proto::WindowType::Inventory;
        open.coordinates = {static_cast<int32_t>(std::floor(who.X())),
                            static_cast<int32_t>(std::floor(who.Y())),
                            static_cast<int32_t>(std::floor(who.Z()))};
        open.runtimeEntityId = -1;
        who.Send(open);
    }

    void closeWindow(const proto::ContainerClosePacket& packet, Session& who, ContainerWindows& windows) {
        const int open = who.OpenWindowId();
        if (open >= 0 && static_cast<int>(packet.windowId) != open) {
            who.ResyncStackWindows();
            return;
        }
        if (open < 0 && packet.windowId != proto::WindowID::Inventory) {
            return;
        }
        proto::ContainerClosePacket answer;
        answer.windowId = packet.windowId;
        answer.windowType = who.OpenWindowType();
        answer.server = false;
        windows.Close(who);
        who.Send(answer);
    }

    void toggleCrafterSlot(const proto::ToggleCrafterSlotRequestPacket& packet, Session& who,
                           ContainerWindows& windows) {
        windows.ToggleCrafterSlot(
            who, {who.DimensionId(), packet.position.x, packet.position.y, packet.position.z}, packet.slot,
            packet.disabled);
    }
}
