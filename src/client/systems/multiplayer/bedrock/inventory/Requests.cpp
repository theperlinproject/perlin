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
#include <utility>

namespace perlin {
    namespace {
        constexpr size_t kMaxQueuedActions = 256;
        constexpr auto kRequestTimeout = std::chrono::milliseconds(1500);
        constexpr int kCursorDragProtocol = 2225;

        void ClearPredictedStackId(proto::ItemV4& item) {
            if (item.hasStackId && item.stackId.value_or(0) <= 0) {
                item.hasStackId = false;
                item.stackId.reset();
            }
        }
    }

    bedrock::InventoryState::InventoryState(GameSession& owner) : game(owner) {}

    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;

    void bedrock::InventoryState::SetChestSize(int size) {
        size = std::clamp(size, 0, inventory::kMaxContainerSlots);
        const auto capacity = static_cast<size_t>(std::max(size, inventory::kChestCount));
        auto& view = game.Carried().inventory;
        const int oldSize = view.chestSlots;
        for (int c = size; c < oldSize; ++c)
            ++itemSlotRevisions[inventory::kChest0 + c];
        chestRaw.resize(capacity);
        view.chest.resize(capacity);
        if (size < oldSize) {
            std::fill(chestRaw.begin() + size, chestRaw.end(), ItemV4{});
            std::fill(view.chest.begin() + size, view.chest.end(), session::ItemStackInfo{});
        }
        view.chestSlots = size;
    }

    session::ItemStackInfo& bedrock::InventoryState::Info(int a) {
        auto& slots = game.Carried().inventory;

        if (a < inventory::kHotbarCount)
            return slots.hotbar[a];
        if (a < inventory::kInventoryCount)
            return slots.main[a - inventory::kHotbarCount];
        if (a < inventory::kOffhand)
            return slots.armor[a - inventory::kArmor0];
        if (a == inventory::kOffhand)
            return slots.offhand;
        if (a < inventory::kOutput)
            return slots.craft[a - inventory::kCraft0];
        if (a == inventory::kOutput)
            return slots.output;
        if (a >= inventory::kChest0 && a < inventory::kTotal)
            return slots.chest[a - inventory::kChest0];
        if (a >= inventory::kHorse0 && a < inventory::kChest0)
            return slots.horse[a - inventory::kHorse0];
        if (a >= inventory::kWork0)
            return slots.work[a - inventory::kWork0];
        return slots.cursor;
    }

    ItemV4& bedrock::InventoryState::Raw(int a) {
        if (a >= inventory::kChest0 && a < inventory::kTotal)
            return chestRaw[a - inventory::kChest0];
        if (a >= inventory::kHorse0 && a < inventory::kChest0)
            return horseRaw[a - inventory::kHorse0];
        return a < inventory::kInventoryCount ? inventoryRaw[a] : extraRaw[a - inventory::kInventoryCount];
    }

