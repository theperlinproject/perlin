#include <utility>
#include "client/systems/multiplayer/bedrock/Emote.hpp"
#include "client/systems/multiplayer/GameSession.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <iterator>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <vector>
#include <string_view>
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "util/Log.hpp"
#include "util/Env.hpp"

namespace perlin {
    bedrock::Interactions::Interactions(GameSession& owner) : game(owner) {}

    using namespace proto;

    namespace {
        Vec3F V(const float p[3]) {
            return {p[0], p[1], p[2]};
        }

        int32_t NextLegacyItemUseId() {
            // The matched client's legacy IDs share a process-wide counter;
            // the first allocation is -4, separate from odd stack requests.
            static std::atomic<int32_t> counter{0};
            int32_t previous = counter.load(std::memory_order_relaxed);
            for (;;) {
                const int32_t base = std::min(previous, int32_t{-2});
                const int32_t next = std::bit_cast<int32_t>(static_cast<uint32_t>(base) - 2u);
                if (counter.compare_exchange_weak(previous, next, std::memory_order_relaxed))
                    return next;
            }
        }
    }

    void bedrock::Interactions::SendEmote(emotes::Id id) {
        const uint64_t runtimeId = game.motionState.runtimeId;
        if (const auto* clip = emotes::Find(id); runtimeId && clip)
            game.Send(EmotePacketFor(runtimeId, *clip));
    }

    bool bedrock::Interactions::SendSwingArm(const char* source) {
        const auto now = std::chrono::steady_clock::now();
        auto& motion = game.motionState;
        if (now - motion.lastSwingAt < std::chrono::milliseconds(150))
            return false;
        motion.lastSwingAt = now;

        AnimatePacket packet;
        packet.actionId = AnimatePacketActionId::SwingArm;
        packet.runtimeEntityId = motion.runtimeId;
        packet.hasSwingSource = true;
        packet.swingSource = source;
        const std::string_view kind(source);
        packet.hand = (kind == "attack" || kind == "mine") ? (game.attackOffhand ? 1 : 0)
                      : kind == "dropitem"                 ? 0
                                                           : (game.useOffhand ? 1 : 0);
        return game.Send(packet);
    }

