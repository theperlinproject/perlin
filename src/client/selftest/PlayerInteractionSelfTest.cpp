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

namespace perlin::interaction {
    void InteractionTestAccess::Hotbar(Player& player, FrameContext& frame) {
        player.UpdateHotbar(frame);
    }

    void InteractionTestAccess::BlockUse(Player& player, FrameContext& frame, const View& view,
                                         const ui::HudItem& held) {
        player.view = view;
        player.mining.useClock += frame.dt;
        player.UpdateBlockUse(frame, held, false);
    }

    void InteractionTestAccess::BreakTick(Player& player, FrameContext& frame, const ui::HudItem& held) {
        player.mining.breakClock += 0.05;
        player.UpdateBlockBreaking(frame, held, false);
    }

    void InteractionTestAccess::ReadyUseRepeat(Player& player) {
        player.mining.useClock = 0.2;
        player.lastUseSent = {};
    }
}
namespace perlin::selftest {
    InteractionRig::InteractionRig()
        : director{audio::AudioDirector::Deps{options,
                                              sounds,
                                              engine,
                                              camera,
                                              player,
                                              hudState,
                                              selftest::G().blockPalette,
                                              [](const GameSession::SoundRequest&) {},
                                              [] {
                                                  return std::string();
                                              },
                                              [] {
                                                  return std::vector<std::string>{};
                                              },
                                              [] {
                                                  return 0;
                                              },
                                              {}}},
          interactionPlayer{
              interaction::Player::Deps{options,
                                        selftest::G().blockPalette,
                                        selftest::G().serverBlocks,
                                        input,
                                        inputManager,
                                        camera,
                                        player,
                                        hudState,
                                        entityRenderer,
                                        handRenderer,
                                        sounds,
                                        director,
                                        particles,
                                        levelRenderer,
                                        weather,
                                        rain,
                                        previousRain,
                                        previewSlot,
                                        [this] {
                                            return replaying;
                                        },
                                        [this](abi::InteractKind kind, int, int, int, int, uint64_t) {
                                            modInteractions.push_back(kind);
                                            return modConsumes;
                                        },
                                        [this] {
                                            vibrations++;
                                        }}} {}
    interaction::View InteractionRig::View(bool preview) {
        interaction::View v;
        v.previewLevel = &previewLevel;
        v.entities = &entities;
        v.preview = preview;
        return v;
    }

    void InteractionRig::Press(Action action) {
        std::bitset<kActionCount> bits;
        bits.set(static_cast<size_t>(action));
        tick += 2;
        inputManager.SetControlTick(tick);
        inputManager.SetControlActions(bits, tick + 1);
        inputManager.Poll();
    }

    void InteractionRig::Idle() {
        tick += 2;
        inputManager.SetControlTick(tick);
        inputManager.SetControlActions({}, tick);
        inputManager.Poll();
    }