    int bedrock::InventoryState::WearableSwapSlot(int heldAddress, bool creative) {
        const auto& held = Raw(heldAddress);
        const int slot = ArmorSlotOf(Info(heldAddress).name);
        if (slot < 0 || slot >= 4 || held.networkId == 0 || held.count == 0)
            return -1;

        const auto& worn = Raw(inventory::kArmor0 + slot);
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

    const ItemV4& bedrock::InventoryState::InvSnapshot::Raw(int a) const {
        if (a >= inventory::kChest0)
            return chest[a - inventory::kChest0];
        if (a >= inventory::kHorse0)
            return horse[a - inventory::kHorse0];
        return a < inventory::kInventoryCount ? raw[a] : extra[a - inventory::kInventoryCount];
    }

    const session::ItemStackInfo& bedrock::InventoryState::InvSnapshot::Info(int a) const {
        if (a < inventory::kHotbarCount)
            return view.hotbar[a];
        if (a < inventory::kInventoryCount)
            return view.main[a - inventory::kHotbarCount];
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

    bedrock::InventoryState::InvSnapshot bedrock::InventoryState::CaptureInventory() const {
        InvSnapshot snapshot;
        snapshot.view = game.Carried().inventory;
        std::copy(std::begin(inventoryRaw), std::end(inventoryRaw), std::begin(snapshot.raw));
        std::copy(std::begin(extraRaw), std::end(extraRaw), std::begin(snapshot.extra));
        snapshot.chest = chestRaw;
        std::copy(std::begin(horseRaw), std::end(horseRaw), std::begin(snapshot.horse));
        snapshot.containerGeneration = containerGeneration;
        snapshot.stateRevision = itemStateRevision;
        snapshot.journal.revision = itemSlotRevisions;
        return snapshot;
    }

    void bedrock::InventoryState::RecordInventoryPrediction(InvSnapshot& snapshot) {
        for (int a = 0; a < inventory::kChest0 + static_cast<int>(snapshot.chest.size()); ++a) {
            if (!SameRaw(snapshot.Raw(a), Raw(a)))
                snapshot.journal.Record(a, itemSlotRevisions[a]);
        }
    }

    bool bedrock::InventoryState::OfClosedWindow(const InvSnapshot& snapshot, int address) const {
        return address >= inventory::kCraft0 && address != inventory::kCursor &&
               snapshot.containerGeneration != containerGeneration;
    }

    void bedrock::InventoryState::RollbackInventory(const InvSnapshot& snapshot) {
        if (snapshot.stateRevision != itemStateRevision)
            return;
        bool craftChanged = false;
        const auto sharedSlots = std::min(chestRaw.size(), snapshot.chest.size());
        for (int a = 0; a < inventory::kChest0 + static_cast<int>(sharedSlots); ++a) {
            if (OfClosedWindow(snapshot, a))
                continue;
            if (!snapshot.journal.Owns(a, itemSlotRevisions[a]))
                continue;
            Raw(a) = snapshot.Raw(a);
            Info(a) = snapshot.Info(a);
            ++itemSlotRevisions[a];
            craftChanged |= FeedsOutput(a) || a == inventory::kOutput;
        }
        if (craftChanged)
            RecomputeOutput();
    }

    void bedrock::InventoryState::RollbackRequests(int32_t refused) {
        const auto first = snapshots.find(refused);
        if (first == snapshots.end())
            return;
        InvSnapshot& before = first->second;
        std::vector<int32_t> undone{refused};
        // IDs descend, so later requests come first. One that shares no slot stands on its own.
        for (auto it = std::make_reverse_iterator(first); it != snapshots.rend(); ++it) {
            const InvSnapshot& later = it->second;
            if (later.containerGeneration != before.containerGeneration ||
                (later.journal.changed & before.journal.changed).none())
                continue;
            const int end =
                inventory::kChest0 + static_cast<int>(std::min(before.chest.size(), later.chest.size()));
            for (int a = 0; a < end; ++a) {
                if (!later.journal.changed.test(a))
                    continue;
                if (!before.journal.changed.test(a)) {
                    before.Raw(a) = later.Raw(a);
                    before.Info(a) = later.Info(a);
                    before.journal.changed.set(a);
                }
                before.journal.revision[a] = later.journal.revision[a];
            }
            undone.push_back(it->first);
        }
        RollbackInventory(before);
        for (const int32_t id : undone) {
            inFlight.erase(id);
            summaries.erase(id);
            snapshots.erase(id);
        }
    }

    void bedrock::InventoryState::ConfirmForLater(int32_t accepted, int address, int count,
                                                  std::optional<int32_t> stackId) {
        const auto found = snapshots.find(accepted);
        if (found == snapshots.end())
            return;
        const uint64_t revision = found->second.journal.revision[address];
        for (auto later = snapshots.begin(); later != found; ++later) {
            InvSnapshot& next = later->second;
            if (address >= inventory::kChest0 + static_cast<int>(next.chest.size()) ||
                next.journal.Before(address) != revision)
                continue;
            ItemV4& raw = next.Raw(address);
            session::ItemStackInfo& info = next.Info(address);
            if (count == 0) {
                raw = {};
                info = {};
            } else if (raw.networkId != 0) {
                raw.count = static_cast<uint16_t>(count);
                info.count = count;
                if (stackId.value_or(0) != 0) {
                    raw.stackId = stackId;
                    raw.hasStackId = true;
                }
            }
        }
    }

    int bedrock::InventoryState::AnsweredSlot(const InvSnapshot* before, int address) {
        if (!before || address < inventory::kChest0)
            return address;
        for (int a = address; a < inventory::kTotal; a += inventory::kStackRequestSlots)
            if (before->journal.changed.test(a))
                return a;
        return address;
    }

    void bedrock::InventoryState::DropUnlistedPredictions(int32_t accepted,
                                                          const std::bitset<inventory::kTotal>& listed) {
        const auto found = snapshots.find(accepted);
        if (found == snapshots.end() || found->second.stateRevision != itemStateRevision)
            return;
        const InvSnapshot& before = found->second;
        const int end = inventory::kChest0 + static_cast<int>(std::min(chestRaw.size(), before.chest.size()));
        for (int a = 0; a < end; ++a) {
            if (!before.journal.changed.test(a) || listed.test(a) || a == inventory::kOutput ||
                OfClosedWindow(before, a))
                continue;
            // Later requests were predicted on top of this one.
            for (auto later = snapshots.begin(); later != found; ++later) {
                InvSnapshot& next = later->second;
                if (a < inventory::kChest0 + static_cast<int>(next.chest.size()) &&
                    next.journal.Before(a) == before.journal.revision[a]) {
                    next.Raw(a) = before.Raw(a);
                    next.Info(a) = before.Info(a);
                }
            }
            if (before.journal.Owns(a, itemSlotRevisions[a])) {
                Raw(a) = before.Raw(a);
                Info(a) = before.Info(a);
                ++itemSlotRevisions[a];
            }
        }
    }

    void bedrock::InventoryState::ForgetInventoryRequests(bool rollback) {
        while (rollback && !snapshots.empty())
            RollbackRequests(snapshots.rbegin()->first);
        snapshots.clear();
        inFlight.clear();
        summaries.clear();
        queue.clear();
        legacyDrops.clear();
    }

    bool bedrock::InventoryState::Busy() const {
        return !inFlight.empty() || !queue.empty();
    }

    // The game only sends requests from a screen, where the player stands still. Servers kick who walks.
    bool bedrock::InventoryState::NeedsStandstill() const {
        return !legacyInventory && !queue.empty();
    }

    void bedrock::InventoryState::Enqueue(Action action) {
        // Bound the backlog when a server stops acknowledging clicks.
        if (queue.size() >= kMaxQueuedActions)
            return;
        queue.push_back({std::move(action), false, false, containerGeneration});
        game.PumpInventory();
    }

    void bedrock::InventoryState::EnqueueDrag(std::vector<Action> transfers) {
        if (queue.size() + transfers.size() > kMaxQueuedActions)
            return;
        bool first = true;
        for (Action& transfer : transfers) {
            queue.push_back({std::move(transfer), !first, first, containerGeneration});
            first = false;
        }
        game.PumpInventory();
    }

    void bedrock::InventoryState::Pump() {
        // The outer pump processes synchronous acknowledgements after game.Send
        // returns. Reentrant dispatch must not send recursively.
        if (std::exchange(pumping, true))
            return;
        struct PumpGuard {
            bool& active;
            ~PumpGuard() {
                active = false;
            }
        } guard{pumping};
        while (!game.World().IsEmbeddedPaused() && (Busy() || closeWanted)) {
            // Pausing stops dispatch, but pending requests age in real time.
            const auto now = std::chrono::steady_clock::now();
            if (!inFlight.empty() && now - inFlight.rbegin()->second >= kRequestTimeout) {
                // The server may have applied an unacknowledged request.
                // Revert only still-owned predictions and abandon dependent
                // clicks instead of replaying them against unknown IDs.
                Log("inventory", "request {} timed out; discarding dependent inventory actions",
                    inFlight.rbegin()->first);
                ForgetInventoryRequests(true);
            }
            if (!legacyInventory && !queue.empty() && game.Movement().walking)
                return;
            if (queue.empty()) {
                if (std::exchange(closeWanted, false))
                    SendCloseNow();
                return;
            }
            SendQueuedRequests(now);
        }
    }

    // Only a queued click needs the large rollback snapshots on the stack.
    void bedrock::InventoryState::SendQueuedRequests(std::chrono::steady_clock::time_point now) {
        ItemStackRequestPacket pkt;
        InventoryTransactionPacket legacyPacket;
        std::optional<InvSnapshot> legacyPrediction;
        const bool drag = queue.front().drag && game.Connection().Protocol() >= kCursorDragProtocol;
        do {
            const Action run = std::move(queue.front().run);
            queue.pop_front();
            ItemStackRequest r;
            r.requestId = nextStackRequestId;
            // Client stack requests use descending negative odd IDs.
            nextStackRequestId -= 2;
            r.cause = static_cast<ItemStackRequestCause>(-1);
            InvSnapshot snapshot = CaptureInventory();
            legacyDrops.clear();
            const bool valid = run(r) && !r.actions.empty();
            RecordInventoryPrediction(snapshot);
            if (!valid || (legacyInventory && !BuildLegacyInventory(snapshot, legacyPacket))) {
                RollbackInventory(snapshot);
                legacyDrops.clear();
                continue;
            }
            if (legacyInventory) {
                legacyPrediction = std::move(snapshot);
                break;
            }
            if (PERLIN_ENV("PERLIN_INV_DEBUG"))
                Log("inventory", "send request {} ({} actions)", r.requestId, r.actions.size());
            snapshots.emplace(r.requestId, std::move(snapshot));
            inFlight.emplace(r.requestId, now);
            pkt.requests.push_back(std::move(r));
        } while (!queue.empty() && queue.front().joins);
        if (legacyPrediction) {
            if (!game.Send(legacyPacket)) {
                RollbackInventory(*legacyPrediction);
                queue.clear();
            }
            return;
        }
        if (pkt.requests.empty())
            return;
        using DragState = ServerboundCursorItemDragPacketState;
        if (drag)
            game.Send(ServerboundCursorItemDragPacket{.state = DragState::Start});
        const bool sent = game.Send(pkt);
        if (drag)
            game.Send(ServerboundCursorItemDragPacket{.state = DragState::Stop});
        if (!sent) {
            RollbackRequests(pkt.requests.front().requestId);
            queue.clear();
        }
    }

    bool bedrock::InventoryState::BuildLegacyInventory(const InvSnapshot& before,
                                                       InventoryTransactionPacket& pkt) {
        pkt.transaction.transactionType = TransactionTransactionType::Normal;
        const auto place = [&](int a, int& window, int& slot) {
            slot = a;
            if (a < inventory::kInventoryCount) {
                window = static_cast<int>(WindowID::Inventory);
                return true;
            }
            if (a >= inventory::kArmor0 && a < inventory::kOffhand) {
                window = static_cast<int>(WindowID::Armor);
                slot = a - inventory::kArmor0;
                return true;
            }
            if (a == inventory::kOffhand) {
                window = static_cast<int>(WindowID::Offhand);
                slot = 0;
                return true;
            }
            if (a == inventory::kCursor) {
                window = static_cast<int>(WindowID::Ui);
                slot = 0;
                return true;
            }
            if (a >= inventory::kCraft0 && a < inventory::kOutput) {
                window = static_cast<int>(WindowID::Ui);
                slot = inventory::kPersonalGridSlot + a - inventory::kCraft0;
                return true;
            }
            if (a >= inventory::kWork0 && a < inventory::kPlayerSlots) {
                window = static_cast<int>(WindowID::Ui);
                slot = inventory::kWorkbenchGridSlot + a - inventory::kWork0;
                return true;
            }
            if (game.Carried().inventory.smithingOpen && a >= inventory::kChest0 &&
                a < inventory::kChest0 + inventory::kSmithingSlots) {
                window = static_cast<int>(WindowID::Ui);
                slot = inventory::kSmithingUiSlots[a - inventory::kChest0];
                return true;
            }
            if (game.Carried().inventory.beaconOpen && a == inventory::kChest0) {
                window = static_cast<int>(WindowID::Ui);
                slot = inventory::kBeaconUiSlot;
                return true;
            }
            if (a >= inventory::kChest0 && a < inventory::kTotal && chestWindow >= 0) {
                window = chestWindow;
                slot = a - inventory::kChest0;
                return true;
            }
            if (a >= inventory::kHorse0 && a < inventory::kChest0 && horseWindow >= 0) {
                window = horseWindow;
                slot = a - inventory::kHorse0;
                return true;
            }
            return false;
        };
        const auto same = [](const ItemV4& x, const ItemV4& y) {
            return x.count == y.count && SameStack(x, y);
        };
        for (int a = 0; a < inventory::kChest0 + static_cast<int>(before.chest.size()); ++a) {
            if (a == inventory::kOutput)
                continue;
            const ItemV4& was = before.Raw(a);
            ItemV4 now = Raw(a);
            if (same(was, now))
                continue;
            int window = 0, slot = 0;
            if (!place(a, window, slot))
                return false;
            ClearPredictedStackId(now);
            TransactionActionsEntry e;
            e.sourceType = TransactionActionsEntrySourceType::Container;
            e.windowId = static_cast<int8_t>(window);
            e.slot = static_cast<uint32_t>(slot);
            e.oldItem = was;
            ClearPredictedStackId(e.oldItem);
            e.newItem = now;
            pkt.transaction.actions.push_back(std::move(e));
        }
        for (ItemV4& dropped : legacyDrops) {
            ClearPredictedStackId(dropped);
            TransactionActionsEntry w;
            w.sourceType = TransactionActionsEntrySourceType::WorldInteraction;
            w.flags = 0u;
            w.slot = 0;
            w.oldItem = ItemV4{};
            w.newItem = std::move(dropped);
            pkt.transaction.actions.push_back(std::move(w));
        }
        legacyDrops.clear();
        return !pkt.transaction.actions.empty();
    }

}