    bool bedrock::Interactions::SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                                   const float eye[3], int use, const int dest[3],
                                                   bool repeat) {
        auto& level = game.netLevel;
        auto& items = game.inventoryState;
        auto& motion = game.motionState;
        auto& changes = game.blockChanges;

        if (face < 0 || face > 5)
            return false;
        const bool brushing = use == static_cast<int>(blockuse::Use::Brush);
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUse;
        TransactionUseItem u;
        int selected = 0, heldAddress = 0;
        uint64_t heldRevision = 0, stateRevision = 0;
        const auto generation = level.IngestGeneration();
        bool offhand = false, onCooldown = false;
        {
            std::lock_guard lock(game.statusMutex);
            selected = std::clamp(game.inventory.selected, 0, 8);
            offhand = game.useOffhand;
            heldAddress = offhand ? inventory::kOffhand : selected;
            u.heldItem = items.RawLocked(heldAddress);
            heldRevision = items.itemSlotRevisions[heldAddress];
            stateRevision = items.itemStateRevision;
            onCooldown = items.ItemOnCooldownLocked(u.heldItem);
        }
        if (brushing && (u.heldItem.count == 0 || onCooldown))
            return false;
        if (use == 2 && (u.heldItem.count == 0 || u.heldItem.blockRuntimeId == 0))
            return false;
        if (use == 2) {
            static constexpr int offsets[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                  {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const bool same = dest[0] == bx && dest[1] == by && dest[2] == bz;
            if (!same && (int64_t(dest[0]) != int64_t(bx) + offsets[face][0] ||
                          int64_t(dest[1]) != int64_t(by) + offsets[face][1] ||
                          int64_t(dest[2]) != int64_t(bz) + offsets[face][2]))
                return false;
            bool loaded = false;
            const auto id = level.GetBlock(dest[0], dest[1], dest[2], loaded);
            if (!blockuse::IsReplaceableCell(loaded, id, BlockPalette::Instance().Name(id)))
                return false;
        }
        u.actionType = TransactionUseItemActionType::ClickBlock;
        u.triggerType = repeat ? TransactionUseItemTriggerType::SimulationTick
                               : TransactionUseItemTriggerType::PlayerInput;
        u.blockPosition = {bx, by, bz};
        u.face = static_cast<uint8_t>(face);
        u.hotbarSlot = offhand ? 0 : selected;
        u.hand = offhand ? TransactionUseItemHand::OffHand : TransactionUseItemHand::MainHand;
        u.playerPos = motion.haveLastAuthPos
                          ? Vec3F{motion.lastAuthPos[0], motion.lastAuthPos[1] + kPlayerEyeHeight,
                                  motion.lastAuthPos[2]}
                          : V(eye);
        u.clickPos = V(click);
        {
            bool loaded = false;
            const uint16_t clicked = level.GetBlock(bx, by, bz, loaded);
            if ((use == 2 || brushing) && !loaded)
                return false;
            u.blockRuntimeId =
                loaded ? static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(clicked)) : 0;
        }
        static std::atomic<unsigned> useLogCount{0};
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG") || useLogCount.load(std::memory_order_relaxed) < 24) {
            useLogCount.fetch_add(1, std::memory_order_relaxed);
            Log("place",
                "use item on ({},{},{}) face {} clicked id {} held {} x{} block {} use {} dest ({},{},{}) trigger={} afterAuthTick={}",
                bx, by, bz, face, u.blockRuntimeId, u.heldItem.networkId, static_cast<int>(u.heldItem.count),
                u.heldItem.blockRuntimeId,
                (brushing   ? "brush"
                 : use == 2 ? "place"
                 : use == 1 ? "interact"
                            : "nothing"),
                dest[0], dest[1], dest[2], repeat ? "held-repeat" : "press", game.motionState.LastAuthTick());
        }
        // A block's own interaction runs before ItemStack::useOn. Cooldown
        // prevents using the held block, but does not prevent opening a chest.
        const bool predictSuccess = use != 0 && !(use == 2 && onCooldown);
        if (predictSuccess && !changes.itemUseOnActive.exchange(true)) {
            PlayerActionPacket start;
            start.runtimeEntityId = motion.runtimeId;
            start.action = proto::Action::StartItemUseOn;
            start.position = {bx, by, bz};
            start.resultPosition = {dest[0], dest[1], dest[2]};
            start.face = face;
            if (!game.Send(start)) {
                changes.itemUseOnActive = false;
                return false;
            }
            std::copy(dest, dest + 3, changes.itemUseDest);
        }
        u.clientPrediction = predictSuccess ? TransactionUseItemClientPrediction::Success
                                            : TransactionUseItemClientPrediction::Failure;
        p.transaction.transactionData = u;
        if (use == 2 && !onCooldown) {
            std::lock_guard lock(changes.placeMutex);
            changes.pendingPlace = {dest[0], dest[1],
                                    dest[2], std::chrono::steady_clock::now(),
                                    true,    static_cast<int32_t>(u.heldItem.blockRuntimeId),
                                    false,   generation};
        }
        if (!game.Send(p)) {
            if (brushing)
                EndItemUseOn();
            if (use == 2 && !onCooldown) {
                std::lock_guard lock(changes.placeMutex);
                changes.pendingPlace.active = false;
                changes.pendingPlace.answered = true;
            }
            return false;
        }
        if (use == 2 && onCooldown)
            return false;
        if (brushing)
            game.QueueInputFlag(InputFlag::StartUsingItem);
        if (use != 0) {
            changes.itemUseDest[0] = dest[0];
            changes.itemUseDest[1] = dest[1];
            changes.itemUseDest[2] = dest[2];
        }
        if (use == 2) {
            const int mode =
                game.GameType() == 5 ? game.worldState.Settings().worldGameMode : game.GameType();
            const bool creative = mode == 1 || mode == 6;
            if (!creative) {
                std::lock_guard lock(game.statusMutex);
                const int held = heldAddress;
                if (stateRevision == items.itemStateRevision &&
                    heldRevision == items.itemSlotRevisions[held] && generation == level.IngestGeneration() &&
                    items.InfoLocked(held).count > 0) {
                    ++items.itemSlotRevisions[held];
                    items.InfoLocked(held).count--;
                    if (items.RawLocked(held).count > 0)
                        items.RawLocked(held).count = static_cast<uint16_t>(items.RawLocked(held).count - 1);
                    if (items.InfoLocked(held).count <= 0) {
                        items.InfoLocked(held) = session::ItemStackInfo{};
                        items.RawLocked(held) = ItemV4{};
                    }
                }
            }
        }
        return true;
    }

    bool bedrock::Interactions::SendUseItemInAir(const float eye[3], bool held) {
        auto& items = game.inventoryState;

        if (game.OpenHeldBook())
            return true;
        const net::context::ScopedSettings codecScope(game.PacketCodecSettings());
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUse;
        TransactionUseItem u;
        const int32_t legacyId = NextLegacyItemUseId();
        const uint64_t worldAtUse = game.worldState.Serial();
        const int mode = game.GameType();
        const bool creative = mode == 1 || (mode == 5 && game.worldState.Settings().worldGameMode == 1);
        int selected = 0;
        bool offhand = false, immediate = false, onCooldown = false;
        int armorSlot = -1;
        uint64_t epoch = 0, cooldownRevision = 0;
        struct SlotChange {
            int address;
            uint64_t revision;
            ItemV4 after;
            std::vector<uint8_t> beforeBytes;
        };
        std::vector<SlotChange> changes;
        std::optional<itemcooldown::Definition> cooldown;
        std::string cooldownKey;
        {
            std::lock_guard lock(game.statusMutex);
            selected = std::clamp(game.inventory.selected, 0, 8);
            offhand = game.useOffhand;
            const int address = offhand ? inventory::kOffhand : selected;
            u.heldItem = items.RawLocked(address);
            onCooldown = items.ItemOnCooldownLocked(u.heldItem, itemcooldown::Type::Use);
            const auto name = items.itemNames.find(u.heldItem.networkId);
            immediate = !onCooldown && u.heldItem.count > 0 && u.heldItem.networkId != 0 &&
                        name != items.itemNames.end() &&
                        (name->second == "minecraft:ender_pearl" || name->second == "minecraft:wind_charge");

            const auto recordChange = [&](int addr, WindowID window, ContainerSlotType container, int slot,
                                          ItemV4 after, bool tagLegacy) {
                const auto& before = game.inventoryState.RawLocked(addr);
                std::vector<uint8_t> beforeBytes;
                if (!net::EncodeChecked(before, beforeBytes))
                    return false;
                if (after.count != 0 && tagLegacy) {
                    after.hasStackId = true;
                    after.stackId = legacyId;
                    p.transaction.legacy.legacyRequestId = legacyId;
                    if (!p.transaction.legacy.legacyTransactions)
                        p.transaction.legacy.legacyTransactions.emplace();
                    TransactionLegacyLegacyTransactionsEntry changed;
                    changed.containerId = static_cast<uint8_t>(container);
                    changed.changedSlots.push_back({static_cast<uint8_t>(slot)});
                    p.transaction.legacy.legacyTransactions->push_back(std::move(changed));
                }
                TransactionActionsEntry action;
                action.sourceType = TransactionActionsEntrySourceType::Container;
                action.windowId = static_cast<int8_t>(window);
                action.slot = static_cast<uint32_t>(slot);
                action.oldItem = before;
                action.newItem = after;
                p.transaction.actions.push_back(std::move(action));
                changes.push_back({addr, game.inventoryState.itemSlotRevisions[addr], std::move(after),
                                   std::move(beforeBytes)});
                return true;
            };
            const auto recordHandChange = [&](ItemV4 after, bool tagLegacy) {
                return recordChange(address, offhand ? WindowID::Offhand : WindowID::Inventory,
                                    offhand ? ContainerSlotType::Offhand : ContainerSlotType::Inventory,
                                    offhand ? 0 : selected, std::move(after), tagLegacy);
            };
            epoch = items.itemStateRevision;
            if (immediate) {
                auto after = u.heldItem;
                if (!game.playerState.Instabuild()) {
                    --after.count;
                    if (after.count == 0)
                        after = {};
                    if (!recordHandChange(after, true))
                        return false;
                }
                // Native use starts cooldown after consumption and only if the
                // post-use item remains nonempty. Instabuild retains that item.
                if (after.networkId != 0 && after.count > 0) {
                    if (const auto def = items.itemCooldownDefinitions.find(name->second);
                        def != items.itemCooldownDefinitions.end() &&
                        def->second.type == itemcooldown::Type::Use) {
                        cooldown = def->second;
                        cooldownKey = itemcooldown::CategoryKey(cooldown->category);
                        if (const auto revision = items.itemCooldownRevisions.find(cooldownKey);
                            revision != items.itemCooldownRevisions.end())
                            cooldownRevision = revision->second;
                    }
                }
            } else if (!onCooldown && (armorSlot = items.WearableSwapSlotLocked(address, creative)) >= 0) {
                const int armorAddress = inventory::kArmor0 + armorSlot;
                // The native wearable use writes the armor slot first, then
                // returns the previous equipment to the selected hand.
                const bool tagLegacy = !items.legacyInventory;
                ItemV4 equipped = u.heldItem;
                equipped.count = 1;
                ItemV4 remainder = items.RawLocked(armorAddress);
                if (u.heldItem.count > 1) {
                    remainder = u.heldItem;
                    --remainder.count;
                }
                if (!recordChange(armorAddress, WindowID::Armor, ContainerSlotType::Armor, armorSlot,
                                  equipped, tagLegacy) ||
                    !recordHandChange(std::move(remainder), tagLegacy))
                    return false;
            }
        }
        u.actionType = TransactionUseItemActionType::ClickAir;
        u.triggerType = TransactionUseItemTriggerType::Unknown;
        u.clientPrediction = TransactionUseItemClientPrediction::Failure;
        // The matched client's baseUseItem still sends a failed air-use attempt
        // with cooldown state Off; cooldown gates the local item-use action.
        u.blockPosition = {0, 0, 0};
        u.face = 255;
        u.hotbarSlot = offhand ? 0 : selected;
        u.hand = offhand ? TransactionUseItemHand::OffHand : TransactionUseItemHand::MainHand;
        u.playerPos = game.HeadPos(eye);
        u.clickPos = {0, 0, 0};
        u.blockRuntimeId = 0;
        if (game.ServerProtocol() == 2193) {
            // The matched client transaction serializer leaves descriptor
            // includeNetIds false. The local predicted stack keeps its even
            // legacy ID for subsequent ItemStackRequests; only these outgoing
            // descriptor copies omit it. Other profiles are not inferred from
            // this version's reflected serializer.
            const auto omitNetId = [](ItemV4& item) {
                item.hasStackId = false;
                item.stackId.reset();
            };
            omitNetId(u.heldItem);
            for (auto& action : p.transaction.actions) {
                omitNetId(action.oldItem);
                omitNetId(action.newItem);
            }
        }
        p.transaction.transactionData = u;
        if (!game.Send(p))
            return false;
        if (immediate || !changes.empty()) {
            std::lock_guard lock(game.statusMutex);
            if (epoch == items.itemStateRevision && worldAtUse == game.worldState.Serial()) {
                const bool unchanged = std::ranges::all_of(changes, [&](const SlotChange& change) {
                    std::vector<uint8_t> bytes;
                    return change.revision == game.inventoryState.itemSlotRevisions[change.address] &&
                           net::EncodeChecked(game.inventoryState.RawLocked(change.address), bytes) &&
                           bytes == change.beforeBytes;
                });
                if (unchanged) {
                    for (auto& change : changes) {
                        items.InfoLocked(change.address) = items.ConvertItemStack(change.after);
                        items.RawLocked(change.address) = std::move(change.after);
                        ++items.itemSlotRevisions[change.address];
                    }
                }
                const auto revision = items.itemCooldownRevisions.find(cooldownKey);
                const uint64_t currentRevision =
                    revision == items.itemCooldownRevisions.end() ? 0 : revision->second;
                if (cooldown && cooldownRevision == currentRevision) {
                    items.itemCooldowns.Start(cooldown->category, cooldown->durationTicks);
                    ++items.itemCooldownRevisions[cooldownKey];
                }
            }
        }
        if (held && !onCooldown && !immediate && armorSlot < 0)
            game.QueueInputFlag(InputFlag::StartUsingItem);
        return true;
    }

    bool bedrock::Interactions::SendSpearAttack(const float eye[3], const float aimDirection[3]) {
        const net::context::ScopedSettings codecScope(game.PacketCodecSettings());
        InventoryTransactionPacket packet;
        packet.transaction.transactionType = TransactionTransactionType::ItemUse;

        TransactionUseItem jab;
        const auto& motion = game.motionState;
        const Vec3F playerPos = motion.haveLastAuthPos ? Vec3F{motion.lastAuthPos[0], motion.lastAuthPos[1],
                                                               motion.lastAuthPos[2]}
                                                       : Vec3F{eye[0], eye[1] - kPlayerEyeHeight, eye[2]};
        const float lengthSquared = aimDirection[0] * aimDirection[0] + aimDirection[1] * aimDirection[1] +
                                    aimDirection[2] * aimDirection[2];
        if (!std::isfinite(lengthSquared) || lengthSquared < 1.0e-6f)
            return false;
        const float inverseLength = 1.0f / std::sqrt(lengthSquared);
        const Vec3F clickPos{playerPos.x + aimDirection[0] * inverseLength,
                             playerPos.y + aimDirection[1] * inverseLength,
                             playerPos.z + aimDirection[2] * inverseLength};
        {
            std::lock_guard lock(game.statusMutex);
            const int selected = std::clamp(game.inventory.selected, 0, 8);
            const bool offhand = game.attackOffhand;
            jab.heldItem = offhand ? game.inventoryState.RawLocked(inventory::kOffhand)
                                   : game.inventoryState.inventoryRaw[selected];
            jab.hotbarSlot = offhand ? 0 : selected;
            jab.hand = offhand ? TransactionUseItemHand::OffHand : TransactionUseItemHand::MainHand;
            jab.clientCooldownState =
                game.inventoryState.ItemOnCooldownLocked(jab.heldItem, itemcooldown::Type::Attack)
                    ? TransactionUseItemClientCooldownState::On
                    : TransactionUseItemClientCooldownState::Off;
        }
        jab.actionType = TransactionUseItemActionType::Attack;
        jab.triggerType = TransactionUseItemTriggerType::Unknown;
        jab.blockPosition = {0, 0, 0};
        jab.face = 0;
        jab.playerPos = playerPos;
        jab.clickPos = clickPos;
        jab.blockRuntimeId = 0;
        jab.clientPrediction = TransactionUseItemClientPrediction::Failure;
        if (game.ServerProtocol() == 2193) {
            jab.heldItem.hasStackId = false;
            jab.heldItem.stackId.reset();
        }
        packet.transaction.transactionData = std::move(jab);
        return game.Send(packet);
    }
    bool bedrock::Interactions::SendReleaseItem(const float eye[3]) {
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemRelease;
        TransactionTransactionDataCase2 r;
        {
            std::lock_guard lock(game.statusMutex);
            const int selected = std::clamp(game.inventory.selected, 0, 8);
            r.hotbarSlot = game.useOffhand ? 0 : selected;
            r.heldItem = game.useOffhand ? game.inventoryState.RawLocked(inventory::kOffhand)
                                         : game.inventoryState.inventoryRaw[selected];
            r.hand = game.useOffhand ? 1 : 0;
        }
        // Match the held-item descriptor policy used by ClickAir in this profile.
        if (game.ServerProtocol() == 2193) {
            r.heldItem.hasStackId = false;
            r.heldItem.stackId.reset();
        }
        r.actionType = TransactionTransactionDataCase2ActionType::Release;
        r.headPos = game.HeadPos(eye);
        p.transaction.transactionData = r;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendAttackEntity(uint64_t targetRuntimeId, const float eye[3],
                                                 const float click[3]) {
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUseOnEntity;
        TransactionTransactionDataCase1 a;
        entity::Entity target;
        if (!game.entities.Find(targetRuntimeId, target))
            return false;
        const auto& motion = game.motionState;
        const Vec3F playerPos = motion.haveLastAuthPos ? Vec3F{motion.lastAuthPos[0], motion.lastAuthPos[1],
                                                               motion.lastAuthPos[2]}
                                                       : Vec3F{eye[0], eye[1] - kPlayerEyeHeight, eye[2]};
        {
            std::lock_guard lock(game.statusMutex);
            a.hotbarSlot = std::clamp(game.inventory.selected, 0, 8);
            a.heldItem = game.attackOffhand ? game.inventoryState.RawLocked(inventory::kOffhand)
                                            : game.inventoryState.inventoryRaw[a.hotbarSlot];
            if (game.attackOffhand)
                a.hotbarSlot = 0;
        }
        a.hand = game.attackOffhand ? 1 : 0;
        a.entityRuntimeId = targetRuntimeId;
        a.actionType = TransactionTransactionDataCase1ActionType::Attack;
        a.playerPos = playerPos;
        a.clickPos = {click[0] - static_cast<float>(target.pos.x),
                      click[1] - static_cast<float>(target.pos.y),
                      click[2] - static_cast<float>(target.pos.z)};
        p.transaction.transactionData = a;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendInteractEntity(uint64_t targetRuntimeId, const float eye[3],
                                                   const float click[3]) {
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUseOnEntity;
        TransactionTransactionDataCase1 a;
        {
            std::lock_guard lock(game.statusMutex);
            a.hotbarSlot = std::clamp(game.inventory.selected, 0, 8);
            a.heldItem = game.useOffhand ? game.inventoryState.RawLocked(inventory::kOffhand)
                                         : game.inventoryState.inventoryRaw[a.hotbarSlot];
            if (game.useOffhand)
                a.hotbarSlot = 0;
        }
        a.hand = game.useOffhand ? 1 : 0;
        a.entityRuntimeId = targetRuntimeId;
        a.actionType = TransactionTransactionDataCase1ActionType::Interact;
        a.playerPos = V(eye);
        a.clickPos = V(click);
        p.transaction.transactionData = a;
        Log("interact", "entity {}", targetRuntimeId);
        return game.Send(p);
    }

    bool bedrock::Interactions::SendLeaveVehicle() {
        const int64_t uid = game.motionState.ridingUid.load();
        if (uid == 0)
            return false;
        entity::Entity vehicle;
        if (!game.entities.FindUnique(uid, vehicle))
            return false;
        InteractPacket p;
        p.actionId = InteractPacketActionId::LeaveVehicle;
        p.targetEntityId = vehicle.runtimeId;
        p.hasPosition = false;
        Log("interact", "leave vehicle {}", vehicle.runtimeId);
        return game.Send(p);
    }

    bool bedrock::Interactions::SendPickBlock(int bx, int by, int bz) {
        BlockPickRequestPacket p;
        p.x = bx;
        p.y = by;
        p.z = bz;
        p.addUserData = false;
        {
            std::lock_guard lock(game.statusMutex);
            p.selectedSlot = static_cast<uint8_t>(std::clamp(game.inventory.selected, 0, 8));
        }
        return game.Send(p);
    }

    bool bedrock::Interactions::SendCreditsFinished() {
        ShowCreditsPacket p;
        p.runtimeEntityId = game.motionState.runtimeId;
        p.status = 1;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendPickEntity(uint64_t runtimeId) {
        EntityPickRequestPacket p;
        p.runtimeEntityId = runtimeId;
        p.withData = false;
        {
            std::lock_guard lock(game.statusMutex);
            p.selectedSlot = static_cast<uint8_t>(std::clamp(game.inventory.selected, 0, 8));
        }
        return game.Send(p);
    }

    bool bedrock::Interactions::DropSelected(int count) {
        int slot;
        {
            std::lock_guard lock(game.statusMutex);
            slot = std::clamp(game.inventory.selected, 0, 8);
        }
        return game.inventoryState.SendDropRequest(slot, count);
    }

    bool bedrock::Interactions::PredictPlace(int x, int y, int z, int32_t heldRuntimeId) {
        return PredictPlaceState(x, y, z, heldRuntimeId, false);
    }

    bool bedrock::Interactions::PredictBridgePlace(int x, int y, int z, int32_t heldRuntimeId, int face,
                                                   const float click[3]) {
        auto& palette = BlockPalette::Instance();
        const uint16_t held = palette.InternRuntime(heldRuntimeId);
        const std::string name = palette.Name(held);
        if (name == "minecraft:ladder") {
            const uint16_t placed = palette.LadderFacing(face);
            if (placed == 0)
                return false;
            const int32_t runtime = palette.RuntimeId(placed);
            return palette.InternRuntime(runtime) == placed && PredictPlaceState(x, y, z, runtime, true);
        }
        auto states = palette.States(held);
        const auto bareKey = [](const std::string& key) {
            return key.starts_with("minecraft:") ? key.substr(10) : key;
        };
        const bool slab = name.ends_with("_slab") && !name.contains("double");
        const bool stairs = name.ends_with("_stairs");
        const bool pillar =
            !slab && !stairs && states.size() == 1 && bareKey(states[0].first) == "pillar_axis";
        if (!name.starts_with("minecraft:") || !(slab || stairs || pillar))
            return PredictPlace(x, y, z, heldRuntimeId);
        if (face < 0 || face > 5 || !std::isfinite(click[1]))
            return false;
        const bool upper = blockuse::IsUpperSlabPlacement(face, click[1]);
        static const char* const kAxis[3] = {"y", "x", "z"};
        int resolved = 0;
        for (auto& [key, value] : states) {
            const auto bare = bareKey(key);
            const bool text = value.kind == BlockPalette::StateValue::String;
            if (slab && bare == "top_slot_bit" && !text) {
                value.i = upper ? 1 : 0;
                resolved++;
            } else if (slab && bare == "vertical_half" && text) {
                value.s = upper ? "top" : "bottom";
                resolved++;
            } else if (stairs && bare == "upside_down_bit" && !text) {
                value.i = blockuse::IsUpsideDownStairPlacement(face, click[1], value.i != 0) ? 1 : 0;
                resolved++;
            } else if (stairs && bare == "weirdo_direction" && !text) {
                value.i = blockuse::StairDirection(game.motionState.pose.yaw);
                resolved++;
            } else if (pillar && text) {
                value.s = kAxis[blockuse::PillarAxis(face)];
                resolved++;
            }
        }
        if (resolved == 0 || resolved != static_cast<int>(states.size()))
            return false;
        std::ranges::sort(states, [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        const uint16_t placed = palette.Intern(BlockPalette::HashState(name, states));
        const int32_t runtime = palette.RuntimeId(placed);
        if (palette.Name(placed) != name || palette.InternRuntime(runtime) != placed)
            return false;
        return PredictPlaceState(x, y, z, runtime, true);
    }

    bool bedrock::Interactions::PredictPlaceState(int x, int y, int z, int32_t heldRuntimeId, bool resolved) {
        auto& level = game.netLevel;
        auto& changes = game.blockChanges;

        if (heldRuntimeId == 0)
            return false;
        BlockPalette& pal = BlockPalette::Instance();
        const uint16_t local = pal.InternRuntime(heldRuntimeId);
        const std::string name = pal.Name(local);
        if (local == 0 || name.empty() || name == "minecraft:air")
            return false;
        static const char* const kSkipNames[] = {"slab",
                                                 "door",
                                                 "bed",
                                                 "chest",
                                                 "sign",
                                                 "banner",
                                                 "skull",
                                                 "head",
                                                 "piston",
                                                 "observer",
                                                 "hopper",
                                                 "dropper",
                                                 "dispenser",
                                                 "water",
                                                 "lava",
                                                 "fire",
                                                 "portal",
                                                 "frame",
                                                 "lectern",
                                                 "cauldron",
                                                 "campfire",
                                                 "candle",
                                                 "lantern",
                                                 "stairs",
                                                 "trapdoor",
                                                 "button",
                                                 "lever",
                                                 "rail",
                                                 "torch",
                                                 "ladder",
                                                 "vine",
                                                 "anvil",
                                                 "grindstone",
                                                 "barrel",
                                                 "furnace",
                                                 "smoker",
                                                 "blast_furnace",
                                                 "shulker",
                                                 "command_block",
                                                 "structure",
                                                 "jigsaw",
                                                 "end_rod",
                                                 "lightning_rod",
                                                 "bell",
                                                 "glazed_terracotta",
                                                 "log",
                                                 "wood",
                                                 "stem",
                                                 "hyphae",
                                                 "pillar",
                                                 "sapling",
                                                 "flower",
                                                 "tallgrass",
                                                 "double_plant",
                                                 "leaves",
                                                 "cake",
                                                 "comparator",
                                                 "repeater",
                                                 "tripwire",
                                                 "pressure_plate",
                                                 "sea_pickle",
                                                 "turtle_egg",
                                                 "snow_layer",
                                                 "pointed_dripstone",
                                                 "amethyst_cluster",
                                                 "bud",
                                                 "coral",
                                                 "kelp",
                                                 "seagrass"};
        static const char* const kSkipStates[] = {"facing_direction", "direction",       "cardinal_direction",
                                                  "vertical_half",    "upside_down_bit", "top_slot_bit",
                                                  "pillar_axis",      "attached_bit",    "hanging",
                                                  "open_bit",         "powered_bit"};
        if (!resolved) {
            for (const char* skip : kSkipNames)
                if (name.contains(skip))
                    return false;
            for (const auto& [key, value] : pal.States(local)) {
                (void)value;
                for (const char* skip : kSkipStates)
                    if (key.contains(skip))
                        return false;
            }
        }
        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        const auto generation = level.IngestGeneration();
        {
            std::lock_guard lock(changes.placeMutex);
            if (changes.pendingPlace.at.time_since_epoch().count() != 0 && changes.pendingPlace.x == x &&
                changes.pendingPlace.y == y && changes.pendingPlace.z == z &&
                (changes.pendingPlace.generation != generation || changes.pendingPlace.answered))
                return false;
        }
        std::lock_guard lock(changes.predictMutex);
        std::erase_if(changes.predictedPlaces, [generation](const session::BlockChanges::PredictedPlace& p) {
            return p.generation != generation;
        });
        if (changes.predictedPlaces.size() >= 64)
            return false;
        bool loaded = false;
        const uint16_t previous = level.GetBlock(x, y, z, loaded);
        const std::string& previousName = pal.Name(previous);
        if (!blockuse::IsReplaceableCell(loaded, previous, previousName))
            return false;
        level.SetBlock(x, y, z, local);
        changes.predictedPlaces.push_back(
            {x, y, z, local, previous, std::chrono::steady_clock::now(), generation});
        return true;
    }

    void bedrock::Interactions::ExpirePredictions() {
        auto& level = game.netLevel;
        auto& changes = game.blockChanges;

        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        const auto generation = level.IngestGeneration();
        std::vector<session::BlockChanges::PredictedPlace> expired;
        {
            std::lock_guard lock(changes.predictMutex);
            if (changes.predictedPlaces.empty())
                return;
            const auto now = std::chrono::steady_clock::now();
            for (auto it = changes.predictedPlaces.begin(); it != changes.predictedPlaces.end();) {
                if (it->generation != generation) {
                    it = changes.predictedPlaces.erase(it);
                } else if (now - it->at > std::chrono::milliseconds(1500)) {
                    expired.push_back(*it);
                    it = changes.predictedPlaces.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const session::BlockChanges::PredictedPlace& p : expired) {
            bool loaded = false;
            if (level.GetBlock(p.x, p.y, p.z, loaded) == p.id && loaded) {
                level.SetBlock(p.x, p.y, p.z, p.previous);
                Log("place", "the server never confirmed the block at ({},{},{}); reverted", p.x, p.y, p.z);
            }
        }
    }

    void bedrock::Interactions::ConfirmPlace(int x, int y, int z, int32_t runtimeId) {
        auto& changes = game.blockChanges;

        {
            std::lock_guard lock(changes.predictMutex);
            for (auto it = changes.predictedPlaces.begin(); it != changes.predictedPlaces.end(); ++it)
                if (it->x == x && it->y == y && it->z == z) {
                    changes.predictedPlaces.erase(it);
                    break;
                }
        }
        int32_t held = 0;
        {
            std::lock_guard lock(changes.placeMutex);
            if (!changes.pendingPlace.active)
                return;
            if (std::chrono::steady_clock::now() - changes.pendingPlace.at > std::chrono::seconds(2)) {
                changes.pendingPlace.active = false;
                return;
            }
            if (changes.pendingPlace.x != x || changes.pendingPlace.y != y || changes.pendingPlace.z != z)
                return;
            changes.pendingPlace.active = false;
            changes.pendingPlace.answered = true;
            held = changes.pendingPlace.held;
        }
        static std::atomic<unsigned> confirmationLogs{0};
        if (runtimeId != held || PERLIN_ENV("PERLIN_BLOCK_DEBUG") ||
            confirmationLogs.load(std::memory_order_relaxed) < 24) {
            confirmationLogs.fetch_add(1, std::memory_order_relaxed);
            auto& pal = BlockPalette::Instance();
            Log("place", "server put block {} ({}) at ({},{},{}), we placed with block id {} ({}){}",
                runtimeId, pal.Name(pal.InternRuntime(runtimeId)), x, y, z, held,
                pal.Name(pal.InternRuntime(held)), (runtimeId != held ? "  <-- different" : ""));
        }
    }

    void bedrock::Interactions::NoteUnknownBlock(int32_t networkId) {
        static std::mutex m;
        static std::vector<int32_t> seen;
        auto& pal = BlockPalette::Instance();
        if (!pal.Name(pal.InternRuntime(networkId)).empty())
            return;
        std::lock_guard lock(m);
        if (std::ranges::find(seen, networkId) != seen.end() || seen.size() > 200)
            return;
        seen.push_back(networkId);
        Log("block", "server sent block id {} that matches no known block state", networkId);
    }

    void bedrock::Interactions::EndItemUseOn() {
        if (!game.blockChanges.itemUseOnActive.exchange(false))
            return;
        PlayerActionPacket stop;
        stop.runtimeEntityId = game.motionState.runtimeId;
        stop.action = proto::Action::StopItemUseOn;
        stop.position = {game.blockChanges.itemUseDest[0], game.blockChanges.itemUseDest[1],
                         game.blockChanges.itemUseDest[2]};
        stop.resultPosition = {0, 0u, 0};
        stop.face = 0;
        game.Send(stop);
    }

}
