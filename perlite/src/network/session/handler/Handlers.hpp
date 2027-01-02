#pragma once
#include "protocol/Packets.hpp"

namespace perlin::server {
    class ActorWorlds;
    class BlockDigging;
    class BlockTouches;
    class BlockWorld;
    class CommandRegistry;
    class ContainerWindows;
    class ContentRegistry;
    class Equipment;
    class HeldItemUse;
    class ItemClick;
    class LevelBlocks;
    class PlayerAttack;
    class PlayerDamage;
    class PlayerDeath;
    class PlayerList;
    class PluginEvents;
    class Session;
    class SleepCycle;
    class StackRequests;
    class TickRate;
    class DroppedItems;
    struct WorldClock;

    // A handler gets the packet, the player who sent it, and the parts of the server that it needs.
    // One that returns false keeps the packet from the handlers after it.
    namespace handler {
        // Connection.cpp
        void reportViolation(const proto::PacketViolationWarningPacket& packet, Session& who);
        void noteDisconnect(const proto::DisconnectPacket& packet, Session& who);
        void answerTickSync(const proto::TickSyncPacket& packet, Session& who, const WorldClock& clock);
        void answerLatency(const proto::NetworkStackLatencyPacket& packet, Session& who);
        void receiveModMessage(const proto::ScriptMessagePacket& packet, Session& who,
                               ContentRegistry& content, PluginEvents& events);

        // Chat.cpp
        void chat(const proto::TextPacket& packet, Session& who, const PlayerList& players,
                  CommandRegistry& commands, PluginEvents& events);
        void runCommand(const proto::CommandRequestPacket& packet, Session& who, CommandRegistry& commands);
        void answerForm(const proto::ModalFormResponsePacket& packet, Session& who, PluginEvents& events);

        // Social.cpp
        void animate(const proto::AnimatePacket& packet, Session& who, const PlayerList& players);
        void changeSkin(const proto::PlayerSkinPacket& packet, Session& who, const PlayerList& players);
        void emote(const proto::EmotePacket& packet, Session& who, const PlayerList& players);
        void makeSound(const proto::LevelSoundEventPacket& packet, Session& who, const PlayerList& players);

        // Movement.cpp
        bool moveByInput(const proto::PlayerAuthInputPacket& packet, Session& who, PluginEvents& events,
                         Equipment& equipment, ActorWorlds& actors);
        void changeStance(const proto::PlayerAuthInputPacket& packet, Session& who);
        void moveAndFall(const proto::PlayerAuthInputPacket& packet, Session& who, const BlockWorld& blocks,
                         const BlockTouches& touches, PlayerDamage& damage);
        void moveWithoutInput(const proto::MovePlayerPacket& packet, Session& who);
        void respawn(const proto::RespawnPacket& packet, Session& who, PlayerDeath& death);

        // Actions.cpp
        void digByInput(const proto::PlayerAuthInputPacket& packet, Session& who, BlockDigging& digging);
        bool confirmDimension(const proto::PlayerActionPacket& packet, Session& who, const TickRate& rate);
        void act(const proto::PlayerActionPacket& packet, Session& who, Equipment& equipment,
                 SleepCycle& sleep);
        void digByAction(const proto::PlayerActionPacket& packet, Session& who, BlockDigging& digging);

        // Items.cpp
        void clickByInput(const proto::PlayerAuthInputPacket& packet, Session& who, ItemClick& clicks);
        void click(const proto::InventoryTransactionPacket& packet, Session& who, ItemClick& clicks);
        void throwFromSlot(const proto::InventoryTransactionPacket& packet, Session& who, DroppedItems& items,
                           PluginEvents& events);
        void resync(const proto::InventoryTransactionPacket& packet, Session& who);
        void useOnEntity(const proto::InventoryTransactionPacket& packet, Session& who, ActorWorlds& actors,
                         Equipment& equipment, PlayerAttack& attack, ContainerWindows& windows);
        void releaseItem(const proto::InventoryTransactionPacket& packet, Session& who, HeldItemUse& itemUse);

        // Inventory.cpp
        void moveItemsByInput(const proto::PlayerAuthInputPacket& packet, Session& who,
                              StackRequests& requests);
        void moveItems(const proto::ItemStackRequestPacket& packet, Session& who, StackRequests& requests);
        void selectSlot(const proto::MobEquipmentPacket& packet, Session& who, Equipment& equipment);
        void pickBlock(const proto::BlockPickRequestPacket& packet, Session& who, const BlockWorld& blocks,
                       Equipment& equipment);
        void openInventory(const proto::InteractPacket& packet, Session& who, ActorWorlds& actors,
                           ContainerWindows& windows);
        void closeWindow(const proto::ContainerClosePacket& packet, Session& who, ContainerWindows& windows);
        void toggleCrafterSlot(const proto::ToggleCrafterSlotRequestPacket& packet, Session& who,
                               ContainerWindows& windows);
    }
}
