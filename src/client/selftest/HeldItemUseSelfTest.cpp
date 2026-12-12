#include "client/selftest/InteractionFixture.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/ItemFixtures.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "client/systems/player/AmmoRules.hpp"
#include "network/Stream.hpp"
#include "network/Transport.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>
#include <variant>

namespace {
    using namespace perlin;

    proto::ItemV4 EnchantedUseItem(int16_t id, int16_t enchant, int16_t level) {
        proto::ItemV4 item;
        item.networkId = id;
        item.count = 1;
        proto::ItemExtraDataWithoutBlockingTick extra;
        extra.hasNbt = proto::ItemExtraDataWithoutBlockingTickHasNbt::True;
        extra.nbt.emplace();
        extra.nbt->version = 1;
        extra.nbt->nbt.bytes = {10,
                                0,
                                0,
                                9,
                                4,
                                0,
                                'e',
                                'n',
                                'c',
                                'h',
                                10,
                                1,
                                0,
                                0,
                                0,
                                2,
                                2,
                                0,
                                'i',
                                'd',
                                static_cast<uint8_t>(enchant),
                                static_cast<uint8_t>(enchant >> 8),
                                2,
                                3,
                                0,
                                'l',
                                'v',
                                'l',
                                static_cast<uint8_t>(level),
                                static_cast<uint8_t>(level >> 8),
                                0,
                                0};
        item.extra = std::move(extra);
        return item;
    }

    proto::ItemstatesEntry CustomUseItem(bool useModifiers, std::optional<float> movementModifier) {
        proto::ItemstatesEntry item;
        item.name = "test:timed_use";
        item.runtimeId = 90;
        item.componentBased = true;
        item.version = proto::ItemstatesEntryVersion::DataDriven;
        net::WriteStream stream(item.nbt.bytes);
        const auto byte = [&](uint8_t value) {
            stream.u8(value);
        };
        const auto text = [&](std::string value) {
            uint32_t length = static_cast<uint32_t>(value.size());
            stream.varint(length);
            stream.chars(value, value.size());
        };
        byte(10);
        text("");
        if (useModifiers) {
            byte(10);
            text("minecraft:use_modifiers");
            byte(5);
            text("use_duration");
            float duration = 2.0f;
            stream.le(duration);
            if (movementModifier) {
                byte(5);
                text("movement_modifier");
                stream.le(*movementModifier);
            }
            byte(0);
        } else {
            byte(3);
            text("use_duration");
            int32_t duration = 40;
            stream.zigzag(duration);
        }
        byte(0);
        return item;
    }

    proto::ItemV4 ChargedCrossbow() {
        auto item = EnchantedUseItem(10, 0, 0);
        auto& bytes = std::get<proto::ItemExtraDataWithoutBlockingTick>(item.extra).nbt->nbt.bytes;
        const std::string name = "minecraft:arrow";
        bytes = {10,  0,   0,   10,  11,
                 0,   'c', 'h', 'a', 'r',
                 'g', 'e', 'd', 'I', 't',
                 'e', 'm', 8,   4,   0,
                 'N', 'a', 'm', 'e', static_cast<uint8_t>(name.size()),
                 0};
        bytes.insert(bytes.end(), name.begin(), name.end());
        bytes.insert(bytes.end(), {1, 5, 0, 'C', 'o', 'u', 'n', 't', 1, 0, 0});
        return item;
    }

    struct UseRig : selftest::InteractionRig {
        GameSession session;
        struct Air final : physics::World {
            physics::BlockShape Query(int, int, int) const override {
                return {};
            }
        } air;
        int attempts = 0, releases = 0, starts = 0;
        std::optional<proto::PlayerAuthInputPacket> lastMovement;
        bool decoded = true;

