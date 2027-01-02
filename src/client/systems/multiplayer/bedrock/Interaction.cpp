#include <utility>
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/multiplayer/bedrock/Emote.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <iterator>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <vector>
#include <string_view>
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/blocks/BucketUse.hpp"
#include "world/level/block/BlockDefinition.hpp"
#include "world/level/block/PlacementState.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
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
            static int32_t last = 0;
            last = std::bit_cast<int32_t>(static_cast<uint32_t>(std::min(last, int32_t{-2})) - 2u);
            return last;
        }

        // Only the copies that leave omit the ID. The predicted stack keeps its own for later requests.
        void OmitStackId(ItemV4& item) {
            item.hasStackId = false;
            item.stackId.reset();
        }
        void OmitStackIds(std::vector<TransactionActionsEntry>& actions) {
            for (auto& action : actions) {
                OmitStackId(action.oldItem);
                OmitStackId(action.newItem);
            }
        }

        // What the client made of a slot. The server compares it with its own and corrects a wrong guess.
        void addSlotChange(InventoryTransactionPacket& packet, int32_t legacyId, WindowID window,
                           ContainerSlotType container, int slot, const ItemV4& before, ItemV4& after,
                           bool tagLegacy) {
            if (after.count != 0 && tagLegacy) {
                after.hasStackId = true;
                after.stackId = legacyId;
                packet.transaction.legacy.legacyRequestId = legacyId;
                if (!packet.transaction.legacy.legacyTransactions)
                    packet.transaction.legacy.legacyTransactions.emplace();
                auto& all = *packet.transaction.legacy.legacyTransactions;
                if (all.empty() || all.back().containerId != static_cast<uint8_t>(container))
                    all.emplace_back().containerId = static_cast<uint8_t>(container);
                all.back().changedSlots.push_back({static_cast<uint8_t>(slot)});
            }
            TransactionActionsEntry action;
            action.sourceType = TransactionActionsEntrySourceType::Container;
            action.windowId = static_cast<int8_t>(window);
            action.slot = static_cast<uint32_t>(slot);
            action.oldItem = before;
            action.newItem = after;
            packet.transaction.actions.push_back(std::move(action));
        }

        std::string_view bareKey(std::string_view key) {
            constexpr std::string_view prefix = "minecraft:";
            return key.starts_with(prefix) ? key.substr(prefix.size()) : key;
        }

        // Uses besides placing that take one of the held item. The server resends the whole inventory
        // when it hears nothing about the missing item.
        bool SpendsItem(const Level& level, const BlockRegistry& registry, const BlockCell& clicked,
                        std::string_view held, int use) {
            bool loaded = false;
            const uint16_t block = level.GetBlock(clicked[0], clicked[1], clicked[2], loaded);
            if (!loaded)
                return false;
            if (use == static_cast<int>(blockuse::Use::Interact))
                return blockuse::ChargesAnchor(registry.Name(block),
                                               registry.StateInt(block, "respawn_anchor_charge", -1), held);
            return use == static_cast<int>(blockuse::Use::Spawn);
        }

        bool isLiquid(uint16_t block) {
            return LevelCollision::ShapeOf(block).fluid != 0;
        }

        bool isWaterSource(uint16_t block) {
            const auto& shape = LevelCollision::ShapeOf(block);
            return shape.fluid == 1 && shape.fluidDepth == 0;
        }

        bool isWater(uint16_t block) {
            return LevelCollision::ShapeOf(block).fluid == 1;
        }

        std::string describe(const BlockRegistry& registry, uint16_t block) {
            std::string text = registry.Name(block) + "[";
            for (const auto& [key, value] : registry.States(block))
                text += (text.ends_with('[') ? "" : ",") + key + "=" + PlainStateText(value);
            return text + "]";
        }

        // The quarter turn that a player faces: south, west, north, east.
        int quarterTurn(float yaw) {
            return static_cast<int>(std::floor(yaw / 90.0f + 0.5f)) & 3;
        }

        // A gate that opens towards the player turns around.
        void turnGateAway(StateList& states, int facing) {
            static constexpr std::array<std::string_view, 4> kTurns{"south", "west", "north", "east"};
            for (auto& [key, value] : states) {
                const auto bare = bareKey(key);
                if (auto* text = std::get_if<std::string>(&value); text && bare == "cardinal_direction") {
                    if (*text == kTurns[facing ^ 2])
                        *text = kTurns[facing];
                } else if (!text && bare == "direction" && StateNumber(value) == (facing ^ 2)) {
                    value = NumberLike(value, facing);
                }
            }
        }
    }

    void bedrock::Interactions::SendEmote(emotes::Id id) {
        const uint64_t runtimeId = game.Movement().runtimeId;
        if (const auto* clip = emotes::Find(id); runtimeId && clip)
            game.Send(EmotePacketFor(runtimeId, *clip));
    }

    int bedrock::Interactions::SwingTicks() const {
        const auto& items = game.Carried();
        int fast = -1, slow = -1;
        for (const auto& effect : game.Player().EffectsAt(game.Movement().LastAuthTick())) {
            if (effect.id == 3 || effect.id == 26)
                fast = std::max(fast, effect.amplifier);
            else if (effect.id == 4)
                slow = std::max(slow, effect.amplifier);
        }
        const auto& swung = game.Movement().armSwing.offhand ? items.inventory.offhand : items.Held();
        return hand::ModifiedSwingTicks(bedrock::BaseSwingTicks(swung.name), fast, slow);
    }

    // The server hears of a swing when the arm starts one, not of every click.
    bool bedrock::Interactions::SendSwingArm(const char* source) {
        const std::string_view kind(source);
        const bool offhand = (kind == "attack" || kind == "mine")
                                 ? game.Carried().attackOffhand
                                 : kind != "dropitem" && game.Carried().useOffhand;
        return Swing(kind, offhand);
    }

    bool bedrock::Interactions::Swing(std::string_view source, bool offhand) {
        auto& motion = game.Movement();
        if (!motion.armSwing.begin(SwingTicks(), offhand))
            return false;
        AnimatePacket packet;
        packet.actionId = AnimatePacketActionId::SwingArm;
        packet.runtimeEntityId = motion.runtimeId;
        packet.hasSwingSource = true;
        packet.swingSource = source;
        packet.hand = offhand ? 1 : 0;
        return game.Send(packet);
    }

    // The game answers with a packet of its own, as for a click. A swing in its first half goes on, so the
    // echo of the player's own swing changes nothing.
    void bedrock::Interactions::SwingForServer(std::string_view source, bool offhand) {
        if (Swing(source, offhand))
            game.Events().ownSwing = offhand;
    }

    bool bedrock::Interactions::SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3],
                                                   const float eye[3], int use, const int dest[3],
                                                   bool repeat) {
        auto& level = game.NetLevel();
        auto& items = game.inventoryState;
        auto& motion = game.Movement();
        auto& changes = game.BlockChanges();

        if (face < 0 || face > 5)
            return false;
        const bool brushing = use == static_cast<int>(blockuse::Use::Brush);
        const bool usesBucket = use == static_cast<int>(blockuse::Use::Bucket);
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUse;
        TransactionUseItem u;
        int selected = 0, heldAddress = 0;
        uint64_t heldRevision = 0, stateRevision = 0;
        const auto generation = level.IngestGeneration();
        bool offhand = false, onCooldown = false;
        selected = std::clamp(game.Carried().inventory.selected, 0, 8);
        offhand = game.Carried().useOffhand;
        heldAddress = offhand ? inventory::kOffhand : selected;
        u.heldItem = items.Raw(heldAddress);
        heldRevision = items.itemSlotRevisions[heldAddress];
        stateRevision = items.itemStateRevision;
        onCooldown = items.ItemOnCooldown(u.heldItem);
        if (brushing && (u.heldItem.count == 0 || onCooldown))
            return false;
        if ((use == 2 || usesBucket) && u.heldItem.count == 0)
            return false;
        if (use == 2) {
            static constexpr int offsets[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                  {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const auto& item = items.Info(heldAddress).name;
            const bool floats = item == "minecraft:waterlily" || item == "minecraft:frog_spawn";
            // Floating blocks may go one cell above the clicked water.
            const auto reaches = [&](int step) {
                const int* off = offsets[face];
                const int64_t y = int64_t{by} + step * off[1];
                return dest[0] == int64_t{bx} + step * off[0] && dest[2] == int64_t{bz} + step * off[2] &&
                       (dest[1] == y || (floats && dest[1] == y + 1));
            };
            bool loaded = false;
            level.GetBlock(dest[0], dest[1], dest[2], loaded);
            if (!loaded || (!reaches(0) && !reaches(1)))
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
            u.blockRuntimeId = loaded ? static_cast<uint32_t>(game.Palette().RuntimeId(clicked)) : 0;
        }
        static unsigned useLogCount = 0;
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG") || useLogCount < 24) {
            ++useLogCount;
            Log("place",
                "use item on ({},{},{}) face {} clicked id {} held {} x{} block {} use {} dest ({},{},{}) trigger={} afterAuthTick={}",
                bx, by, bz, face, u.blockRuntimeId, u.heldItem.networkId, static_cast<int>(u.heldItem.count),
                u.heldItem.blockRuntimeId,
                (brushing   ? "brush"
                 : use == 2 ? "place"
                 : use == 1 ? "interact"
                 : use == 4 ? "spawn"
                 : use == 5 ? "bucket"
                            : "nothing"),
                dest[0], dest[1], dest[2], repeat ? "held-repeat" : "press", game.Movement().LastAuthTick());
        }
        // A block's own interaction runs before ItemStack::useOn. Cooldown
        // prevents using the held block, but does not prevent opening a chest.
        const bool spent =
            SpendsItem(level, game.Palette().Registry(), {bx, by, bz}, items.Info(heldAddress).name, use);
        const bool predictSuccess = (use != 0 || spent) && !(use == 2 && onCooldown);
        if (predictSuccess && !std::exchange(changes.itemUseOnActive, true)) {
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
        const int mode = game.GameType() == 5 ? game.World().Settings().worldGameMode : game.GameType();
        const bool creative = mode == 1 || mode == 6;
        const bool consumes = (use == 2 || spent) && !onCooldown && !creative;
        ItemV4 left = u.heldItem;
        if (consumes) {
            left.count = static_cast<uint16_t>(left.count - 1);
            if (left.count == 0)
                left = {};
            addSlotChange(p, NextLegacyItemUseId(), offhand ? WindowID::Offhand : WindowID::Inventory,
                          offhand ? ContainerSlotType::Offhand : ContainerSlotType::Inventory,
                          offhand ? 0 : selected, u.heldItem, left, !items.legacyInventory);
        }
        // The bucket takes the freed slot, or an empty one when others are left in the hand.
        std::optional<std::pair<int, ItemV4>> swapped;
        const auto bucket = usesBucket && !creative && !onCooldown
                                ? blockuse::UseBucket(game.Palette().Registry(), level,
                                                      items.Info(heldAddress).name, {bx, by, bz}, face)
                                : std::nullopt;
        if (auto after = bucket ? items.NewStack(bucket->turnsInto) : std::nullopt) {
            const int32_t legacyId = NextLegacyItemUseId();
            const bool tagLegacy = !items.legacyInventory;
            const auto window = offhand ? WindowID::Offhand : WindowID::Inventory;
            const auto container = offhand ? ContainerSlotType::Offhand : ContainerSlotType::Inventory;
            const int slot = offhand ? 0 : selected;
            left.count = static_cast<uint16_t>(left.count - 1);
            if (left.count == 0) {
                left = std::move(*after);
                addSlotChange(p, legacyId, window, container, slot, u.heldItem, left, tagLegacy);
            } else {
                addSlotChange(p, legacyId, window, container, slot, u.heldItem, left, tagLegacy);
                const auto& slots = items.inventoryRaw;
                const auto empty = std::ranges::find(slots, 0, &ItemV4::count);
                if (empty != std::end(slots)) {
                    const int address = static_cast<int>(empty - std::begin(slots));
                    addSlotChange(p, legacyId, WindowID::Inventory, ContainerSlotType::Inventory, address,
                                  *empty, *after, tagLegacy);
                    swapped.emplace(address, std::move(*after));
                }
            }
        }
        const bool changesHand = !p.transaction.actions.empty();
        if (game.Connection().Protocol() == 2193) {
            OmitStackId(u.heldItem);
            OmitStackIds(p.transaction.actions);
        }
        p.transaction.transactionData = u;
        if (use == 2 && !onCooldown) {
            std::lock_guard commitLock(game.chunkPipeline.commitMutex);
            changes.pendingPlace = {dest[0], dest[1],
                                    dest[2], std::chrono::steady_clock::now(),
                                    true,    static_cast<int32_t>(u.heldItem.blockRuntimeId),
                                    false,   generation};
        }
        if (!offhand)
            NoteUse(selected);
        if (!game.Send(p)) {
            if (brushing)
                EndItemUseOn();
            if (use == 2 && !onCooldown) {
                std::lock_guard commitLock(game.chunkPipeline.commitMutex);
                changes.pendingPlace.active = false;
                changes.pendingPlace.answered = true;
            }
            return false;
        }
        if (use == 2 && onCooldown)
            return false;
        if (brushing)
            game.Movement().QueueInputFlag(InputFlag::StartUsingItem);
        if (use != 0) {
            changes.itemUseDest[0] = dest[0];
            changes.itemUseDest[1] = dest[1];
            changes.itemUseDest[2] = dest[2];
        }
        if (changesHand && stateRevision == items.itemStateRevision &&
            heldRevision == items.itemSlotRevisions[heldAddress] && generation == level.IngestGeneration()) {
            const auto put = [&](int address, ItemV4& stack) {
                ++items.itemSlotRevisions[address];
                items.Info(address) = items.ConvertItemStack(stack);
                items.Raw(address) = std::move(stack);
            };
            put(heldAddress, left);
            if (swapped)
                put(swapped->first, swapped->second);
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
        const uint64_t worldAtUse = game.World().Serial();
        const int mode = game.GameType();
        const bool creative = mode == 1 || (mode == 5 && game.World().Settings().worldGameMode == 1);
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
        selected = std::clamp(game.Carried().inventory.selected, 0, 8);
        offhand = game.Carried().useOffhand;
        const int address = offhand ? inventory::kOffhand : selected;
        u.heldItem = items.Raw(address);
        onCooldown = items.ItemOnCooldown(u.heldItem, itemcooldown::Type::Use);
        const auto name = items.itemNames.find(u.heldItem.networkId);
        immediate = !onCooldown && u.heldItem.count > 0 && u.heldItem.networkId != 0 &&
                    name != items.itemNames.end() &&
                    (name->second == "minecraft:ender_pearl" || name->second == "minecraft:wind_charge");

        const auto recordChange = [&](int addr, WindowID window, ContainerSlotType container, int slot,
                                      ItemV4 after, bool tagLegacy) {
            const auto& before = game.inventoryState.Raw(addr);
            std::vector<uint8_t> beforeBytes;
            if (!net::EncodeChecked(before, beforeBytes))
                return false;
            addSlotChange(p, legacyId, window, container, slot, before, after, tagLegacy);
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
            if (!game.Player().Instabuild()) {
                --after.count;
                if (after.count == 0)
                    after = {};
                if (!recordHandChange(after, true))
                    return false;
            }
            // Native use starts cooldown after consumption and only if the
            // post-use item remains nonempty. Instabuild retains that item.
            if (after.networkId != 0 && after.count > 0) {
                if (const auto* definition = game.Cooldowns().find(name->second);
                    definition && definition->type == itemcooldown::Type::Use) {
                    cooldown = *definition;
                    cooldownKey = itemcooldown::CategoryKey(cooldown->category);
                    if (const auto revision = items.itemCooldownRevisions.find(cooldownKey);
                        revision != items.itemCooldownRevisions.end())
                        cooldownRevision = revision->second;
                }
            }
        } else if (!onCooldown && (armorSlot = items.WearableSwapSlot(address, creative)) >= 0) {
            const int armorAddress = inventory::kArmor0 + armorSlot;
            // The native wearable use writes the armor slot first, then
            // returns the previous equipment to the selected hand.
            const bool tagLegacy = !items.legacyInventory;
            ItemV4 equipped = u.heldItem;
            equipped.count = 1;
            ItemV4 remainder = items.Raw(armorAddress);
            if (u.heldItem.count > 1) {
                remainder = u.heldItem;
                --remainder.count;
            }
            if (!recordChange(armorAddress, WindowID::Armor, ContainerSlotType::Armor, armorSlot, equipped,
                              tagLegacy) ||
                !recordHandChange(std::move(remainder), tagLegacy))
                return false;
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
        u.playerPos = game.Movement().HeadPos(eye);
        u.clickPos = {0, 0, 0};
        u.blockRuntimeId = 0;
        if (game.Connection().Protocol() == 2193) {
            // The matched client's serializer leaves includeNetIds false. Other profiles are not inferred
            // from this version's reflected serializer.
            OmitStackId(u.heldItem);
            OmitStackIds(p.transaction.actions);
        }
        p.transaction.transactionData = u;
        if (!offhand)
            NoteUse(selected);
        if (!game.Send(p))
            return false;
        if (immediate || !changes.empty()) {
            if (epoch == items.itemStateRevision && worldAtUse == game.World().Serial()) {
                const bool unchanged = std::ranges::all_of(changes, [&](const SlotChange& change) {
                    std::vector<uint8_t> bytes;
                    return change.revision == game.inventoryState.itemSlotRevisions[change.address] &&
                           net::EncodeChecked(game.inventoryState.Raw(change.address), bytes) &&
                           bytes == change.beforeBytes;
                });
                if (unchanged) {
                    for (auto& change : changes) {
                        items.Info(change.address) = items.ConvertItemStack(change.after);
                        items.Raw(change.address) = std::move(change.after);
                        ++items.itemSlotRevisions[change.address];
                    }
                }
                const auto revision = items.itemCooldownRevisions.find(cooldownKey);
                const uint64_t currentRevision =
                    revision == items.itemCooldownRevisions.end() ? 0 : revision->second;
                if (cooldown && cooldownRevision == currentRevision) {
                    game.Cooldowns().running.Start(cooldown->category, cooldown->durationTicks);
                    ++items.itemCooldownRevisions[cooldownKey];
                }
            }
        }
        if (held && !onCooldown && !immediate && armorSlot < 0)
            game.Movement().QueueInputFlag(InputFlag::StartUsingItem);
        return true;
    }

    bool bedrock::Interactions::SendSpearAttack(const float eye[3], const float aimDirection[3]) {
        const net::context::ScopedSettings codecScope(game.PacketCodecSettings());
        InventoryTransactionPacket packet;
        packet.transaction.transactionType = TransactionTransactionType::ItemUse;

        TransactionUseItem jab;
        const auto& motion = game.Movement();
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
        const int selected = std::clamp(game.Carried().inventory.selected, 0, 8);
        const bool offhand = game.Carried().attackOffhand;
        jab.heldItem = offhand ? game.inventoryState.Raw(inventory::kOffhand)
                               : game.inventoryState.inventoryRaw[selected];
        jab.hotbarSlot = offhand ? 0 : selected;
        jab.hand = offhand ? TransactionUseItemHand::OffHand : TransactionUseItemHand::MainHand;
        jab.clientCooldownState = game.inventoryState.ItemOnCooldown(jab.heldItem, itemcooldown::Type::Attack)
                                      ? TransactionUseItemClientCooldownState::On
                                      : TransactionUseItemClientCooldownState::Off;
        jab.actionType = TransactionUseItemActionType::Attack;
        jab.triggerType = TransactionUseItemTriggerType::Unknown;
        jab.blockPosition = {0, 0, 0};
        jab.face = 0;
        jab.playerPos = playerPos;
        jab.clickPos = clickPos;
        jab.blockRuntimeId = 0;
        jab.clientPrediction = TransactionUseItemClientPrediction::Failure;
        if (game.Connection().Protocol() == 2193) {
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
        const int selected = std::clamp(game.Carried().inventory.selected, 0, 8);
        r.hotbarSlot = game.Carried().useOffhand ? 0 : selected;
        r.heldItem = game.Carried().useOffhand ? game.inventoryState.Raw(inventory::kOffhand)
                                               : game.inventoryState.inventoryRaw[selected];
        r.hand = game.Carried().useOffhand ? 1 : 0;
        // Match the held-item descriptor policy used by ClickAir in this profile.
        if (game.Connection().Protocol() == 2193) {
            r.heldItem.hasStackId = false;
            r.heldItem.stackId.reset();
        }
        r.actionType = TransactionTransactionDataCase2ActionType::Release;
        r.headPos = game.Movement().HeadPos(eye);
        p.transaction.transactionData = r;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendAttackEntity(uint64_t targetRuntimeId, const float eye[3],
                                                 const float click[3]) {
        game.Player().NoteStruck(targetRuntimeId);
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUseOnEntity;
        TransactionTransactionDataCase1 a;
        a.hotbarSlot = std::clamp(game.Carried().inventory.selected, 0, 8);
        a.heldItem = game.Carried().attackOffhand ? game.inventoryState.Raw(inventory::kOffhand)
                                                  : game.inventoryState.inventoryRaw[a.hotbarSlot];
        if (game.Carried().attackOffhand)
            a.hotbarSlot = 0;
        a.hand = game.Carried().attackOffhand ? 1 : 0;
        a.entityRuntimeId = targetRuntimeId;
        a.actionType = TransactionTransactionDataCase1ActionType::Attack;
        // The position of the last movement tick, like every other action. The eye is drawn between two
        // ticks, a place the server never saw a moving player at, and it can refuse the hit for that.
        a.playerPos = game.Movement().HeadPos(eye);
        a.clickPos = V(click);
        p.transaction.transactionData = a;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendInteractEntity(uint64_t targetRuntimeId, const float eye[3],
                                                   const float click[3]) {
        InventoryTransactionPacket p;
        p.transaction.transactionType = TransactionTransactionType::ItemUseOnEntity;
        TransactionTransactionDataCase1 a;
        a.hotbarSlot = std::clamp(game.Carried().inventory.selected, 0, 8);
        a.heldItem = game.Carried().useOffhand ? game.inventoryState.Raw(inventory::kOffhand)
                                               : game.inventoryState.inventoryRaw[a.hotbarSlot];
        if (game.Carried().useOffhand)
            a.hotbarSlot = 0;
        a.hand = game.Carried().useOffhand ? 1 : 0;
        a.entityRuntimeId = targetRuntimeId;
        a.actionType = TransactionTransactionDataCase1ActionType::Interact;
        a.playerPos = game.Movement().HeadPos(eye);
        a.clickPos = V(click);
        p.transaction.transactionData = a;
        Log("interact", "entity {}", targetRuntimeId);
        return game.Send(p);
    }

    void bedrock::Interactions::PointAt(uint64_t runtimeId, const std::array<float, 3>& point) {
        pointed = {runtimeId, point};
    }

    void bedrock::Interactions::ReportPointedEntity() {
        const auto& held = game.inventoryState.inventoryRaw[game.Carried().inventory.selected];
        const std::pair item{held.networkId, held.metadata};
        if (pointed.entity == reported.entity && item == reported.item)
            return;
        InteractPacket packet;
        packet.actionId = InteractPacketActionId::MouseOverEntity;
        packet.targetEntityId = pointed.entity;
        packet.hasPosition = pointed.entity != 0;
        if (packet.hasPosition)
            packet.position = V(pointed.point.data());
        if (game.Send(packet)) {
            reported.entity = pointed.entity;
            reported.item = item;
        }
    }

    bool bedrock::Interactions::SendEquipment(const ItemV4& item, uint8_t slot, uint8_t selected,
                                              WindowID window) {
        MobEquipmentPacket packet;
        packet.runtimeEntityId = game.Movement().runtimeId;
        packet.item = item;
        // The client builds this descriptor from the held stack without its net ID.
        packet.item.hasStackId = false;
        packet.item.stackId.reset();
        packet.slot = slot;
        packet.selectedSlot = selected;
        packet.windowId = window;
        return game.Send(packet);
    }

    void bedrock::Interactions::NoteUse(int slot) {
        lastUse = {slot, std::chrono::steady_clock::now()};
    }

    bool bedrock::Interactions::KeepsNewerSlot(int serverSlot) {
        constexpr auto kAnswerTime = std::chrono::milliseconds(1500);
        const bool answersUse =
            serverSlot == lastUse.slot && std::chrono::steady_clock::now() - lastUse.at < kAnswerTime;
        if (!answersUse || serverSlot == game.Carried().inventory.selected)
            return false;
        reported.slot = serverSlot;
        ReportEquipment();
        return true;
    }

    bool bedrock::Interactions::ReportEquipment() {
        const auto same = [](const ItemV4& a, const ItemV4& b) {
            return a.count == b.count && inventory::SameStack(a, b);
        };
        const int slot = game.Carried().inventory.selected;
        const ItemV4& held = game.inventoryState.inventoryRaw[slot];
        bool ok = true;
        if (slot != reported.slot || !same(held, reported.held)) {
            ok = SendEquipment(held, static_cast<uint8_t>(slot), static_cast<uint8_t>(slot),
                               WindowID::Inventory);
            if (ok) {
                reported.slot = slot;
                reported.held = held;
            }
        }
        const ItemV4& offhand =
            game.inventoryState.extraRaw[inventory::kOffhand - inventory::kInventoryCount];
        if (!same(offhand, reported.offhand) && SendEquipment(offhand, 1, 0, WindowID::Offhand))
            reported.offhand = offhand;
        return ok;
    }

    bool bedrock::Interactions::SendLeaveVehicle() {
        const int64_t uid = game.Movement().ridingUid;
        if (uid == 0)
            return false;
        entity::Entity vehicle;
        if (!game.Entities().FindUnique(uid, vehicle))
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
        p.selectedSlot = static_cast<uint8_t>(std::clamp(game.Carried().inventory.selected, 0, 8));
        return game.Send(p);
    }

    bool bedrock::Interactions::SendCreditsFinished() {
        ShowCreditsPacket p;
        p.runtimeEntityId = game.Movement().runtimeId;
        p.status = 1;
        return game.Send(p);
    }

    bool bedrock::Interactions::SendPickEntity(uint64_t runtimeId) {
        EntityPickRequestPacket p;
        p.runtimeEntityId = runtimeId;
        p.withData = false;
        p.selectedSlot = static_cast<uint8_t>(std::clamp(game.Carried().inventory.selected, 0, 8));
        return game.Send(p);
    }

    // The game drops the held item with a transaction, also where its screens use requests. Players walk while
    // they drop, and servers allow requests only from somebody who stands in an open inventory.
    bool bedrock::Interactions::DropSelected(int count) {
        auto& items = game.inventoryState;
        const int slot = std::clamp(game.Carried().inventory.selected, 0, 8);
        if (game.Carried().Locked(slot))
            return false;
        if (items.legacyInventory)
            return items.SendDropRequest(slot, count);
        const ItemV4 held = items.Raw(slot);
        if (!items.CanDrop(slot) || held.networkId == 0 || held.count != items.Info(slot).count)
            return false;

        InventoryTransactionPacket packet;
        packet.transaction.transactionType = TransactionTransactionType::Normal;
        ItemV4 dropped = held, left = held;
        if (count > 0)
            dropped.count = static_cast<uint16_t>(std::min<int>(count, held.count));
        left.count = static_cast<uint16_t>(held.count - dropped.count);
        if (left.count == 0) {
            left = {};
        } else {
            auto& legacy = packet.transaction.legacy;
            legacy.legacyRequestId = NextLegacyItemUseId();
            left.hasStackId = true;
            left.stackId = legacy.legacyRequestId;
            TransactionLegacyLegacyTransactionsEntry changed;
            changed.containerId = static_cast<uint8_t>(ContainerSlotType::Inventory);
            changed.changedSlots.push_back({static_cast<uint8_t>(slot)});
            legacy.legacyTransactions.emplace().push_back(std::move(changed));
        }

        TransactionActionsEntry world;
        world.sourceType = TransactionActionsEntrySourceType::WorldInteraction;
        world.flags = 0u;
        world.slot = 0;
        world.newItem = std::move(dropped);
        TransactionActionsEntry hand;
        hand.sourceType = TransactionActionsEntrySourceType::Container;
        hand.windowId = static_cast<int8_t>(WindowID::Inventory);
        hand.slot = static_cast<uint32_t>(slot);
        hand.oldItem = held;
        hand.newItem = left;
        packet.transaction.actions = {std::move(world), std::move(hand)};
        OmitStackIds(packet.transaction.actions);
        if (!game.Send(packet))
            return false;
        items.lastDrop = {slot, held.count, held.count - left.count, std::chrono::steady_clock::now()};
        items.Info(slot) = items.ConvertItemStack(left);
        items.Raw(slot) = std::move(left);
        ++items.itemSlotRevisions[slot];
        return true;
    }

    PlacementLevel bedrock::LevelForPlacing(const Level& level, int dimension) {
        const DimensionRange range = ChunkCodec::Dimension(dimension);
        return {.block = [&level, range](BlockCell cell) -> std::optional<uint16_t> {
                    const auto [x, y, z] = cell;
                    bool loaded = false;
                    const uint16_t block = level.GetBlock(x, y, z, loaded);
                    if (!loaded || y < range.minY || y > range.MaxY())
                        return std::nullopt;
                    return block;
                },
                .shape = [](uint16_t block) -> std::span<const physics::Box> {
                    return LevelCollision::ShapeOf(block).boxes;
                },
                .water =
                    [&level](BlockCell cell) {
                        const auto [x, y, z] = cell;
                        return isWater(level.GetBlock(x, y, z)) || isWater(level.GetLiquid(x, y, z));
                    }};
    }

    bool bedrock::Interactions::PredictPlacement(const PlacementPlan& plan) {
        auto& palette = game.Palette();
        // A server with other blocks may not know the state.
        if (plan.refused || plan.blocks.empty() ||
            std::ranges::any_of(plan.blocks, [&](const PlacedBlock& placed) {
                return palette.InternRuntime(palette.RuntimeId(placed.block)) != placed.block;
            }))
            return false;
        auto& level = game.NetLevel();
        const auto& pending = game.BlockChanges().pendingPlace;
        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        const auto generation = level.IngestGeneration();
        if (pending.at.time_since_epoch().count() != 0 &&
            BlockCell{pending.x, pending.y, pending.z} == plan.cell &&
            (pending.generation != generation || pending.answered))
            return false;
        bool shown = false;
        for (const auto& [cell, block] : plan.blocks) {
            bool loaded = false;
            const uint16_t previous = level.GetBlock(cell[0], cell[1], cell[2], loaded);
            if (loaded && previous != block)
                shown |= ShowPrediction(cell[0], cell[1], cell[2], block, previous, generation);
        }
        return shown;
    }

    bool bedrock::Interactions::PredictAnchorCharge(int x, int y, int z) {
        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        bool loaded = false;
        const uint16_t anchor = game.NetLevel().GetBlock(x, y, z, loaded);
        const std::string name = game.Palette().Registry().Name(anchor);
        const int charge = game.Palette().Registry().StateInt(anchor, "respawn_anchor_charge", -1);
        if (!loaded || name != "minecraft:respawn_anchor" || charge < 0 ||
            charge >= blockuse::kMaxAnchorCharge)
            return false;
        auto states = game.Palette().Registry().States(anchor);
        for (auto& [key, value] : states)
            if (key == "respawn_anchor_charge")
                value = NumberLike(value, charge + 1);
        const uint16_t charged = game.Palette().Registry().Intern(BlockNetworkHash(name, states));
        if (game.Palette().Registry().Name(charged) != name)
            return false;
        return ShowPrediction(x, y, z, charged, anchor, game.NetLevel().IngestGeneration());
    }

    bool bedrock::Interactions::PredictSwing(int x, int y, int z) {
        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        const auto& level = game.NetLevel();
        auto& registry = game.Palette().Registry();
        bool loaded = false;
        uint16_t block = level.GetBlock(x, y, z, loaded);
        const std::string name = registry.Name(block);
        if (!loaded || !blocks::find(name).swings)
            return false;
        if (registry.StateInt(block, "upper_block_bit", 0) != 0) {
            block = level.GetBlock(x, --y, z, loaded);
            if (!loaded || registry.Name(block) != name)
                return false;
        }
        const bool opens = registry.StateInt(block, "open_bit", 0) == 0;
        auto states = registry.States(block);
        for (auto& [key, value] : states)
            if (key == "open_bit")
                value = NumberLike(value, opens ? 1 : 0);
        const bool gate = registry.StateInt(block, "in_wall_bit", -1) >= 0;
        if (opens && gate)
            turnGateAway(states, quarterTurn(game.Movement().pose.yaw));
        return ShowPrediction(x, y, z, registry.Intern(name, std::move(states)), block,
                              level.IngestGeneration());
    }

    // A replay shows a predicted block when the player saw it, not when the server answered.
    void bedrock::Interactions::RecordPrediction(int x, int y, int z, uint16_t id) {
        auto& observers = game.Observers();
        if (!observers.tapActive.load(std::memory_order_acquire))
            return;
        proto::UpdateBlockPacket packet;
        packet.position = {x, y, z};
        packet.blockRuntimeId = static_cast<uint32_t>(game.Palette().RuntimeId(id));
        const net::context::ScopedSettings codecScope(game.PacketCodecSettings());
        std::vector<uint8_t> body;
        if (!net::EncodeChecked(packet, body))
            return;
        std::lock_guard lock(observers.tapMutex);
        if (observers.recordTap)
            observers.recordTap(recording::Injected, packet.kId, body);
    }

    // The caller holds the chunk commit lock.
    bool bedrock::Interactions::ShowPrediction(int x, int y, int z, uint16_t id, uint16_t previous,
                                               uint64_t generation) {
        auto& changes = game.BlockChanges();
        std::erase_if(changes.predictedPlaces, [generation](const session::BlockChanges::PredictedPlace& p) {
            return p.generation != generation;
        });
        if (changes.predictedPlaces.size() >= 64)
            return false;
        auto& level = game.NetLevel();
        const uint16_t liquid = level.GetLiquid(x, y, z);
        level.SetBlock(x, y, z, id);
        if (!blockuse::Soaks(game.Palette().Registry(), id))
            level.SetLiquid(x, y, z, 0);
        else if (liquid == 0 && isWaterSource(previous))
            level.SetLiquid(x, y, z, previous);
        level.PrioritizeEdit(x, z);
        Log("place", "showing {} at ({},{},{}) in place of {}, afterAuthTick={}",
            game.Palette().Registry().Name(id), x, y, z, game.Palette().Registry().Name(previous),
            game.Movement().LastAuthTick());
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
            Log("place", "predicted ({},{},{}) {}", x, y, z, describe(game.Palette().Registry(), id));
        changes.predictedPlaces.push_back(
            {x, y, z, id, previous, liquid, std::chrono::steady_clock::now(), generation});
        predicting = true;
        RecordPrediction(x, y, z, id);
        return true;
    }

    void bedrock::Interactions::ReceiveLiquid(int x, int y, int z, uint16_t id) {
        for (auto& place : game.BlockChanges().predictedPlaces)
            if (place.x == x && place.y == y && place.z == z)
                place.liquid = id;
        game.NetLevel().SetLiquid(x, y, z, id);
    }

    // The game settles the water of a cell whenever a block changes, so servers need not mention it. Water that
    // stayed behind in its own layer would show up again once the block is gone.
    void bedrock::Interactions::ReceiveBlock(int x, int y, int z, uint16_t id) {
        auto& level = game.NetLevel();
        bool loaded = false;
        const uint16_t old = level.GetBlock(x, y, z, loaded);
        const uint16_t liquid = loaded ? level.GetLiquid(x, y, z) : 0;
        uint16_t shown = id, left = liquid;
        if (loaded && old != id) {
            if (id == BlockRegistry::kAir) {
                shown = liquid; // the water around a block stays when the block goes
                left = 0;
            } else if (isLiquid(id) || !blockuse::Soaks(game.Palette().Registry(), id))
                left = 0;
            else if (isWaterSource(old))
                left = old;
        }
        level.SetBlock(x, y, z, shown);
        game.chunkPipeline.RecordChunkCellUpdate(x, y, z, 0, shown);
        if (left != liquid) {
            level.SetLiquid(x, y, z, left);
            game.chunkPipeline.RecordChunkCellUpdate(x, y, z, 1, left);
        }
    }

    void bedrock::Interactions::ExpirePredictions() {
        if (!predicting)
            return;
        auto& level = game.NetLevel();
        auto& changes = game.BlockChanges();

        std::lock_guard commitLock(game.chunkPipeline.commitMutex);
        const auto generation = level.IngestGeneration();
        std::vector<session::BlockChanges::PredictedPlace> expired;
        predicting = !changes.predictedPlaces.empty();
        if (!predicting)
            return;
        const auto now = std::chrono::steady_clock::now();
        for (auto it = changes.predictedPlaces.begin(); it != changes.predictedPlaces.end();) {
            if (it->generation != generation) {
                it = changes.predictedPlaces.erase(it);
            } else if (now - it->at > std::chrono::milliseconds(1500)) {
                const auto newer = std::find_if(it + 1, changes.predictedPlaces.end(), [&](const auto& p) {
                    return p.x == it->x && p.y == it->y && p.z == it->z;
                });
                if (newer != changes.predictedPlaces.end()) {
                    newer->previous = it->previous;
                    newer->liquid = it->liquid;
                } else
                    expired.push_back(*it);
                it = changes.predictedPlaces.erase(it);
            } else {
                ++it;
            }
        }
        for (const session::BlockChanges::PredictedPlace& p : expired) {
            bool loaded = false;
            if (level.GetBlock(p.x, p.y, p.z, loaded) == p.id && loaded) {
                level.SetBlock(p.x, p.y, p.z, p.previous);
                level.SetLiquid(p.x, p.y, p.z, p.liquid);
                RecordPrediction(p.x, p.y, p.z, p.previous);
                Log("place", "the server never confirmed the block at ({},{},{}); reverted", p.x, p.y, p.z);
            }
        }
    }

    bool bedrock::Interactions::ConfirmPlace(int x, int y, int z, int32_t runtimeId) {
        auto& changes = game.BlockChanges();

        {
            const uint16_t id = game.Palette().InternRuntime(runtimeId);
            const auto here = [&](const session::BlockChanges::PredictedPlace& p) {
                return p.x == x && p.y == y && p.z == z;
            };
            auto& places = changes.predictedPlaces;
            const auto newest = std::ranges::find_if(places.rbegin(), places.rend(), here);
            if (newest != places.rend() && PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("place", "answered ({},{},{}) {} {}", x, y, z, describe(game.Palette().Registry(), id),
                    id == newest->id ? "as predicted" : "instead of the prediction");
            // An answer needs a round trip; the margin allows for a ping that just dropped. Until then,
            // a state that a prediction replaced is old news: placing an anchor and charging it at once
            // must not show it empty again in between.
            const std::chrono::duration<float, std::milli> soonestAnswer(
                game.Stats().transportPingMs.load(std::memory_order_relaxed) * 0.75f);
            if (newest != places.rend() && id != newest->id &&
                std::chrono::steady_clock::now() - newest->at < soonestAnswer) {
                const auto replaced = std::ranges::find_if(places, [&](const auto& p) {
                    return here(p) && p.previous == id;
                });
                if (replaced != places.end()) {
                    replaced->liquid = std::ranges::find_if(places, here)->liquid;
                    places.erase(std::remove_if(places.begin(), replaced, here), replaced);
                    return false;
                }
            }
            if (newest != places.rend() && id != newest->id)
                game.NetLevel().SetLiquid(x, y, z, std::ranges::find_if(places, here)->liquid);
            std::erase_if(places, here);
        }
        if (!changes.pendingPlace.active)
            return true;
        if (std::chrono::steady_clock::now() - changes.pendingPlace.at > std::chrono::seconds(2)) {
            changes.pendingPlace.active = false;
            return true;
        }
        if (changes.pendingPlace.x != x || changes.pendingPlace.y != y || changes.pendingPlace.z != z)
            return true;
        changes.pendingPlace.active = false;
        changes.pendingPlace.answered = true;
        const int32_t held = changes.pendingPlace.held;
        if (runtimeId != held || PERLIN_ENV("PERLIN_BLOCK_DEBUG") || changes.confirmationLogs < 24) {
            ++changes.confirmationLogs;
            auto& pal = game.Palette();
            Log("place", "server put block {} ({}) at ({},{},{}), we placed with block id {} ({}){}",
                runtimeId, game.Palette().Registry().Name(pal.InternRuntime(runtimeId)), x, y, z, held,
                game.Palette().Registry().Name(pal.InternRuntime(held)),
                (runtimeId != held ? "  <-- different" : ""));
        }
        return true;
    }

    void bedrock::Interactions::NoteUnknownBlock(int32_t networkId) {
        auto& seen = game.BlockChanges().unknownBlocks;
        auto& pal = game.Palette();
        if (!game.Palette().Registry().Name(pal.InternRuntime(networkId)).empty())
            return;
        if (std::ranges::find(seen, networkId) != seen.end() || seen.size() > 200)
            return;
        seen.push_back(networkId);
        Log("block", "server sent block id {} that matches no known block state", networkId);
    }

    void bedrock::Interactions::EndItemUseOn() {
        if (!std::exchange(game.BlockChanges().itemUseOnActive, false))
            return;
        PlayerActionPacket stop;
        stop.runtimeEntityId = game.Movement().runtimeId;
        stop.action = proto::Action::StopItemUseOn;
        stop.position = {game.BlockChanges().itemUseDest[0], game.BlockChanges().itemUseDest[1],
                         game.BlockChanges().itemUseDest[2]};
        stop.resultPosition = {0, 0u, 0};
        stop.face = 0;
        game.Send(stop);
    }

}
