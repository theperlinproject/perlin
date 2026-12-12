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
    GameSession::ItemStackInfo& GameSession::InvInfoLocked(int a) {
        if (a < 9)
            return inventory.hotbar[a];
        if (a < 36)
            return inventory.main[a - 9];
        if (a < 40)
            return inventory.armor[a - 36];
        if (a == kInvOffhand)
            return inventory.offhand;
        if (a < kInvOutput)
            return inventory.craft[a - kInvCraft0];
        if (a == kInvOutput)
            return inventory.output;
        if (a >= kInvChest0 && a < kInvTotal)
            return inventory.chest[a - kInvChest0];
        if (a >= kInvHorse0 && a < kInvChest0)
            return inventory.horse[a - kInvHorse0];
        if (a >= kInvWork0)
            return inventory.work[a - kInvWork0];
        return inventory.cursor;
    }

    ItemV4& GameSession::InvRawLocked(int a) {
        if (a >= kInvChest0 && a < kInvTotal)
            return inventoryState.chestRaw[a - kInvChest0];
        if (a >= kInvHorse0 && a < kInvChest0)
            return inventoryState.horseRaw[a - kInvHorse0];
        return a < 36 ? inventoryState.inventoryRaw[a] : inventoryState.extraRaw[a - 36];
    }

    int GameSession::WearableSwapSlotLocked(int heldAddress, bool creative) {
        const auto& held = InvRawLocked(heldAddress);
        const int slot = ArmorSlotOf(InvInfoLocked(heldAddress).name);
        if (slot < 0 || slot >= 4 || held.networkId == 0 || held.count == 0)
            return -1;

        const auto& worn = InvRawLocked(kInvArmor0 + slot);
        if (!inventory::WearableTransferAllowed(held.count, worn.count))
            return -1;
        const auto* heldNbt = NbtOf(held);
        const auto* wornNbt = NbtOf(worn);
        const auto wornInfo = wornNbt ? ParseItemNbt(*wornNbt) : ItemNbtInfo{};
        constexpr int curseOfBinding = 27;
        const bool bound = std::ranges::any_of(wornInfo.activeEnchants, [](const auto& enchant) {
            return enchant.first == curseOfBinding && enchant.second > 0;
        });
        if ((heldNbt && ParseItemNbt(*heldNbt).lockedInSlot) || wornInfo.lockedInSlot ||
            (!creative && bound) || (held.count == worn.count && SameStack(held, worn)))
            return -1;
        return slot;
    }

    const ItemV4& session::InventoryState::InvSnapshot::Raw(int a) const {
        if (a >= inventory::kChest0)
            return chest[a - inventory::kChest0];
        if (a >= inventory::kHorse0)
            return horse[a - inventory::kHorse0];
        return a < 36 ? raw[a] : extra[a - 36];
    }

    const GameSession::ItemStackInfo& session::InventoryState::InvSnapshot::Info(int a) const {
        if (a < 9)
            return view.hotbar[a];
        if (a < 36)
            return view.main[a - 9];
        if (a < inventory::kOffhand)
            return view.armor[a - inventory::kArmor0];
        if (a == inventory::kOffhand)
            return view.offhand;
        if (a < inventory::kOutput)
            return view.craft[a - inventory::kCraft0];
        if (a == inventory::kOutput)
            return view.output;
        if (a == inventory::kCursor)
            return view.cursor;
        if (a < inventory::kPlayerSlots)
            return view.work[a - inventory::kWork0];
        if (a < inventory::kChest0)
            return view.horse[a - inventory::kHorse0];
        return view.chest[a - inventory::kChest0];
    }

    GameSession::InvSnapshot GameSession::CaptureInventoryLocked() const {
        InvSnapshot snapshot;
        snapshot.view = inventory;
        std::copy(std::begin(inventoryState.inventoryRaw), std::end(inventoryState.inventoryRaw),
                  std::begin(snapshot.raw));
        std::copy(std::begin(inventoryState.extraRaw), std::end(inventoryState.extraRaw),
                  std::begin(snapshot.extra));
        std::copy(std::begin(inventoryState.chestRaw), std::end(inventoryState.chestRaw),
                  std::begin(snapshot.chest));
        std::copy(std::begin(inventoryState.horseRaw), std::end(inventoryState.horseRaw),
                  std::begin(snapshot.horse));
        snapshot.containerGeneration = inventoryState.containerGeneration;
        snapshot.stateRevision = inventoryState.itemStateRevision;
        snapshot.journal.revision = inventoryState.itemSlotRevisions;
        return snapshot;
    }

    void GameSession::RecordInventoryPredictionLocked(InvSnapshot& snapshot) {
        for (int a = 0; a < kInvTotal; ++a) {
            if (!SameRaw(snapshot.Raw(a), InvRawLocked(a)))
                snapshot.journal.Record(a, inventoryState.itemSlotRevisions[a]);
        }
    }

    void GameSession::RollbackInventoryLocked(const InvSnapshot& snapshot) {
        if (snapshot.stateRevision != inventoryState.itemStateRevision)
            return;
        bool craftChanged = false;
        for (int a = 0; a < kInvTotal; ++a) {
            if (a >= kInvCraft0 && snapshot.containerGeneration != inventoryState.containerGeneration)
                continue;
            if (!snapshot.journal.Owns(a, inventoryState.itemSlotRevisions[a]))
                continue;
            InvRawLocked(a) = snapshot.Raw(a);
            InvInfoLocked(a) = snapshot.Info(a);
            ++inventoryState.itemSlotRevisions[a];
            craftChanged |= IsCraftAddr(a) || a == kInvOutput;
        }
        if (craftChanged)
            InvRecomputeOutputLocked();
    }

    void GameSession::ForgetInventoryRequestsLocked(bool rollback) {
        if (rollback) {
            for (const auto& [id, snapshot] : inventoryState.snapshots)
                RollbackInventoryLocked(snapshot);
        }
        inventoryState.snapshots.clear();
        inventoryState.inFlight.clear();
        inventoryState.summaries.clear();
        inventoryState.queue.clear();
        inventoryState.legacyDrops.clear();
    }

    bool GameSession::BedrockInvBusy() const {
        std::lock_guard lock(statusMutex);
        return !inventoryState.inFlight.empty() || !inventoryState.queue.empty();
    }

    void GameSession::InvEnqueue(std::function<bool(ItemStackRequest&)> op) {
        {
            std::lock_guard lock(statusMutex);
            // Retain manual clicks in order, not an unlimited queue of stale
            // operations after a stalled or disconnected server.
            if (inventoryState.queue.size() >= 256)
                return;
            inventoryState.queue.push_back(std::move(op));
        }
        InvPump();
    }

    void GameSession::BedrockInvPump() {
        // The outer pump processes synchronous acknowledgements after Send
        // returns. Reentrant or concurrent dispatch must not send recursively.
        if (inventoryState.pumping.test_and_set(std::memory_order_acquire))
            return;
        struct PumpGuard {
            std::atomic_flag& active;
            ~PumpGuard() {
                active.clear(std::memory_order_release);
            }
        } guard{inventoryState.pumping};
        while (!IsEmbeddedPaused()) {
            ItemStackRequestPacket pkt;
            InventoryTransactionPacket legacyPacket;
            std::optional<InvSnapshot> legacyPrediction;
            bool send = false, close = false, legacy = false;
            int32_t requestId = 0;
            {
                std::lock_guard lock(statusMutex);
                if (inventoryState.inFlight.empty() && inventoryState.queue.empty() &&
                    !inventoryState.closeWanted)
                    return;
                const auto now = std::chrono::steady_clock::now();
                if (!inventoryState.inFlight.empty()) {
                    if (now - inventoryState.inFlight.begin()->second < std::chrono::milliseconds(1500))
                        return;
                    // The server may have applied an unacknowledged request.
                    // Revert only still-owned predictions and abandon dependent
                    // clicks instead of replaying them against unknown IDs.
                    Log("inventory", "request {} timed out; discarding dependent inventory actions",
                        inventoryState.inFlight.begin()->first);
                    ForgetInventoryRequestsLocked(true);
                }
                if (inventoryState.queue.empty()) {
                    if (!inventoryState.closeWanted)
                        return;
                    inventoryState.closeWanted = false;
                    close = true;
                } else {
                    auto op = std::move(inventoryState.queue.front());
                    inventoryState.queue.pop_front();
                    ItemStackRequest r;
                    r.requestId = inventoryState.nextStackRequestId;
                    inventoryState.nextStackRequestId -= 2;
                    r.cause = static_cast<ItemStackRequestCause>(-1);
                    InvSnapshot snapshot = CaptureInventoryLocked();
                    inventoryState.legacyDrops.clear();
                    const bool valid = op(r) && !r.actions.empty();
                    RecordInventoryPredictionLocked(snapshot);
                    if (!valid) {
                        RollbackInventoryLocked(snapshot);
                        inventoryState.legacyDrops.clear();
                        continue;
                    }
                    if (inventoryState.legacyInventory) {
                        if (!BuildLegacyInventoryLocked(snapshot, legacyPacket)) {
                            RollbackInventoryLocked(snapshot);
                            inventoryState.legacyDrops.clear();
                            continue;
                        }
                        legacyPrediction = std::move(snapshot);
                        legacy = true;
                    } else {
                        requestId = r.requestId;
                        if (PERLIN_ENV("PERLIN_INV_DEBUG")) {
                            Log("inventory", "send request {} ({} actions)", requestId, r.actions.size());
                        }
                        inventoryState.snapshots.emplace(requestId, std::move(snapshot));
                        inventoryState.inFlight.emplace(requestId, now);
                        pkt.requests.push_back(std::move(r));
                        send = true;
                    }
                }
            }
            if (close) {
                SendCloseNow();
                return;
            }
            if (legacy) {
                if (!Send(legacyPacket)) {
                    std::lock_guard lock(statusMutex);
                    RollbackInventoryLocked(*legacyPrediction);
                    inventoryState.queue.clear();
                }
                continue;
            }
            if (send && !Send(pkt)) {
                std::lock_guard lock(statusMutex);
                if (auto it = inventoryState.snapshots.find(requestId);
                    it != inventoryState.snapshots.end()) {
                    RollbackInventoryLocked(it->second);
                    inventoryState.snapshots.erase(it);
                }
                inventoryState.inFlight.erase(requestId);
                inventoryState.queue.clear();
            }
        }
    }

    bool GameSession::BuildLegacyInventoryLocked(const InvSnapshot& before, InventoryTransactionPacket& pkt) {
        pkt.transaction.transactionType = TransactionTransactionType::Normal;
        const auto place = [&](int a, int& window, int& slot) {
            slot = a;
            if (a < 36) {
                window = 0;
                return true;
            }
            if (a >= kInvArmor0 && a < kInvOffhand) {
                window = 120;
                slot = a - kInvArmor0;
                return true;
            }
            if (a == kInvOffhand) {
                window = 119;
                slot = 0;
                return true;
            }
            if (a == kInvCursor) {
                window = 124;
                slot = 0;
                return true;
            }
            if (a >= kInvCraft0 && a < kInvOutput) {
                window = 124;
                slot = 28 + a - kInvCraft0;
                return true;
            }
            if (a >= kInvWork0 && a < kInvSlots) {
                window = 124;
                slot = 32 + a - kInvWork0;
                return true;
            }
            if (a >= kInvChest0 && a < kInvTotal && inventoryState.chestWindow >= 0) {
                window = inventoryState.chestWindow;
                slot = a - kInvChest0;
                return true;
            }
            if (a >= kInvHorse0 && a < kInvChest0 && inventoryState.horseWindow >= 0) {
                window = inventoryState.horseWindow;
                slot = a - kInvHorse0;
                return true;
            }
            return false;
        };
        const auto oldRaw = [&](int a) -> const ItemV4& {
            if (a < 36)
                return before.raw[a];
            if (a >= kInvChest0)
                return before.chest[a - kInvChest0];
            if (a >= kInvHorse0)
                return before.horse[a - kInvHorse0];
            return before.extra[a - 36];
        };
        const auto same = [](const ItemV4& x, const ItemV4& y) {
            return x.count == y.count && SameStack(x, y);
        };
        for (int a = 0; a < kInvTotal; a++) {
            if (a == kInvOutput)
                continue;
            const ItemV4& was = oldRaw(a);
            ItemV4 now = InvRawLocked(a);
            if (same(was, now))
                continue;
            int window = 0, slot = 0;
            if (!place(a, window, slot))
                return false;
            if (now.hasStackId && now.stackId.value_or(0) <= 0) {
                now.hasStackId = false;
                now.stackId.reset();
            }
            TransactionActionsEntry e;
            e.sourceType = TransactionActionsEntrySourceType::Container;
            e.windowId = static_cast<int8_t>(window);
            e.slot = static_cast<uint32_t>(slot);
            e.oldItem = was;
            if (e.oldItem.hasStackId && e.oldItem.stackId.value_or(0) <= 0) {
                e.oldItem.hasStackId = false;
                e.oldItem.stackId.reset();
            }
            e.newItem = now;
            pkt.transaction.actions.push_back(std::move(e));
        }
        for (ItemV4& dropped : inventoryState.legacyDrops) {
            if (dropped.hasStackId && dropped.stackId.value_or(0) <= 0) {
                dropped.hasStackId = false;
                dropped.stackId.reset();
            }
            TransactionActionsEntry w;
            w.sourceType = TransactionActionsEntrySourceType::WorldInteraction;
            w.flags = 0u;
            w.slot = 0;
            w.oldItem = ItemV4{};
            w.newItem = std::move(dropped);
            pkt.transaction.actions.push_back(std::move(w));
        }
        inventoryState.legacyDrops.clear();
        return !pkt.transaction.actions.empty();
    }

}
