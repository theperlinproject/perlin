#include "network/session/Session.hpp"
#include "network/session/handler/Handlers.hpp"
#include "plugin/PluginEvents.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/DroppedItems.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/HeldItemUse.hpp"
#include "server/player/ItemClick.hpp"
#include "server/player/PlayerAttack.hpp"
#include "world/actor/interaction/Interaction.hpp"
#include "world/container/ContainerWindows.hpp"

#include <variant>

namespace perlin::server::handler {
    namespace {
        using Kind = proto::TransactionTransactionType;
        using Source = proto::TransactionActionsEntrySourceType;

        // What the client says about a slot must be what the server has in it.
        bool agrees(const ItemStack& slot, const proto::TransactionActionsEntry& from,
                    const proto::TransactionActionsEntry& thrown) {
            const auto& old = from.oldItem;
            const auto& next = from.newItem;
            const int left = static_cast<int>(slot.count) - thrown.newItem.count;
            if (slot.Empty() || slot.networkId != thrown.newItem.networkId ||
                slot.meta != thrown.newItem.metadata || old.networkId != slot.networkId ||
                old.count != slot.count || old.metadata != slot.meta ||
                (old.stackId && *old.stackId != slot.stackId) || left < 0) {
                return false;
            }
            return left == 0
                       ? next.networkId == 0 && next.count == 0
                       : next.networkId == slot.networkId && next.metadata == slot.meta && next.count == left;
        }
    }

    void clickByInput(const proto::PlayerAuthInputPacket& packet, Session& who, ItemClick& clicks) {
        if (packet.transaction) {
            clicks.Handle(who, packet.transaction->data);
        }
    }

    void click(const proto::InventoryTransactionPacket& packet, Session& who, ItemClick& clicks) {
        const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData);
        if (use && packet.transaction.transactionType == Kind::ItemUse) {
            clicks.Handle(who, *use);
        }
    }

    // The drop key outside the inventory: a slot that loses items, and the world that gets them.
    void throwFromSlot(const proto::InventoryTransactionPacket& packet, Session& who, DroppedItems& items,
                       PluginEvents& events) {
        if (packet.transaction.transactionType != Kind::Normal) {
            return;
        }
        const proto::TransactionActionsEntry* from = nullptr;
        const proto::TransactionActionsEntry* thrown = nullptr;
        for (const auto& action : packet.transaction.actions) {
            if (action.sourceType == Source::WorldInteraction && action.flags.value_or(0) == 0) {
                thrown = &action;
            } else if (action.sourceType == Source::Container && action.windowId.value_or(-1) == 0) {
                from = &action;
            }
        }
        if (who.CanAct() && thrown && from && from->slot < PlayerInventory::kMainSlots &&
            thrown->newItem.count != 0) {
            ItemStack& slot = who.Inventory().main[from->slot];
            ItemStack drop = slot;
            drop.count = static_cast<uint16_t>(thrown->newItem.count);
            // A plugin is asked first, so that a refused drop leaves the slot as it was.
            if (agrees(slot, *from, *thrown) && !events.ItemDrop(who, drop)) {
                slot.count = static_cast<uint16_t>(slot.count - drop.count);
                if (slot.count == 0) {
                    slot = {};
                }
                who.NoteActive();
                items.SpawnFrom(who, drop, false);
            }
        }
        who.SendInventory();
    }

    void resync(const proto::InventoryTransactionPacket& packet, Session& who) {
        if (packet.transaction.transactionType == Kind::InventoryMismatch) {
            who.SendInventory();
        }
    }

    void useOnEntity(const proto::InventoryTransactionPacket& packet, Session& who, ActorWorlds& actors,
                     Equipment& equipment, PlayerAttack& attack, ContainerWindows& windows) {
        const auto* on =
            std::get_if<proto::TransactionTransactionDataCase1>(&packet.transaction.transactionData);
        if (packet.transaction.transactionType != Kind::ItemUseOnEntity || !on || !who.CanAct()) {
            return;
        }
        who.NoteActive();
        auto& inventory = who.Inventory();
        if (on->hotbarSlot < 0 || on->hotbarSlot >= PlayerInventory::kHotbar) {
            who.SendInventory();
            return;
        }
        equipment.SelectHotbar(who, on->hotbarSlot);
        const HandInUse hand(inventory, on->hand == 1);
        if (!inventory.MatchesHeld(on->heldItem)) {
            who.SendInventory();
        } else if (on->actionType == proto::TransactionTransactionDataCase1ActionType::Attack) {
            attack.Strike(who, on->entityRuntimeId);
        } else if (who.Sneaking() && windows.OpenBoat(who, on->entityRuntimeId)) {
            // A sneaking use on a chest boat opens its chest without boarding it.
        } else {
            actor::interact(actors.In(who.DimensionId()).World(), who, on->entityRuntimeId);
        }
    }

    void releaseItem(const proto::InventoryTransactionPacket& packet, Session& who, HeldItemUse& itemUse) {
        const auto* release =
            std::get_if<proto::TransactionTransactionDataCase2>(&packet.transaction.transactionData);
        if (packet.transaction.transactionType == Kind::ItemRelease && release && who.CanAct()) {
            itemUse.Release(who,
                            release->actionType == proto::TransactionTransactionDataCase2ActionType::Consume);
        }
    }
}
