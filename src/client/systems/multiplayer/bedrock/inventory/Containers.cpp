#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/StatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    session::FurnaceProgress bedrock::InventoryState::Furnace() const {
        session::FurnaceProgress out;
        int window = -1;
        int kind = -1;
        window = chestWindow;
        kind = game.Carried().inventory.furnaceKind;
        if (kind < 0 || window < 0)
            return out;
        const auto it = game.ServerUi().windowData.find(window);
        if (it == game.ServerUi().windowData.end())
            return out;
        enum FurnaceProperty : int { CookTicks = 0, RemainingFuelTicks = 1, TotalFuelTicks = 2 };
        const auto readProperty = [&](FurnaceProperty property) {
            const auto value = it->second.find(property);
            return value == it->second.end() ? 0 : value->second;
        };
        constexpr int kRegularFurnace = 0;
        const float cookDurationTicks = kind == kRegularFurnace ? 200.0f : 100.0f;
        out.cook = std::clamp(static_cast<float>(readProperty(CookTicks)) / cookDurationTicks, 0.0f, 1.0f);
        const int fuelDurationTicks = readProperty(TotalFuelTicks);
        out.burn = fuelDurationTicks > 0 ? std::clamp(static_cast<float>(readProperty(RemainingFuelTicks)) /
                                                          static_cast<float>(fuelDurationTicks),
                                                      0.0f, 1.0f)
                                         : 0.0f;
        return out;
    }

    bool bedrock::InventoryState::Open() {
        // A screen now needs the window that a swap asked for.
        openedForSwap = false;
        if (!SwapWaitsForInventory())
            offhandSwapSlot.reset();
        return AskForInventory();
    }

    bool bedrock::InventoryState::AskForInventory() {
        InteractPacket packet;
        packet.actionId = InteractPacketActionId::OpenInventory;
        packet.targetEntityId = game.Movement().runtimeId;
        packet.hasPosition = false;
        ownInventoryAskedAt = std::chrono::steady_clock::now();
        ownInventoryUnwanted = false;
        Log("inventory", "open (Interact OpenInventory, runtime id {})", game.Movement().runtimeId);
        return game.Send(packet);
    }

    bool bedrock::InventoryState::OpenMount() {
        const int64_t mountId = game.Movement().ridingUid;
        entity::Entity mount;
        if (mountId == 0 || !game.Entities().FindUnique(mountId, mount))
            return false;
        InteractPacket packet;
        packet.actionId = InteractPacketActionId::OpenInventory;
        packet.targetEntityId = mount.runtimeId;
        packet.hasPosition = false;
        // The server can answer with the mount's window or with the player inventory.
        ownInventoryAskedAt = std::chrono::steady_clock::now();
        ownInventoryUnwanted = false;
        Log("inventory", "open mount inventory (target {})", mount.runtimeId);
        return game.Send(packet);
    }

    bool bedrock::InventoryState::Close() {
        ReturnCursor();
        ownInventoryUnwanted = ownInventoryAskedAt.has_value();
        closeWanted = true;
        game.PumpInventory();
        return true;
    }

    void bedrock::InventoryState::ResetContainerState() {
        auto& slots = game.Carried().inventory;

        ++containerGeneration;
        virtualContainerSession.reset();
        virtualCloseRequested = false;
        queue.clear();
        game.Carried().window = {};
        serverClosedInventory = false;
        horseJustOpened = false;
        closeWanted = false;
        inventoryWindow = 0;
        inventoryWindowType = WindowType::Inventory;
        serverCloseWindowType = WindowType::None;
        slots.horseOpen = false;
        horseWindow = -1;
        slots.chestOpen = false;
        slots.virtualContainer = false;
        slots.furnaceKind = -1;
        slots.smithingOpen = false;
        chestWindow = -1;
        pendingWindows.clear();
        SetChestSize(0);
        const int endAddress = inventory::kChest0 + static_cast<int>(slots.chest.size());
        for (int address = inventory::kWork0; address < endAddress; ++address) {
            Info(address) = {};
            Raw(address) = {};
            ++itemSlotRevisions[address];
        }
        slots.horseChestSlots = 0;
        RecomputeOutput();
    }

    bool bedrock::InventoryState::SendCloseNow() {
        int window;
        std::optional<uint64_t> virtualSession;
        bool requested = false;
        if (!game.Carried().window.open)
            return true;
        window = inventoryWindow;
        virtualSession = virtualContainerSession;
        requested = virtualCloseRequested;
        ResetContainerState();
        if (virtualSession) {
            // A virtual container is closed by session: the client reports the close, or
            // confirms the one the server requested.
            VirtualContainerClosePacket closePacket;
            closePacket.sessionId = *virtualSession;
            closePacket.kind = requested ? VirtualContainerClosePacketKind::Confirmed
                                         : VirtualContainerClosePacketKind::Closed;
            closePacket.cause = requested ? VirtualContainerClosePacketCause::ServerRequested
                                          : VirtualContainerClosePacketCause::UserClosed;
            Log("inventory", "close virtual container {} (window {})", closePacket.sessionId, window);
            return game.Send(closePacket);
        }
        ContainerClosePacket packet;
        packet.windowId = static_cast<WindowID>(window);
        packet.windowType = WindowType::None;
        packet.server = false;
        Log("inventory", "close window {}", window);
        return game.Send(packet);
    }

    bool bedrock::InventoryState::TakeServerClose() {
        if (!serverClosedInventory || !game.Carried().window.open ||
            inventoryWindowType != serverCloseWindowType)
            return false;
        serverClosedInventory = false;
        return true;
    }
}