        UseRig() {
            session.BeginReplayMode("item-use-lifecycle", 7, 2193);
            MovementProtocolTestAccess::Initialize(session);
            MovementProtocolTestAccess::SettleColumn(session, 0, 0);
            session.SetPose(0.5f, 64, 0.5f, 0, 0);
            player.ReplayPlace(0.5, 64, 0.5);
            proto::ItemRegistryPacket registry;
            int16_t id = 10;
            for (const char* name :
                 {"minecraft:crossbow", "minecraft:arrow", "minecraft:trident", "minecraft:apple",
                  "minecraft:stone", "minecraft:ender_pearl", "minecraft:wind_charge", "minecraft:bow"}) {
                proto::ItemstatesEntry item;
                item.name = name;
                item.runtimeId = id++;
                registry.itemstates.push_back(std::move(item));
            }
            session.InjectIncoming(registry.kId, net::Encode(registry));
            proto::InventorySlotPacket ammo;
            ammo.windowId = proto::WindowIDVarint::Inventory;
            ammo.slot = 9;
            ammo.item.networkId = 11;
            ammo.item.count = 4;
            session.InjectIncoming(ammo.kId, net::Encode(ammo));
            hudState.mode = ui::GameMode::Survival;
            hudState.food = 10;
            input.SetCaptured(true);
            session.SetSentTap([this](uint32_t id, const std::vector<uint8_t>& body) {
                net::ReadStream stream(body.data(), body.size());
                if (id == proto::InventoryTransactionPacket::kId) {
                    proto::InventoryTransactionPacket packet;
                    decoded &= proto::Read(stream, packet) && stream.remaining() == 0;
                    if (const auto* use =
                            std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                        attempts += use->actionType == proto::TransactionUseItemActionType::ClickAir;
                    releases +=
                        packet.transaction.transactionType == proto::TransactionTransactionType::ItemRelease;
                } else if (id == proto::PlayerAuthInputPacket::kId) {
                    proto::PlayerAuthInputPacket packet;
                    decoded &= proto::Read(stream, packet) && stream.remaining() == 0;
                    starts += std::ranges::find(packet.inputData, proto::InputData::StartUsingItem) !=
                              packet.inputData.end();
                    lastMovement = packet;
                }
            });
        }

        ~UseRig() {
            session.SetSentTap({});
        }

        void Held(const proto::ItemV4& item, const std::string& name) {
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = static_cast<uint32_t>(hudState.selectedSlot);
            slot.item = item;
            session.InjectIncoming(slot.kId, net::Encode(slot));
            auto& held = hudState.hotbar[hudState.selectedSlot];
            held.name = name;
            held.count = item.count;
        }

        void Frame(bool blockUse = true) {
            inputManager.Poll();
            FrameContext frame;
            frame.live = &session;
            frame.dt = 0.05f;
            interactionPlayer.UpdateEatingAndDrinking(frame, session);
            MovementProtocolTestAccess::Tick(player, session, inputManager, camera, air);
            if (blockUse)
                interaction::InteractionTestAccess::BlockUse(interactionPlayer, frame, View(false),
                                                             hudState.hotbar[hudState.selectedSlot]);
        }
    };
}

namespace perlin::selftest {
    void CheckHeldItemUse(Checker& t) {
        {
            UseRig r;
            r.Held(EnchantedUseItem(17, 0, 0), "minecraft:bow");
            r.input.OnKeyDown(r.options.GetKey(Action::Forward).code);
            r.input.OnKeyDown(r.options.GetKey(Action::Sprint).code);
            r.Frame();
            t.Check(r.player.Sprinting(), "forward sprint is active before drawing the bow");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            t.Check(r.interactionPlayer.usingItem && MovementProtocolTestAccess::ItemSlow(r.player),
                    "starting a bow draw activates its slowdown immediately");
            t.Check(!r.player.Sprinting() && r.lastMovement &&
                        std::fabs(r.lastMovement->moveVector.z - 0.35f * 0.35f) < 0.00001f,
                    "first air-draw movement packet is slowed and stops the existing sprint");

            proto::SetEntityDataPacket update;
            update.runtimeEntityId = 7;
            proto::MetadataDictionaryEntry flags;
            flags.key = proto::MetadataDictionaryEntryKey::Flags;
            flags.type = proto::MetadataDictionaryEntryType::Long;
            flags.value.emplace<1>(0);
            update.metadata.push_back(flags);
            for (int tick = 0; tick < 3; ++tick) {
                r.session.InjectIncoming(update.kId, net::Encode(update));
                r.Frame();
            }
            t.Check(r.attempts == 1 && r.interactionPlayer.usingItem &&
                        MovementProtocolTestAccess::ItemSlow(r.player),
                    "bow draw stays slow through repeated flag snapshots that omit UsingItem");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame();
            t.Check(r.releases == 1 && !MovementProtocolTestAccess::ItemSlow(r.player),
                    "releasing the bow ends its movement slowdown");
            t.Check(r.lastMovement && std::fabs(r.lastMovement->moveVector.z - 1.0f) < 0.00001f,
                    "bow release restores ordinary forward input");
        }
        {
            UseRig r;
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry definition;
            definition.name = "minecraft:golden_apple";
            definition.runtimeId = 45;
            registry.itemstates.push_back(definition);
            r.session.InjectIncoming(registry.kId, net::Encode(registry));
            proto::ItemV4 apples;
            apples.networkId = 45;
            apples.count = 3;
            r.Held(apples, "minecraft:golden_apple");
            const auto serverFlags = [&](uint64_t actor, bool usingItem) {
                proto::SetEntityDataPacket data;
                data.runtimeEntityId = actor;
                proto::MetadataDictionaryEntry flags;
                flags.key = proto::MetadataDictionaryEntryKey::Flags;
                flags.type = proto::MetadataDictionaryEntryType::Long;
                flags.value.emplace<1>(usingItem ? int64_t{1} << 4 : 0);
                data.metadata.push_back(flags);
                r.session.InjectIncoming(data.kId, net::Encode(data));
            };
            r.input.OnMouseDown(Mouse::Right);
            for (int tick = 0; tick < 40; ++tick)
                r.Frame();
            t.Check(r.attempts == 2 && r.interactionPlayer.usingItem,
                    "held golden apple: the second air use starts the next apple");

            for (int tick = 0; tick < 3; ++tick) {
                serverFlags(7, false);
                r.Frame();
            }
            t.Check(r.attempts == 2 && r.interactionPlayer.usingItem &&
                        MovementProtocolTestAccess::ItemSlow(r.player),
                    "unrelated flag updates with UsingItem already clear preserve local slowdown");

            serverFlags(7, true);
            r.Frame();
            t.Check(r.interactionPlayer.usingItem,
                    "a server write that keeps UsingItem set leaves the use running");
            serverFlags(8, false);
            r.Frame();
            t.Check(r.interactionPlayer.usingItem,
                    "another actor's UsingItem flag cannot stop the local use");

            serverFlags(7, false);
            r.Frame(false);
            t.Check(!r.interactionPlayer.usingItem && r.releases == 0,
                    "the server clearing UsingItem stops the local use without a release");
            interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
            r.Frame();
            t.Check(r.attempts == 3 && r.interactionPlayer.usingItem,
                    "the held button then starts the next apple with a new air use");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame();
            t.Check(r.releases == 1 && !r.interactionPlayer.usingItem,
                    "letting go releases the use the server is now tracking");

            serverFlags(7, false);
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            t.Check(r.attempts == 4 && r.interactionPlayer.usingItem,
                    "a clear received before a fresh press does not stop the use that press starts");
        }
        {
            for (const auto& [hasComponent, configured, expected] :
                 {std::tuple{false, std::optional<float>{}, 0.35f},
                  std::tuple{true, std::optional<float>{}, 1.0f},
                  std::tuple{true, std::optional<float>{0.5f}, 0.5f},
                  std::tuple{true, std::optional<float>{0.0f}, 0.0f}}) {
                UseRig r;
                proto::ItemRegistryPacket registry;
                registry.itemstates.push_back(CustomUseItem(hasComponent, configured));
                r.session.InjectIncoming(registry.kId, net::Encode(registry));
                CustomItemDef definition;
                t.Check(
                    selftest::G().serverBlocks.Item("test:timed_use", definition) &&
                        definition.useTicks == 40 && definition.useMovementModifier == expected,
                    "received custom use metadata preserves explicit and component-dependent default modifiers");
                r.Held(EnchantedUseItem(90, 0, 0), "test:timed_use");
                r.input.OnKeyDown(r.options.GetKey(Action::Forward).code);
                r.input.OnMouseDown(Mouse::Right);
                r.Frame();
                r.Frame(false);
                t.Check(r.decoded && r.attempts == 1 && r.starts == 1 && r.interactionPlayer.usingItem &&
                            MovementProtocolTestAccess::ItemSlow(r.player),
                        "a received custom timed-use item starts the real held-use movement path");
                t.Check(r.lastMovement &&
                            std::fabs(r.lastMovement->moveVector.z - expected * expected) < 0.00001f,
                        "custom movement modifier reaches the actual auth-input vector and is squared once");
                r.input.OnMouseUp(Mouse::Right);
                r.Frame(false);
                t.Check(r.releases == 1 && !MovementProtocolTestAccess::ItemSlow(r.player) &&
                            r.lastMovement && std::fabs(r.lastMovement->moveVector.z - 1.0f) < 0.00001f,
                        "ending custom held use restores the ordinary movement vector");
            }
        }
        {
            UseRig r;
            r.Held(EnchantedUseItem(12, 30, 1), "minecraft:trident");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            r.Frame(false);
            t.Check(
                r.decoded && r.attempts == 1 && r.starts == 0 && !r.interactionPlayer.usingItem,
                "dry Riptide sends the air-use attempt without starting held use or a movement start flag");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame(false);
            t.Equal(r.releases, 0, "a rejected dry Riptide use has no active charge to release");
        }
        {
            UseRig r;
            r.Held(EnchantedUseItem(10, 35, 3), "minecraft:crossbow");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            for (int tick = 0; tick < 5; ++tick)
                r.Frame(false);
            t.Check(
                r.interactionPlayer.usingItem && r.starts == 1 && r.attempts == 1,
                "Quick Charge III starts one crossbow use and remains active before its duration elapses");
            r.Held(EnchantedUseItem(10, 35, 5), "minecraft:crossbow");
            r.Frame(false);
            t.Check(r.interactionPlayer.usingItem,
                    "an enchantment update does not replace the duration captured for an already active use");
            for (int tick = 0; tick < 10; ++tick)
                r.Frame(false);
            t.Check(
                r.decoded && !r.interactionPlayer.usingItem && r.releases == 0 && r.attempts == 1,
                "crossbow timer completion stops local use without inventing a release or second transaction");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame(false);
            t.Equal(r.releases, 0,
                    "releasing after timed completion cannot duplicate completion as a release");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            r.Frame(false);
            r.Frame(false);
            r.Frame(false);
            t.Check(!r.interactionPlayer.usingItem && r.attempts == 2 && r.starts == 2,
                    "the next use observes updated Quick Charge V and completes its zero-duration use");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame(false);
            r.Held(EnchantedUseItem(10, 35, 6), "minecraft:crossbow");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            for (int tick = 0; tick < 15; ++tick)
                r.Frame(false);
            t.Check(r.interactionPlayer.usingItem && r.starts == 3,
                    "a negative native Quick Charge duration is retained instead of wrapping or expiring");
            r.input.OnMouseUp(Mouse::Right);
            r.Frame(false);
            t.Check(!r.interactionPlayer.usingItem && r.releases == 1,
                    "manual release still cancels a retained negative-duration use exactly once");
        }
        {
            for (const auto& [id, name, duration] : {std::tuple{int16_t{15}, "minecraft:ender_pearl", 20},
                                                     std::tuple{int16_t{16}, "minecraft:wind_charge", 10}}) {
                UseRig r;
                auto stack = EnchantedUseItem(id, 0, 0);
                stack.count = 3;
                r.Held(stack, name);
                r.input.OnMouseDown(Mouse::Right);
                r.Frame();
                t.Check(r.attempts == 1 && !r.interactionPlayer.usingItem && r.starts == 0 &&
                            r.session.GetInventory().hotbar[0].count == 2 &&
                            r.session.ItemCooldownTicks(name) == duration,
                        "a thrown item predicts consumption/cooldown without entering timed use");
                for (int tick = 1; tick < duration; ++tick) {
                    interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                    r.Frame();
                }
                t.Check(
                    r.session.GetInventory().hotbar[0].count == 2 && r.session.ItemCooldownTicks(name) == 1 &&
                        r.starts == 0,
                    "retained held-throw attempts cannot consume another item while cooldown remains active");
                interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                r.Frame();
                t.Check(r.session.GetInventory().hotbar[0].count == 1 &&
                            r.session.ItemCooldownTicks(name) == duration,
                        "continued held use throws again after the locally predicted cooldown expires");
                for (int tick = 0; tick < duration; ++tick) {
                    interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                    r.Frame();
                }
                t.Check(r.session.GetInventory().hotbar[0].Empty() && r.session.ItemCooldownTicks(name) == 0,
                        "last-item throwing empties the stack and does not create a post-use cooldown");
                const int attempts = r.attempts;
                for (int tick = 0; tick < 5; ++tick) {
                    interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                    r.Frame();
                }
                t.Check(
                    r.attempts == attempts && r.releases == 0,
                    "an empty thrown stack clears the retained intention without creating a release transaction");
            }
        }
        {
            for (bool eventFirst : {false, true}) {
                UseRig r;
                r.Held(EnchantedUseItem(10, 0, 0), "minecraft:crossbow");
                r.input.OnMouseDown(Mouse::Right);
                r.Frame();
                r.Frame(false);
                t.Check(r.attempts == 1 && r.starts == 1 && r.interactionPlayer.usingItem,
                        "an uncharged crossbow starts one active loading use");
                proto::EntityEventPacket complete;
                complete.runtimeEntityId = 7;
                complete.eventId = proto::EntityEventPacketEventId::ChargedItem;
                const auto finished = [&] {
                    r.session.InjectIncoming(complete.kId, net::Encode(complete));
                };
                if (eventFirst) {
                    finished();
                    r.Frame(false);
                    r.Held(ChargedCrossbow(), "minecraft:crossbow");
                } else {
                    r.Held(ChargedCrossbow(), "minecraft:crossbow");
                    r.Frame(false);
                    finished();
                }
                r.Frame(false);
                t.Check(
                    r.interactionPlayer.usingItem && r.releases == 0,
                    "charge-finish cancels retained input without fabricating a release or cancelling the active timer");
                for (int tick = 0; tick < 35; ++tick) {
                    interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                    r.Frame();
                }
                t.Check(
                    r.decoded && r.attempts == 1 && r.starts == 1 && r.releases == 0 &&
                        !r.interactionPlayer.usingItem && !r.session.TakeChargedItemUseReset(),
                    "charged-item event and NBT in either order prevent same-press crossbow auto-fire after completion");
                r.input.OnMouseUp(Mouse::Right);
                r.Frame();
                r.input.OnMouseDown(Mouse::Right);
                r.Frame();
                t.Check(r.attempts == 2 && r.starts == 1 && !r.interactionPlayer.usingItem,
                        "a fresh press fires the loaded crossbow without starting another charge");
                for (int tick = 0; tick < 8; ++tick) {
                    interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
                    r.Frame();
                }
                t.Check(
                    r.attempts == 2 && r.releases == 0,
                    "the completed charge latch cannot restart loaded firing after physical release and a fresh press");
            }
        }
        {
            UseRig r;
            auto apple = EnchantedUseItem(13, 0, 0);
            apple.count = 3;
            r.Held(apple, "minecraft:apple");
            r.input.OnMouseDown(Mouse::Right);
            r.Frame();
            apple.count = 2;
            apple.metadata = 7;
            r.Held(apple, "minecraft:apple");
            r.hudState.hotbar[0].aux = 7;
            r.hudState.food = 20;
            r.Frame(false);
            t.Check(
                r.interactionPlayer.usingItem && r.attempts == 1 && r.releases == 0 &&
                    MovementProtocolTestAccess::ItemSlow(r.player),
                "nonempty count, aux and hunger changes preserve active food use and its movement slowdown");
            r.hudState.hotbar[1] = r.hudState.hotbar[0];
            r.Press(static_cast<Action>(static_cast<int>(Action::Hotbar1) + 1));
            FrameContext hotbarFrame;
            hotbarFrame.live = &r.session;
            interaction::InteractionTestAccess::Hotbar(r.interactionPlayer, hotbarFrame);
            t.Check(
                !r.interactionPlayer.usingItem && r.releases == 0 && r.hudState.selectedSlot == 1 &&
                    !MovementProtocolTestAccess::ItemSlow(r.player),
                "changing slots cancels the old use locally without releasing a weapon or sending a consume");
            r.Frame(false);
            t.Check(r.attempts == 1 && r.releases == 0,
                    "a held key cannot reuse an old use timer after selection changes");
        }
        {
            UseRig r;
            r.Held(EnchantedUseItem(12, 30, 0), "minecraft:trident");
            r.input.OnMouseDown(Mouse::Right);
            MovementProtocolTestAccess::ReplayTransport(r.session, false);
            r.Frame();
            t.Check(!r.interactionPlayer.usingItem, "a failed air-use send does not start local held use");
            MovementProtocolTestAccess::ReplayTransport(r.session, true);
            r.Frame(false);
            t.Check(r.decoded && r.starts == 0 && r.attempts == 1,
                    "a failed air-use send cannot leak StartUsingItem into a later movement packet");
        }
    }
}