    void InteractionRig::Update(GameSession* live, bool preview) {
        FrameContext f;
        f.live = live;
        interactionPlayer.UpdateGameInput(f, View(preview));
    }
    int PlayerInteraction() {
        Checker t("player_interaction_test");

        {
            InteractionRig r;
            const bool shown = r.options.showHud;
            r.Press(Action::ToggleHud);
            r.Update(nullptr);
            t.Check(r.options.showHud != shown, "the hud toggle works even while input is not captured");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(false);
            r.Press(Action::Hotbar1);
            r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
            r.Update(nullptr, true);
            t.Check(r.interactionPlayer.aimHit.kind == AimHit::Kind::None, "uncaptured input clears the aim");
            t.Equal(r.hudState.selectedSlot, 0, "uncaptured input ignores hotbar keys");
            t.Check(!r.interactionPlayer.localCrack.active, "uncaptured input stops local cracking");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(true);
            r.replaying = true;
            r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
            r.Press(Action::Hotbar1);
            r.Update(nullptr, true);
            t.Check(r.interactionPlayer.aimHit.kind == AimHit::Kind::None,
                    "replay playback suppresses gameplay input");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(true);
            r.Update(nullptr, false);
            t.Equal(r.hudState.selectedSlot, 0, "no session and no preview leaves the slot alone");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(true);
            r.Press(Action::Hotbar1);
            r.Press(static_cast<Action>(static_cast<int>(Action::Hotbar1) + 4));
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 4, "pressing hotbar 5 selects slot 4");
            t.Equal(r.previewSlot, 4, "preview mode records the selected slot");
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 4, "selection persists without input");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(true);
            r.hudState.selectedSlot = 0;
            r.input.OnMouseWheel(1.0f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 8, "scrolling up from the first slot wraps to the last");
            r.input.OnMouseWheel(-1.0f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 0, "scrolling down moves to the next slot and wraps");
            r.input.OnMouseWheel(-3.0f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 3, "several wheel notches in one frame advance several slots");
        }
        {
            InteractionRig r;
            r.input.SetCaptured(true);
            r.input.OnMouseWheel(0.75f);
            r.Idle();
            r.Update(nullptr, true);
            r.options.mouseWheelHotbar = false;
            r.input.OnMouseWheel(-3.0f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 0, "disabled physical wheel does not select hotbar");
            t.Check(r.inputManager.Scroll() == -3.0f, "menu scroll remains available");
            r.input.OnMouseWheel(-1.0f, false);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 1, "controller and touch wheel still select hotbar");
            r.Press(static_cast<Action>(static_cast<int>(Action::Hotbar1) + 3));
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 3, "number key works with mouse wheel disabled");
            r.options.mouseWheelHotbar = true;
            r.input.OnMouseWheel(-0.5f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 3, "reenabling does not replay old fractional wheel");
            r.input.OnMouseWheel(-0.5f);
            r.Idle();
            r.Update(nullptr, true);
            t.Equal(r.hudState.selectedSlot, 4, "reenabled wheel accumulates new fractional notches");
        }
        {
            InteractionRig r;
            const uint32_t before = r.interactionPlayer.selfSwing;
            r.interactionPlayer.SwingHand();
            t.Equal(r.interactionPlayer.selfSwing, before + 1, "swinging increments the swing counter");
        }
        {
            InteractionRig r;
            r.interactionPlayer.StopBreaking(nullptr);
            t.Check(!r.interactionPlayer.localCrack.active, "stopping with nothing mined is harmless");
            r.interactionPlayer.localCrack.active = true;
            r.interactionPlayer.StopBreaking(nullptr);
            t.Check(!r.interactionPlayer.localCrack.active, "stopping breaking clears the local crack");
        }
        {
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("held-breaking", 1, kBedrockProtocol);
            auto& palette = G().blockPalette;
            const bool sequential = palette.Sequential();
            palette.SetSequential(false);
            const auto registerBlock = [&](const char* name) {
                const int32_t hash = BlockPalette::HashState(name, {});
                palette.LearnName(hash, name);
                return palette.Intern(hash);
            };
            const uint16_t torch = registerBlock("minecraft:torch");
            const uint16_t stone = registerBlock("minecraft:stone");
            session.NetLevel().EnsureChunk(0, 0);
            for (int x : {2, 4, 8})
                session.NetLevel().SetBlock(x, 64, 2, torch);
            session.NetLevel().SetBlock(6, 64, 2, stone);
            const uint16_t dirt = registerBlock("minecraft:dirt");
            session.NetLevel().SetBlock(10, 64, 2, dirt);
            session.NetLevel().SetBlock(12, 64, 2, dirt);
            physics::State grounded;
            grounded.onGround = true;
            MovementProtocolTestAccess::Place(r.player, grounded);
            ui::HudItem held;
            FrameContext f;
            f.live = &session;
            r.Press(Action::Attack);
            const auto mine = [&](int x) {
                auto& aim = r.interactionPlayer.aimHit;
                aim.kind = AimHit::Kind::Block;
                aim.bx = x;
                aim.by = 64;
                aim.bz = 2;
                aim.face = 1;
                interaction::InteractionTestAccess::BreakTick(r.interactionPlayer, f, held);
                bool loaded = false;
                return session.NetLevel().GetBlock(x, 64, 2, loaded) == 0 && loaded;
            };
            t.Check(mine(2), "a torch breaks in a single Survival tick");
            t.Check(mine(4), "holding attack breaks the next one-tick block on the next tick");
            held.name = "minecraft:diamond_shovel";
            held.count = 1;
            held.enchants = {{15, 5}};
            t.Check(mine(10) && mine(12), "Efficiency V also chains successive one-tick Survival breaks");
            held = {};
            bool brokeStone = false;
            for (int tick = 0; tick < 300 && !brokeStone; ++tick)
                brokeStone = mine(6);
            t.Check(brokeStone, "the held attack finishes ordinary Survival mining");
            for (int tick = 0; tick < 4; ++tick)
                t.Check(!mine(8), "multi-tick Survival mining retains its post-break delay");
            palette.SetSequential(sequential);
        }
        {
            InteractionRig r;
            GameSession session;
            r.input.SetCaptured(true);
            r.hudState.mode = ui::GameMode::Creative;
            r.hudState.hotbar[0].name = "minecraft:apple";
            r.hudState.hotbar[0].count = 3;
            FrameContext f;
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(f.blockedFoodUse, "food cannot be eaten in creative mode");

            r.hudState.mode = ui::GameMode::Survival;
            r.hudState.food = 20;
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(f.blockedFoodUse, "food cannot be eaten while the hunger bar is full");

            r.hudState.food = 12;
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(!f.blockedFoodUse, "food can be eaten in survival mode");
            t.Check(!f.earlyItemUse && !r.interactionPlayer.usingItem,
                    "nothing is used while the use key is up");
            t.Check(r.modInteractions.empty(), "mods are not asked about an idle use key");

            r.hudState.hotbar[0].name = "minecraft:stone";
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(!f.blockedFoodUse, "non-food is never reported as blocked food");
        }
        {
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("eater", 1, kBedrockProtocol);
            std::vector<proto::InventoryTransactionPacket> sent;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::InventoryTransactionPacket::kId)
                    return;
                net::ReadStream in(body.data(), body.size());
                proto::InventoryTransactionPacket p;
                if (proto::Read(in, p))
                    sent.push_back(std::move(p));
            });
            const auto use = [&](size_t i) {
                return i < sent.size()
                           ? std::get_if<proto::TransactionUseItem>(&sent[i].transaction.transactionData)
                           : nullptr;
            };
            const auto release = [&](size_t i) {
                return i < sent.size() ? std::get_if<proto::TransactionTransactionDataCase2>(
                                             &sent[i].transaction.transactionData)
                                       : nullptr;
            };
            r.input.SetCaptured(true);
            r.hudState.mode = ui::GameMode::Survival;
            r.hudState.food = 12;
            r.hudState.hotbar[0].name = "minecraft:apple";
            r.hudState.hotbar[0].count = 3;

            r.Press(Action::Use);
            FrameContext f;
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(f.earlyItemUse && r.interactionPlayer.usingItem, "pressing use with food starts eating");
            t.Equal(sent.size(), size_t{1}, "starting to eat sends one transaction");
            const auto* start = use(0);
            t.Check(start && start->actionType == proto::TransactionUseItemActionType::ClickAir,
                    "eating starts with a click in the air");
            t.Check(start && start->triggerType == proto::TransactionUseItemTriggerType::Unknown,
                    "the click in the air leaves the trigger type unset");
            t.Check(start && start->clientPrediction == proto::TransactionUseItemClientPrediction::Failure,
                    "the click in the air leaves the client prediction unset");
            t.Check(start && start->face == 255 && start->hand == proto::TransactionUseItemHand::MainHand,
                    "the click in the air has no face and uses the main hand");

            r.Idle();
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(!r.interactionPlayer.usingItem, "letting go of use stops eating");
            t.Equal(sent.size(), size_t{2}, "letting go early sends one release");
            const auto* early = release(1);
            t.Check(early && early->actionType == proto::TransactionTransactionDataCase2ActionType::Release,
                    "letting go early releases the item instead of consuming it");

            sent.clear();
            r.hudState.mode = ui::GameMode::Creative;
            r.hudState.food = 20;
            r.hudState.hotbar[0].name = "minecraft:potion";
            r.hudState.hotbar[0].count = 1;
            r.Press(Action::Use);
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(!f.blockedFoodUse && r.interactionPlayer.usingItem,
                    "Creative players can drink a potion at full hunger");
            t.Check(use(0) && use(0)->actionType == proto::TransactionUseItemActionType::ClickAir,
                    "starting a Creative potion sends an air-use transaction");
            r.Idle();
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);

            sent.clear();
            const float eye[3] = {1, 2, 3};
            session.SetUseOffhand(true);
            session.Actions().SendUseItemInAir(eye, true);
            session.Actions().SendReleaseItem(eye);
            t.Check(use(0) && use(0)->hotbarSlot == 0 &&
                        use(0)->hand == proto::TransactionUseItemHand::OffHand,
                    "an off-hand click in the air reports hotbar slot 0");
            t.Check(release(1) && release(1)->hotbarSlot == 0 && release(1)->hand == 1 &&
                        release(1)->actionType == proto::TransactionTransactionDataCase2ActionType::Release,
                    "an off-hand release reports hotbar slot 0 and never consumes");
            t.Check(use(0) && use(0)->playerPos.x == 1 && use(0)->playerPos.y == 2 &&
                        use(0)->playerPos.z == 3,
                    "before any movement input the given position is used");
            session.SetSentTap({});
        }
        {
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("cooldown-eater", 1, kBedrockProtocol);
            proto::ItemRegistryPacket registry;
            registry.itemstates.push_back(CooldownItem("minecraft:apple", 5, "test:food"));
            session.InjectIncoming(registry.kId, net::Encode(registry));
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = 0;
            slot.item.networkId = 5;
            slot.item.count = 3;
            session.InjectIncoming(slot.kId, net::Encode(slot));
            proto::ClientStartItemCooldownPacket cooldown{"test:food", 2};
            session.InjectIncoming(cooldown.kId, net::Encode(cooldown));
            int sent = 0;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>&) {
                if (id == proto::InventoryTransactionPacket::kId)
                    ++sent;
            });
            r.input.SetCaptured(true);
            r.hudState.mode = ui::GameMode::Survival;
            r.hudState.food = 12;
            r.hudState.hotbar[0].name = "minecraft:apple";
            r.hudState.hotbar[0].count = 3;
            r.Press(Action::Use);
            FrameContext f;
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(f.earlyItemUse && !r.interactionPlayer.usingItem,
                    "a received food cooldown sends the use attempt without starting local eating");
            r.interactionPlayer.UpdateGameInput(f, r.View(false));
            t.Equal(sent, 1, "a cooldown-blocked early use is not sent a second time in block-use input");
            r.Idle();
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Equal(sent, 1, "releasing a cooldown-blocked use does not release an unstarted item action");
            session.TickItemCooldowns();
            session.TickItemCooldowns();
            r.Press(Action::Use);
            f = FrameContext{};
            f.live = &session;
            r.interactionPlayer.UpdateEatingAndDrinking(f, session);
            t.Check(f.earlyItemUse && r.interactionPlayer.usingItem,
                    "local eating starts again after the server cooldown expires");
            t.Equal(sent, 2, "the next use after cooldown sends one new attempt");
            session.SetSentTap({});
        }
        {
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("held-food", 7, 2193);
            MovementProtocolTestAccess::Initialize(session);
            MovementProtocolTestAccess::SettleColumn(session, 0, 0);
            session.SetPose(0.5f, 64, 0.5f, 0, 0);
            r.player.ReplayPlace(0.5, 64, 0.5);
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry definition;
            definition.name = "minecraft:golden_apple";
            definition.runtimeId = 45;
            registry.itemstates.push_back(definition);
            session.InjectIncoming(registry.kId, net::Encode(registry));
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = 0;
            slot.item.networkId = 45;
            slot.item.count = 3;
            session.InjectIncoming(slot.kId, net::Encode(slot));
            r.hudState.hotbar[0].name = "minecraft:golden_apple";
            r.hudState.hotbar[0].count = 3;
            r.hudState.mode = ui::GameMode::Survival;
            r.hudState.food = 20;
            r.input.SetCaptured(true);
            r.input.OnMouseDown(Mouse::Right);
            struct Air final : physics::World {
                physics::BlockShape Query(int, int, int) const override {
                    return {};
                }
            } air;
            int airUses = 0, releases = 0, legacyConsumes = 0;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::InventoryTransactionPacket::kId)
                    return;
                net::ReadStream stream(body.data(), body.size());
                proto::InventoryTransactionPacket packet;
                if (!proto::Read(stream, packet))
                    return;
                if (const auto* use =
                        std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                    airUses += use->actionType == proto::TransactionUseItemActionType::ClickAir;
                if (const auto* release = std::get_if<proto::TransactionTransactionDataCase2>(
                        &packet.transaction.transactionData)) {
                    releases +=
                        release->actionType == proto::TransactionTransactionDataCase2ActionType::Release;
                    legacyConsumes +=
                        release->actionType == proto::TransactionTransactionDataCase2ActionType::Consume;
                }
            });
            const auto frame = [&] {
                r.inputManager.Poll();
                FrameContext context;
                context.live = &session;
                context.dt = 0.05f;
                r.interactionPlayer.UpdateEatingAndDrinking(context, session);
                MovementProtocolTestAccess::Tick(r.player, session, r.inputManager, r.camera, air);
                interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false),
                                                             r.hudState.hotbar[0]);
            };
            for (int tick = 0; tick < 32; ++tick)
                frame();
            t.Check(
                airUses == 1 && releases == 0 && r.interactionPlayer.usingItem,
                "held golden apple at full hunger starts once without repeated air-use attempts during eating");
            frame();
            t.Check(airUses == 2 || !r.interactionPlayer.usingItem,
                    "a golden apple finishes after exactly 32 ticks of use, not 33");
            for (int tick = 0; tick < 8; ++tick)
                frame();
            t.Check(airUses == 2 && r.interactionPlayer.usingItem,
                    "held food can restart through ordinary air use after the first timer completes");
            t.Equal(legacyConsumes, 0,
                    "client food continuation does not invent the server-only legacy Consume transaction");
            r.input.OnMouseUp(Mouse::Right);
            frame();
            t.Check(releases == 1 && !r.interactionPlayer.usingItem,
                    "releasing during the restarted use sends one cancellation and stops local use");
            frame();
            t.Check(airUses == 2 && releases == 1,
                    "an idle frame cannot restart eating or duplicate its release");
            session.SetSentTap({});
        }
        CheckHeldItemUse(t);
        {
            // The backend can repeat a button-down notification while that
            // button is already held. It must not become a second press or a
            // second placement on the next render frame.
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("single-placement", 1, kBedrockProtocol);
            auto& palette = G().blockPalette;
            const bool sequential = palette.Sequential();
            palette.SetSequential(false);
            const int32_t stoneHash = BlockPalette::HashState("minecraft:stone", {});
            palette.LearnName(stoneHash, "minecraft:stone");
            const uint16_t stone = palette.Intern(stoneHash);
            session.NetLevel().EnsureChunk(0, 0);
            for (int x : {2, 4, 6})
                session.NetLevel().SetBlock(x, 64, 2, stone);
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry definition;
            definition.name = "minecraft:stone";
            definition.runtimeId = 55;
            registry.itemstates.push_back(definition);
            session.InjectIncoming(registry.kId, net::Encode(registry));
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = 0;
            slot.item.networkId = 55;
            slot.item.count = 64;
            slot.item.blockRuntimeId = static_cast<uint32_t>(stoneHash);
            session.InjectIncoming(slot.kId, net::Encode(slot));
            r.hudState.hotbar[0].name = "minecraft:stone";
            r.hudState.hotbar[0].count = 64;
            r.hudState.hotbar[0].blockRuntimeId = static_cast<uint32_t>(stoneHash);
            std::vector<proto::TransactionUseItem> placements;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::InventoryTransactionPacket::kId)
                    return;
                net::ReadStream stream(body.data(), body.size());
                proto::InventoryTransactionPacket packet;
                if (proto::Read(stream, packet))
                    if (const auto* use =
                            std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                        placements.push_back(*use);
            });
            const auto frame = [&](int x) {
                r.inputManager.Poll();
                r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
                r.interactionPlayer.aimHit.bx = x;
                r.interactionPlayer.aimHit.by = 64;
                r.interactionPlayer.aimHit.bz = 2;
                r.interactionPlayer.aimHit.face = 1;
                r.interactionPlayer.aimHit.point = {x + 0.5, 65, 2.5};
                FrameContext context;
                context.live = &session;
                interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false),
                                                             r.hudState.hotbar[0]);
            };
            r.input.SetCaptured(true);
            r.input.OnMouseDown(Mouse::Right);
            frame(2);
            t.Check(placements.size() == 1 &&
                        placements[0].triggerType == proto::TransactionUseItemTriggerType::PlayerInput &&
                        session.GetInventory().hotbar[0].count == 63,
                    "one right-button press emits one placement and predicts one item decrement");
            r.input.OnMouseDown(Mouse::Right);
            frame(4);
            t.Check(placements.size() == 1 && session.GetInventory().hotbar[0].count == 63,
                    "duplicate down notification while held cannot place a second block");
            r.input.OnMouseUp(Mouse::Right);
            frame(4);
            t.Equal(placements.size(), size_t{1}, "releasing the button never places a block");
            r.input.OnMouseDown(Mouse::Right);
            frame(6);
            t.Check(placements.size() == 2 && session.GetInventory().hotbar[0].count == 62,
                    "a genuine second press remains responsive without a blanket click cooldown");
            r.input.OnMouseUp(Mouse::Right);
            frame(6);
            const int32_t chestHash = BlockPalette::HashState("minecraft:chest", {});
            palette.LearnName(chestHash, "minecraft:chest");
            session.NetLevel().SetBlock(8, 64, 2, palette.Intern(chestHash));
            definition.name = "minecraft:bow";
            definition.runtimeId = 56;
            registry.itemstates.push_back(definition);
            session.InjectIncoming(registry.kId, net::Encode(registry));
            slot.item.networkId = 56;
            slot.item.count = 1;
            slot.item.blockRuntimeId = 0;
            session.InjectIncoming(slot.kId, net::Encode(slot));
            r.hudState.hotbar[0].name = "minecraft:bow";
            r.hudState.hotbar[0].count = 1;
            r.hudState.hotbar[0].blockRuntimeId = 0;
            r.hudState.mode = ui::GameMode::Survival;
            t.Check(!detail::HasAmmo(r.hudState, &session, "minecraft:bow"),
                    "the interaction fixture holds a bow with no ammunition");
            r.input.OnMouseDown(Mouse::Right);
            frame(8);
            t.Check(placements.size() == 3 && placements.back().blockPosition.x == 8 &&
                        placements.back().clientPrediction ==
                            proto::TransactionUseItemClientPrediction::Success,
                    "an empty bow can still interact with a chest before its own item-use checks");
            session.SetSentTap({});
            palette.SetSequential(sequential);
        }
        {
            InteractionRig r;
            GameSession session;
            session.BeginReplayMode("dropper", 1, kBedrockProtocol);
            std::vector<std::string> swings;
            bool dropSent = false;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                dropSent = dropSent || id == proto::ItemStackRequestPacket::kId ||
                           id == proto::InventoryTransactionPacket::kId;
                if (id != proto::AnimatePacket::kId)
                    return;
                net::ReadStream in(body.data(), body.size());
                proto::AnimatePacket p;
                if (proto::Read(in, p) && p.actionId == proto::AnimatePacketActionId::SwingArm)
                    swings.push_back(p.swingSource.value_or(std::string()));
            });
            const uint32_t before = r.interactionPlayer.selfSwing;
            r.interactionPlayer.DropSelected(session, false);
            t.Check(!dropSent && swings.empty(), "dropping from an empty slot neither drops nor swings");
            t.Equal(r.interactionPlayer.selfSwing, before, "dropping from an empty slot keeps the arm still");

            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = 0;
            slot.item.networkId = 5;
            slot.item.count = 3;
            session.InjectIncoming(proto::InventorySlotPacket::kId, net::Encode(slot));
            r.interactionPlayer.DropSelected(session, false);
            t.Check(dropSent, "dropping a held item sends the drop");
            t.Equal(r.interactionPlayer.selfSwing, before + 1, "dropping swings the local arm");
            t.Check(swings.size() == 1 && swings[0] == "dropitem", "dropping tells the server the arm swung");
            session.SetSentTap({});
        }
        return t.Finish();
    }
}
