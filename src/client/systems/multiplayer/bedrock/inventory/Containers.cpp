#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;
    session::FurnaceProgress bedrock::InventoryState::Furnace() const {
        session::FurnaceProgress out;
        int window = -1, kind = -1;
        {
            std::lock_guard lock(game.statusMutex);
            window = chestWindow;
            kind = game.inventory.furnaceKind;
        }
        if (kind < 0 || window < 0)
            return out;
        std::lock_guard<std::mutex> lk(game.worldExtraMutex);
        const auto it = game.serverUi.windowData.find(window);
        if (it == game.serverUi.windowData.end())
            return out;
        const auto get = [&](int k) {
            const auto v = it->second.find(k);
            return v == it->second.end() ? 0 : v->second;
        };
        const float total = kind == 0 ? 200.0f : 100.0f;
        out.cook = std::clamp(static_cast<float>(get(0)) / total, 0.0f, 1.0f);
        const int max = get(2);
        out.burn =
            max > 0 ? std::clamp(static_cast<float>(get(1)) / static_cast<float>(max), 0.0f, 1.0f) : 0.0f;
        return out;
    }

    bool bedrock::InventoryState::Open() {
        InteractPacket p;
        p.actionId = InteractPacketActionId::OpenInventory;
        p.targetEntityId = game.motionState.runtimeId;
        p.hasPosition = false;
        {
            std::lock_guard lock(game.statusMutex);
            ownInventoryAskedAt = std::chrono::steady_clock::now();
        }
        Log("inventory", "open (Interact OpenInventory, runtime id {})", game.motionState.runtimeId);
        return game.Send(p);
    }

    bool bedrock::InventoryState::OpenMount() {
        const int64_t uid = game.motionState.ridingUid.load();
        entity::Entity mount;
        if (uid == 0 || !game.entities.FindUnique(uid, mount))
            return false;
        InteractPacket p;
        p.actionId = InteractPacketActionId::OpenInventory;
        p.targetEntityId = mount.runtimeId;
        p.hasPosition = false;
        Log("inventory", "open mount inventory (target {})", mount.runtimeId);
        return game.Send(p);
    }

    bool bedrock::InventoryState::Close() {
        ReturnCursor();
        {
            std::lock_guard lock(game.statusMutex);
            closeWanted = true;
        }
        game.PumpInventory();
        return true;
    }

    void bedrock::InventoryState::ResetContainerStateLocked() {
        auto& slots = game.inventory;

        ++containerGeneration;
        virtualContainerSession.reset();
        virtualCloseRequested = false;
        queue.clear();
        game.inventoryWindow = {};
        serverClosedInventory = false;
        horseJustOpened = false;
        closeWanted = false;
        inventoryWindow = 0;
        inventoryWindowType = WindowType::Inventory;
        serverCloseWindowType = WindowType::None;
        slots.horseOpen = false;
        horseWindow = -1;
        slots.chestOpen = false;
        slots.furnaceKind = -1;
        chestWindow = -1;
        pendingWindows.clear();
        for (int a = inventory::kWork0; a < inventory::kTotal; ++a) {
            InfoLocked(a) = {};
            RawLocked(a) = {};
            ++itemSlotRevisions[a];
        }
        slots.chestSlots = 0;
        slots.horseChestSlots = 0;
        RecomputeOutputLocked();
    }

    bool bedrock::InventoryState::SendCloseNow() {
        int window;
        std::optional<uint64_t> virtualSession;
        bool requested = false;
        {
            std::lock_guard lock(game.statusMutex);
            if (!game.inventoryWindow.open)
                return true;
            window = inventoryWindow;
            virtualSession = virtualContainerSession;
            requested = virtualCloseRequested;
            ResetContainerStateLocked();
        }
        if (virtualSession) {
            // A virtual container is closed by session: the client reports the close, or
            // confirms the one the server requested.
            VirtualContainerClosePacket v;
            v.sessionId = *virtualSession;
            v.kind = requested ? VirtualContainerClosePacketKind::Confirmed
                               : VirtualContainerClosePacketKind::Closed;
            v.cause = requested ? VirtualContainerClosePacketCause::ServerRequested
                                : VirtualContainerClosePacketCause::UserClosed;
            Log("inventory", "close virtual container {} (window {})", v.sessionId, window);
            return game.Send(v);
        }
        ContainerClosePacket p;
        p.windowId = static_cast<WindowID>(window);
        p.windowType = WindowType::None;
        p.server = false;
        Log("inventory", "close window {}", window);
        return game.Send(p);
    }

    bool bedrock::InventoryState::TakeServerClose() {
        std::lock_guard lock(game.statusMutex);
        if (!serverClosedInventory || !game.inventoryWindow.open ||
            inventoryWindowType != serverCloseWindowType)
            return false;
        serverClosedInventory = false;
        return true;
    }
}
