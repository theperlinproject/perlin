#include "client/features/worldview/BlockOutline.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "InteractionFixture.hpp"
#include "ItemFixtures.hpp"
#include "MovementProtocolFixtures.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/multiplayer/CustomBlocks.hpp"
#include "client/systems/player/AmmoRules.hpp"
#include "client/systems/player/Targeting.hpp"
#include "client/systems/player/component/bedrock/interaction/PressAnswered.hpp"
#include "client/systems/player/component/bedrock/interaction/UseClock.hpp"
#include "network/Stream.hpp"
#include "network/Transport.hpp"
#include "world/level/block/BlockData.hpp"
#include "world/level/block/PlacementState.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <tuple>
#include <variant>

namespace perlin::interaction {
    void InteractionTestAccess::Hotbar(Player& player, FrameContext& frame) {
        player.UpdateHotbar(frame);
    }

    void InteractionTestAccess::BlockUse(Player& player, FrameContext& frame, const View& view) {
        player.view = view;
        player.ReadButtons(frame);
        player.PassTime(frame.dt);
        player.UpdateBlockUse(frame, false);
    }

    void InteractionTestAccess::BreakTick(Player& player, FrameContext& frame, const ui::HudItem& held,
                                          double elapsed) {
        player.ReadButtons(frame);
        player.PassTime(elapsed);
        player.UpdateBlockBreaking(frame, held, frame.live && frame.live->GameType() == 1);
    }

    bool InteractionTestAccess::CanEat(const Player& player, const GameSession& session,
                                       const std::string& name) {
        return player.CanEat(session, name);
    }

    bool InteractionTestAccess::PressAnswered(Player& player) {
        return player.player.Actor().all_of<interaction::PressAnswered>();
    }

    void InteractionTestAccess::ReadyUseRepeat(Player& player) {
        auto& clock = player.player.Actor().get_or_emplace<UseClock>();
        clock.sinceUse = UseClock::kRepeatSeconds;
        clock.nextAirUse = {};
    }
}
namespace perlin::test {
    InteractionRig::InteractionRig()
        : director{audio::AudioDirector::Deps{options,
                                              sounds,
                                              engine,
                                              camera,
                                              player,
                                              test::G().blockPalette,
                                              [](const session::SoundRequest&) {},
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
              interaction::Player::Deps{options, test::G().blockPalette, test::G().serverBlocks, input,
                                        inputManager, camera, player, entityRenderer, handRenderer, sounds,
                                        director, particles, levelRenderer, weather, rain, previousRain,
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
    void ReceiveGameMode(GameSession& session, ui::GameMode mode) {
        const proto::SetPlayerGameTypePacket packet{static_cast<proto::GameMode>(mode)};
        const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
        session.InjectIncoming(packet.kId, net::Encode(packet));
    }

    void ReceiveHunger(GameSession& session, float hunger) {
        proto::PlayerAttributesEntry entry;
        entry.name = "minecraft:player.hunger";
        entry.max = entry.defaultMax = entry.default_ = 20;
        entry.current = hunger;
        proto::UpdateAttributesPacket packet;
        packet.runtimeEntityId = session.Movement().RuntimeId();
        packet.attributes.push_back(std::move(entry));
        const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
        session.InjectIncoming(packet.kId, net::Encode(packet));
    }

    TEST(PlayerInteraction, HudToggleWorksUncaptured) {
        InteractionRig r;
        const bool shown = r.options.showHud;
        r.Press(Action::ToggleHud);
        r.Update(nullptr);
        EXPECT_NE(r.options.showHud, shown) << "the hud toggle works even while input is not captured";
    }

    TEST(PlayerInteraction, UncapturedInputIsIgnored) {
        InteractionRig r;
        r.input.SetCaptured(false);
        r.Press(Action::Hotbar1);
        r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
        r.Update(nullptr, true);
        EXPECT_EQ(r.interactionPlayer.aimHit.kind, AimHit::Kind::None) << "uncaptured input clears the aim";
        EXPECT_EQ(r.player.Equipped().selected, 0) << "uncaptured input ignores hotbar keys";
        EXPECT_FALSE(r.interactionPlayer.localCrack.active) << "uncaptured input stops local cracking";
    }

    TEST(PlayerInteraction, ReplaySuppressesInput) {
        InteractionRig r;
        r.input.SetCaptured(true);
        r.replaying = true;
        r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
        r.Press(Action::Hotbar1);
        r.Update(nullptr, true);
        EXPECT_EQ(r.interactionPlayer.aimHit.kind, AimHit::Kind::None)
            << "replay playback suppresses gameplay input";
    }

    TEST(PlayerInteraction, NoSessionKeepsTheSlot) {
        InteractionRig r;
        r.input.SetCaptured(true);
        r.Update(nullptr, false);
        EXPECT_EQ(r.player.Equipped().selected, 0) << "no session and no preview leaves the slot alone";
    }

    TEST(PlayerInteraction, HotbarKeys) {
        InteractionRig r;
        r.input.SetCaptured(true);
        r.Press(Action::Hotbar1);
        r.Press(static_cast<Action>(static_cast<int>(Action::Hotbar1) + 4));
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 4) << "pressing hotbar 5 selects slot 4";
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 4) << "selection persists without input";
    }

    TEST(PlayerInteraction, WheelWraps) {
        InteractionRig r;
        r.input.SetCaptured(true);
        r.player.Equipped().selected = 0;
        r.input.OnMouseWheel(1.0f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 8) << "scrolling up from the first slot wraps to the last";
        r.input.OnMouseWheel(-1.0f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 0) << "scrolling down moves to the next slot and wraps";
        r.input.OnMouseWheel(-3.0f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 3)
            << "several wheel notches in one frame advance several slots";
    }

    TEST(PlayerInteraction, WheelCanBeDisabled) {
        InteractionRig r;
        r.input.SetCaptured(true);
        r.input.OnMouseWheel(0.75f);
        r.Idle();
        r.Update(nullptr, true);
        r.options.mouseWheelHotbar = false;
        r.input.OnMouseWheel(-3.0f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 0) << "disabled physical wheel does not select hotbar";
        EXPECT_EQ(r.inputManager.Scroll(), -3.0f) << "menu scroll remains available";
        r.input.OnMouseWheel(-1.0f, false);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 1) << "controller and touch wheel still select hotbar";
        r.Press(static_cast<Action>(static_cast<int>(Action::Hotbar1) + 3));
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 3) << "number key works with mouse wheel disabled";
        r.options.mouseWheelHotbar = true;
        r.input.OnMouseWheel(-0.5f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 3) << "reenabling does not replay old fractional wheel";
        r.input.OnMouseWheel(-0.5f);
        r.Idle();
        r.Update(nullptr, true);
        EXPECT_EQ(r.player.Equipped().selected, 4) << "reenabled wheel accumulates new fractional notches";
    }

    TEST(PlayerInteraction, SwingsAreCounted) {
        InteractionRig r;
        const uint32_t before = r.interactionPlayer.selfSwing;
        r.interactionPlayer.SwingHand();
        EXPECT_EQ(r.interactionPlayer.selfSwing, before + 1) << "swinging increments the swing counter";
    }

    TEST(PlayerInteraction, StoppingClearsTheCrack) {
        InteractionRig r;
        r.interactionPlayer.StopBreaking(nullptr);
        EXPECT_FALSE(r.interactionPlayer.localCrack.active) << "stopping with nothing mined is harmless";
        r.interactionPlayer.localCrack.active = true;
        r.interactionPlayer.StopBreaking(nullptr);
        EXPECT_FALSE(r.interactionPlayer.localCrack.active) << "stopping breaking clears the local crack";
    }

    TEST(PlayerInteraction, GatesAndDoorsMoveAtTheClick) {
        bedrock::GameSession session;
        session.BeginReplayMode("swing", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        auto& level = session.NetLevel();
        auto& registry = G().blockRegistry;
        level.EnsureChunk(0, 0);
        const auto state = [&](int y, const char* key) {
            return registry.StateInt(level.GetBlock(2, y, 3), key, -1);
        };
        const StateList shutGate{{"direction", 0}, {"in_wall_bit", false}, {"open_bit", false}};
        level.SetBlock(2, 64, 3, registry.Intern("minecraft:fence_gate", shutGate));
        session.Movement().SetPose(2.5f, 64, 1.5f, 180, 0);
        EXPECT_TRUE(session.bedrockPlayer.PredictSwing(2, 64, 3));
        EXPECT_EQ(state(64, "open_bit"), 1) << "a gate opens before the server answers";
        EXPECT_EQ(state(64, "direction"), 2) << "and never towards the player";
        EXPECT_TRUE(session.bedrockPlayer.PredictSwing(2, 64, 3));
        EXPECT_EQ(state(64, "open_bit"), 0);
        EXPECT_EQ(state(64, "direction"), 2);

        const auto half = [](bool upper) {
            return StateList{
                {"direction", 0}, {"door_hinge_bit", false}, {"open_bit", false}, {"upper_block_bit", upper}};
        };
        level.SetBlock(2, 70, 3, registry.Intern("minecraft:wooden_door", half(false)));
        level.SetBlock(2, 71, 3, registry.Intern("minecraft:wooden_door", half(true)));
        EXPECT_TRUE(session.bedrockPlayer.PredictSwing(2, 71, 3));
        EXPECT_EQ(state(70, "open_bit"), 1) << "the lower half of a door knows whether it is open";
        EXPECT_EQ(state(70, "direction"), 0) << "a door does not turn around";

        level.SetBlock(2, 74, 3, registry.Intern("minecraft:iron_door", half(false)));
        EXPECT_FALSE(session.bedrockPlayer.PredictSwing(2, 74, 3)) << "no hand opens iron";
    }

    TEST(PlayerInteraction, WaterStaysAroundAPlacedWeb) {
        LoadBlockData();
        bedrock::GameSession session;
        session.BeginReplayMode("wet-web", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        auto& level = session.NetLevel();
        auto& registry = G().blockRegistry;
        level.EnsureChunk(0, 0);
        const auto water = [&](int depth) {
            return registry.Intern("minecraft:flowing_water", {{"liquid_depth", depth}});
        };
        const uint16_t web = registry.Intern("minecraft:web");
        const auto place = [&](int y, uint16_t block, uint16_t over) {
            level.SetBlock(2, y, 3, over);
            EXPECT_TRUE(
                session.bedrockPlayer.PredictPlacement({.cell = {2, y, 3}, .blocks = {{{2, y, 3}, block}}}));
            return level.GetLiquid(2, y, 3);
        };
        EXPECT_EQ(place(64, web, water(0)), water(0));
        EXPECT_EQ(place(66, web, water(3)), 0) << "running water makes room";
        EXPECT_EQ(place(68, registry.Intern("minecraft:stone"), water(0)), 0) << "a full block leaves none";
        const auto alone = [&](const char* name) {
            return registry.Default(name).value_or(0);
        };
        EXPECT_EQ(place(70, alone("minecraft:oak_leaves"), water(0)), water(0)) << "leaves let water in";
        EXPECT_EQ(place(72, alone("minecraft:cauldron"), water(0)), 0) << "a cauldron does not";
        EXPECT_TRUE(session.bedrockPlayer.ConfirmPlace(2, 64, 3, session.Palette().RuntimeId(0)));
        EXPECT_EQ(level.GetLiquid(2, 64, 3), 0) << "a refused web takes its water along";
    }

    TEST(PlayerInteraction, ARecordingHoldsThePlacedBlock) {
        LoadBlockData();
        bedrock::GameSession session;
        session.BeginReplayMode("recorded-place", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        session.NetLevel().EnsureChunk(0, 0);
        const uint16_t stone = G().blockRegistry.Intern("minecraft:stone");
        std::vector<proto::UpdateBlockPacket> recorded;
        session.Observers().SetRecordTap([&](int source, uint32_t id, const std::vector<uint8_t>& body) {
            EXPECT_EQ(source, recording::Injected);
            ASSERT_EQ(id, proto::UpdateBlockPacket::kId);
            net::ReadStream stream(body.data(), body.size());
            EXPECT_TRUE(proto::Read(stream, recorded.emplace_back()));
        });
        EXPECT_TRUE(
            session.bedrockPlayer.PredictPlacement({.cell = {2, 64, 3}, .blocks = {{{2, 64, 3}, stone}}}));
        session.Observers().SetRecordTap({});
        ASSERT_EQ(recorded.size(), 1u) << "before any answer of the server";
        EXPECT_EQ(recorded[0].position.x, 2);
        EXPECT_EQ(static_cast<int32_t>(recorded[0].blockRuntimeId), session.Palette().RuntimeId(stone));
    }

    // Servers may tell only what became of the block. Water that stays in its own layer is a ghost later.
    TEST(PlayerInteraction, WaterFollowsTheBlockOfItsCell) {
        LoadBlockData();
        bedrock::GameSession session;
        session.BeginReplayMode("wet-cell", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        auto& palette = G().blockPalette;
        const bool sequential = palette.Sequential();
        palette.SetSequential(false);
        auto& level = session.NetLevel();
        level.EnsureChunk(0, 0);
        const StateList full{{"liquid_depth", int32_t{0}}};
        const int32_t waterHash = BlockNetworkHash("minecraft:water", full);
        G().blockRegistry.LearnName(waterHash, "minecraft:water");
        G().blockRegistry.LearnState(waterHash, "minecraft:water", full);
        const uint16_t water = palette.InternRuntime(waterHash);
        const int32_t air = palette.RuntimeId(0);
        const int32_t stone = BlockNetworkHash("minecraft:stone", {});
        G().blockRegistry.LearnName(stone, "minecraft:stone");
        const uint16_t web = G().blockRegistry.Intern("minecraft:web");
        const auto hear = [&](int32_t block) {
            proto::UpdateBlockPacket update;
            update.position = {2, 64, 3};
            update.blockRuntimeId = static_cast<uint32_t>(block);
            session.InjectIncoming(update.kId, net::Encode(update));
            MovementProtocolTestAccess::FinishBlockUpdates(session);
            return std::pair(level.GetBlock(2, 64, 3), level.GetLiquid(2, 64, 3));
        };
        const auto soak = [&] {
            level.SetBlock(2, 64, 3, web);
            level.SetLiquid(2, 64, 3, water);
        };
        const uint16_t dry = 0;
        ASSERT_NE(water, dry);
        soak();
        EXPECT_EQ(hear(waterHash), std::pair(water, dry)) << "the web broke and its water is the block now";
        EXPECT_EQ(hear(air), std::pair(dry, dry)) << "a bucket takes it, and nothing is left";
        soak();
        EXPECT_EQ(hear(air), std::pair(water, dry)) << "without the web, its water remains";
        EXPECT_EQ(hear(air), std::pair(dry, dry)) << "and can be taken as well";
        soak();
        EXPECT_EQ(hear(stone).second, dry) << "a full block leaves no room for water";
        palette.SetSequential(sequential);
    }

    // A player who holds an item and clicks blocks in an empty level.
    struct Builder {
        InteractionRig rig;
        bedrock::GameSession session;
        Level& level = session.NetLevel();
        BlockRegistry& registry = G().blockRegistry;

        explicit Builder(const char* name) {
            LoadBlockData();
            session.BeginReplayMode(name, 7, kBedrockProtocol);
            MovementProtocolTestAccess::Initialize(session);
            level.EnsureChunk(0, 0);
            level.EnsureChunk(-1, 0);
            level.EnsureChunk(0, -1);
            level.EnsureChunk(-1, -1);
            session.Movement().SetPose(2.5f, 66, 0.5f, 0, 0);
            rig.input.SetCaptured(true);
        }

        uint16_t Block(const std::string& name, const StateList& states = {}) const {
            const auto base = registry.Default(name);
            EXPECT_TRUE(base) << name;
            StateList all = registry.States(base.value_or(0));
            for (auto& [key, value] : all)
                for (const auto& [wanted, to] : states)
                    if (key == wanted)
                        value = std::holds_alternative<std::string>(to)
                                    ? to
                                    : NumberLike(value, StateNumber(to).value_or(0));
            return registry.Intern(name, all);
        }

        void Hold(const std::string& name, int count, std::initializer_list<std::string> others = {}) {
            proto::ItemRegistryPacket items;
            proto::ItemstatesEntry item;
            item.name = name;
            item.runtimeId = 55;
            items.itemstates.push_back(item);
            for (const auto& other : others) {
                ++item.runtimeId;
                item.name = other;
                items.itemstates.push_back(item);
            }
            session.InjectIncoming(items.kId, net::Encode(items));
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.item.networkId = 55;
            slot.item.count = static_cast<uint16_t>(count);
            session.InjectIncoming(slot.kId, net::Encode(slot));
            auto& held = rig.player.Equipped().hotbar[0];
            held = {};
            held.name = name;
            held.count = count;
        }

        int Count() const {
            return session.Carried().inventory.hotbar[0].count;
        }

        // The last click on a block as it went to the server.
        proto::InventoryTransactionPacket sentPacket;

        // Returns whether the client told the server that it placed something.
        bool Click(glm::ivec3 cell, int face, glm::dvec3 point) {
            std::optional<proto::TransactionUseItem> sent;
            session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                net::ReadStream stream(body.data(), body.size());
                proto::InventoryTransactionPacket packet;
                if (id == proto::InventoryTransactionPacket::kId && proto::Read(stream, packet))
                    if (const auto* use =
                            std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData);
                        use && use->actionType == proto::TransactionUseItemActionType::ClickBlock)
                        sentPacket = packet, sent = *use;
            });
            FrameContext context;
            context.live = &session;
            const auto frame = [&] {
                rig.inputManager.Poll();
                interaction::InteractionTestAccess::BlockUse(rig.interactionPlayer, context, rig.View(false));
            };
            rig.interactionPlayer.aimHit = {};
            rig.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
            rig.interactionPlayer.aimHit.bx = cell.x;
            rig.interactionPlayer.aimHit.by = cell.y;
            rig.interactionPlayer.aimHit.bz = cell.z;
            rig.interactionPlayer.aimHit.face = face;
            rig.interactionPlayer.aimHit.point = glm::dvec3(cell) + point;
            rig.input.OnMouseDown(Mouse::Right);
            frame();
            rig.input.OnMouseUp(Mouse::Right);
            frame();
            session.Observers().SetSentTap({});
            return sent && sent->clientPrediction == proto::TransactionUseItemClientPrediction::Success;
        }

        std::string At(glm::ivec3 cell) const {
            return Describe(level.GetBlock(cell.x, cell.y, cell.z));
        }

        std::string Describe(uint16_t block) const {
            std::string text = registry.Name(block);
            for (const auto& [key, value] : registry.States(block))
                text += " " + key + "=" + PlainStateText(value);
            return text;
        }
    };

    TEST(PlayerInteraction, BucketsArePouredAndFilled) {
        Builder b("buckets");
        const auto put = [&](glm::ivec3 cell, uint16_t block) {
            b.level.SetBlock(cell.x, cell.y, cell.z, block);
        };
        const auto hand = [&] {
            return b.session.Carried().inventory.hotbar[0].name;
        };
        const glm::dvec3 top{0.5, 1, 0.5};
        put({2, 64, 3}, b.Block("minecraft:stone"));
        b.Hold("minecraft:water_bucket", 1, {"minecraft:bucket"});
        EXPECT_TRUE(b.Click({2, 64, 3}, 1, top)) << "the client knows that the water goes there";
        EXPECT_EQ(b.sentPacket.transaction.actions.size(), 1u);
        EXPECT_EQ(hand(), "minecraft:bucket");

        put({2, 65, 3}, b.Block("minecraft:stone"));
        b.Hold("minecraft:lava_bucket", 1, {"minecraft:bucket"});
        EXPECT_FALSE(b.Click({2, 64, 3}, 1, top)) << "there is no room";
        EXPECT_EQ(hand(), "minecraft:lava_bucket");

        put({2, 68, 3}, b.Block("minecraft:water"));
        b.Hold("minecraft:bucket", 3, {"minecraft:water_bucket"});
        EXPECT_TRUE(b.Click({2, 68, 3}, 1, top));
        EXPECT_EQ(b.sentPacket.transaction.actions.size(), 2u);
        EXPECT_EQ(b.Count(), 2);
        EXPECT_EQ(b.session.Carried().inventory.hotbar[1].name, "minecraft:water_bucket");
        put({2, 68, 3}, b.Block("minecraft:flowing_water", {{"liquid_depth", 3}}));
        EXPECT_FALSE(b.Click({2, 68, 3}, 1, top)) << "running water fills no bucket";

        b.Hold("minecraft:milk_bucket", 1);
        EXPECT_FALSE(b.Click({2, 65, 3}, 1, top)) << "milk is only drunk";
    }

    TEST(PlayerInteraction, ServersHearOfFoodThatCannotBeEaten) {
        Builder b("menu-food");
        ReceiveHunger(b.session, 20);
        b.Hold("minecraft:cookie", 1);
        std::vector<proto::TransactionUseItemActionType> uses;
        b.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            net::ReadStream stream(body.data(), body.size());
            proto::InventoryTransactionPacket packet;
            if (id != proto::InventoryTransactionPacket::kId || !proto::Read(stream, packet))
                return;
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                uses.push_back(use->actionType);
        });
        FrameContext context;
        context.live = &b.session;
        b.rig.input.OnMouseDown(Mouse::Right);
        b.rig.inputManager.Poll();
        interaction::InteractionTestAccess::BlockUse(b.rig.interactionPlayer, context, b.rig.View(false));
        b.session.Observers().SetSentTap({});
        EXPECT_EQ(uses, std::vector{proto::TransactionUseItemActionType::ClickAir});
        EXPECT_FALSE(b.rig.interactionPlayer.ItemInUse()) << "a full player does not start to eat";
    }

    TEST(PlayerInteraction, PlacementsMatchTheServer) {
        std::ifstream clicks(PERLIN_SOURCE_DIR "/tests/bedrock/data/placements.txt");
        ASSERT_TRUE(clicks);
        constexpr glm::ivec3 kOrigin{0, 64, 0};
        Builder b("recorded-placements");
        PlacementClick click;
        std::string item, line;
        std::map<BlockCell, uint16_t> before, changed;
        int count = 0;
        const auto check = [&] {
            if (item.empty())
                return;
            ++count;
            for (const auto& [cell, block] : before)
                b.level.SetBlock(cell[0], cell[1], cell[2], block);
            const auto plan = PlanPlacement(b.registry, BlockOfItem(b.registry, "minecraft:" + item), click,
                                            bedrock::LevelForPlacing(b.level, 0));
            std::map<BlockCell, uint16_t> planned;
            for (const auto& [cell, block] : plan.blocks)
                if (block != b.level.GetBlock(cell[0], cell[1], cell[2]))
                    planned[cell] = block;
            const auto text = [&](const auto& blocks) {
                std::ostringstream all;
                for (const auto& [cell, block] : blocks)
                    all << "  " << cell[0] << ' ' << cell[1] - kOrigin.y << ' ' << cell[2] << ' '
                        << b.Describe(block) << '\n';
                return all.str();
            };
            EXPECT_EQ(text(planned), text(changed)) << item << " on face " << click.face << " of\n"
                                                    << text(before);
            for (const auto& [cell, block] : before)
                b.level.SetBlock(cell[0], cell[1], cell[2], 0);
        };
        while (std::getline(clicks, line)) {
            std::istringstream in(line);
            std::string kind;
            in >> kind;
            if (kind == "R") {
                check();
                before.clear();
                changed.clear();
                in >> item >> click.face >> click.cell[0] >> click.cell[1] >> click.cell[2] >> click.height >>
                    click.yaw >> click.feet[0] >> click.feet[1] >> click.feet[2] >> click.sneaking;
                click.cell[1] += kOrigin.y;
                click.feet[1] += kOrigin.y;
            } else if (kind == "B" || kind == "C") {
                BlockCell cell;
                std::string name, state;
                in >> cell[0] >> cell[1] >> cell[2] >> name;
                cell[1] += kOrigin.y;
                StateList states;
                while (in >> state) {
                    const auto [key, value] =
                        std::pair(state.substr(0, state.find('=')), state.substr(state.find('=') + 1));
                    int32_t number = 0;
                    const auto end = value.data() + value.size();
                    if (std::from_chars(value.data(), end, number).ptr == end)
                        states.emplace_back(key, number);
                    else
                        states.emplace_back(key, value);
                }
                (kind == "B" ? before : changed)[cell] = b.Block("minecraft:" + name, states);
            }
        }
        check();
        EXPECT_GT(count, 1000);
    }

    TEST(PlayerInteraction, TurnedBlocksAppearAtTheClick) {
        Builder b("turned-blocks");
        const auto number = [&](int y, const char* key) {
            return b.registry.StateInt(b.level.GetBlock(2, y, 3), key, -1);
        };
        b.level.SetBlock(2, 63, 3, b.Block("minecraft:stone"));

        b.Hold("minecraft:trapdoor", 2);
        EXPECT_TRUE(b.Click({2, 63, 3}, 2, {0.5, 0.9, 0}));
        const uint16_t trapdoor = b.level.GetBlock(2, 63, 2);
        EXPECT_EQ(b.registry.StateInt(trapdoor, "direction", -1), 3)
            << "a trapdoor hangs on the side it was placed from";
        EXPECT_EQ(b.registry.StateInt(trapdoor, "upside_down_bit", -1), 1)
            << "and in the half that was clicked";
        EXPECT_EQ(b.Count(), 1);

        b.Hold("minecraft:wooden_door", 2);
        EXPECT_TRUE(b.Click({2, 63, 3}, 1, {0.5, 1, 0.5}));
        EXPECT_EQ(number(64, "upper_block_bit"), 0);
        EXPECT_EQ(number(65, "upper_block_bit"), 1) << "a door brings its upper half";
    }

    TEST(PlayerInteraction, RefusedPlacementsLeaveNothingBehind) {
        Builder b("refused");
        b.level.SetBlock(2, 64, 3, b.Block("minecraft:stone"));
        b.level.SetBlock(5, 64, 3, b.Block("minecraft:glass"));
        const auto refuses = [&](const char* item, glm::ivec3 cell, int face, glm::dvec3 point) {
            constexpr glm::ivec3 kBeside[6] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                               {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const glm::ivec3 beside = cell + kBeside[face];
            const uint16_t before = b.level.GetBlock(beside.x, beside.y, beside.z);
            b.Hold(item, 1);
            EXPECT_FALSE(b.Click(cell, face, point)) << item;
            EXPECT_EQ(b.level.GetBlock(beside.x, beside.y, beside.z), before) << item;
            EXPECT_EQ(b.Count(), 1) << "the last " << item << " stays in the hand";
        };
        refuses("minecraft:ladder", {5, 64, 3}, 2, {0.5, 0.5, 0});
        refuses("minecraft:rail", {2, 64, 3}, 2, {0.5, 0.5, 0});
        refuses("minecraft:poppy", {2, 64, 3}, 1, {0.5, 1, 0.5});
        refuses("minecraft:wooden_door", {2, 64, 3}, 2, {0.5, 0.5, 0});
        b.level.SetBlock(2, 319, 3, b.Block("minecraft:stone"));
        refuses("minecraft:stone", {2, 319, 3}, 1, {0.5, 1, 0.5});

        b.Hold("minecraft:ladder", 3);
        EXPECT_TRUE(b.Click({2, 64, 3}, 3, {0.5, 0.5, 1}));
        const auto& change = b.sentPacket.transaction;
        ASSERT_EQ(change.actions.size(), 1) << "the server hears of the new count to correct it";
        EXPECT_EQ(change.actions[0].oldItem.count, 3);
        EXPECT_EQ(change.actions[0].newItem.count, 2);
        EXPECT_NE(change.legacy.legacyRequestId, 0);

        b.Hold("minecraft:ladder", 1);
        EXPECT_TRUE(b.Click({2, 64, 3}, 2, {0.5, 0.5, 0}));
        EXPECT_EQ(b.Count(), 0) << "the last one that fits is gone";
        EXPECT_TRUE(b.session.Carried().inventory.hotbar[0].Empty());
    }

    TEST(PlayerInteraction, NoBlockGoesIntoABody) {
        Builder b("bodies");
        b.level.SetBlock(2, 64, 3, b.Block("minecraft:stone"));
        const auto places = [&](const char* item, const char* type) {
            auto& body = b.rig.entities.emplace_back();
            body.runtimeId = 99;
            body.type = type;
            body.isItem = body.type == "minecraft:item";
            body.pos = {2.5, 65, 3.9};
            body.boxWidth = body.boxHeight = 0.5f;
            b.Hold(item, 4);
            const bool placed = b.Click({2, 64, 3}, 1, {0.5, 1, 0.1});
            b.rig.entities.clear();
            b.level.SetBlock(2, 65, 3, 0);
            EXPECT_EQ(b.Count(), placed ? 3 : 4);
            return placed;
        };
        EXPECT_FALSE(places("minecraft:stone", "minecraft:armor_stand"));
        EXPECT_FALSE(places("minecraft:stone", "minecraft:boat"));
        EXPECT_TRUE(places("minecraft:torch", "minecraft:armor_stand")) << "a torch has no body of its own";
        EXPECT_TRUE(places("minecraft:stone", "minecraft:item"));
        EXPECT_TRUE(places("minecraft:stone", "minecraft:arrow"));

        const auto placesOnTheSide = [&](const char* item) {
            auto& body = b.rig.entities.emplace_back();
            body.runtimeId = 99;
            body.type = "minecraft:armor_stand";
            body.pos = {2.5, 64, 2.5};
            body.boxWidth = 0.5f;
            body.boxHeight = 1.9f;
            b.Hold(item, 4);
            const bool placed = b.Click({2, 64, 3}, 2, {0.5, 0.5, 0});
            b.rig.entities.clear();
            b.level.SetBlock(2, 64, 2, 0);
            return placed;
        };
        EXPECT_FALSE(placesOnTheSide("minecraft:stone"));
        EXPECT_TRUE(placesOnTheSide("minecraft:oak_hanging_sign"));
    }

    TEST(PlayerInteraction, NeighboursChangeWithAPlacementAndBack) {
        Builder b("neighbours");
        const uint16_t alone = b.Block("minecraft:oak_fence");
        b.level.SetBlock(2, 64, 3, alone);
        b.Hold("minecraft:oak_fence", 2);
        EXPECT_TRUE(b.Click({2, 64, 3}, 2, {0.5, 0.5, 0}));
        EXPECT_EQ(b.registry.StateInt(b.level.GetBlock(2, 64, 3), "minecraft:connection_north", -1), 1);
        EXPECT_EQ(b.registry.StateInt(b.level.GetBlock(2, 64, 2), "minecraft:connection_south", -1), 1);

        b.level.SetBlock(5, 64, 3, b.Block("minecraft:oak_slab"));
        b.Hold("minecraft:oak_slab", 2);
        EXPECT_TRUE(b.Click({5, 64, 3}, 1, {0.5, 0.5, 0.5}));
        EXPECT_EQ(b.registry.Name(b.level.GetBlock(5, 64, 3)), "minecraft:oak_double_slab")
            << "a second slab fills the cell of the first";
        EXPECT_EQ(b.level.GetBlock(5, 65, 3), 0);
    }

    TEST(PlayerInteraction, TheUpperHalfOfADoorCannotOverlapAnEntity) {
        Builder b("upper-door-collision");
        b.level.SetBlock(2, 64, 3, b.Block("minecraft:stone"));
        auto& body = b.rig.entities.emplace_back();
        body.runtimeId = 99;
        body.type = "minecraft:armor_stand";
        body.pos = {2.5, 66, 3.5};
        body.boxWidth = body.boxHeight = 1.0f;
        b.Hold("minecraft:wooden_door", 2);

        EXPECT_FALSE(b.Click({2, 64, 3}, 1, {0.5, 1, 0.5}));
        EXPECT_EQ(b.level.GetBlock(2, 65, 3), 0);
        EXPECT_EQ(b.level.GetBlock(2, 66, 3), 0);
        EXPECT_EQ(b.Count(), 2);
        b.rig.entities.clear();
        EXPECT_TRUE(b.Click({2, 64, 3}, 1, {0.5, 1, 0.5}));
        EXPECT_EQ(b.Count(), 1);
    }

    TEST(PlayerInteraction, AdventureNeedsLeaveToPlace) {
        Builder b("adventure");
        ReceiveGameMode(b.session, ui::GameMode::Adventure);
        b.level.SetBlock(2, 64, 3, b.Block("minecraft:stone"));
        b.Hold("minecraft:oak_planks", 5);
        EXPECT_FALSE(b.Click({2, 64, 3}, 1, {0.5, 1, 0.5}));
        EXPECT_EQ(b.level.GetBlock(2, 65, 3), 0);
        EXPECT_EQ(b.Count(), 5);
        b.rig.player.Equipped().hotbar[0].canPlaceOn = {"stone"};
        EXPECT_TRUE(b.Click({2, 64, 3}, 1, {0.5, 1, 0.5}));
        EXPECT_EQ(b.registry.Name(b.level.GetBlock(2, 65, 3)), "minecraft:oak_planks");
    }

    TEST(PlayerInteraction, BlocksThatAnswerTheClick) {
        Builder b("answers");
        const auto takes = [&](const char* block, const StateList& states, const char* item, float yaw = 90) {
            const uint16_t id = b.Block(block, states);
            return blockuse::TakesUse(b.registry, id, item,
                                      BlockOfItem(b.registry, item) != BlockRegistry::kAir, yaw);
        };
        for (const char* block : {"minecraft:standing_sign", "minecraft:command_block",
                                  "minecraft:candle_cake", "minecraft:decorated_pot", "minecraft:flower_pot",
                                  "minecraft:cauldron", "minecraft:crafting_table"})
            EXPECT_TRUE(takes(block, {}, "minecraft:oak_log")) << block;
        for (const char* block :
             {"minecraft:bell", "minecraft:composter", "minecraft:jukebox", "minecraft:lectern",
              "minecraft:iron_trapdoor", "minecraft:campfire", "minecraft:bookshelf"})
            EXPECT_FALSE(takes(block, {}, "minecraft:oak_log")) << block;
        for (const char* item : {"minecraft:oak_leaves", "minecraft:poppy", "minecraft:pumpkin",
                                 "minecraft:sea_pickle", "minecraft:grass_block"})
            EXPECT_TRUE(takes("minecraft:composter", {}, item)) << item;
        for (const char* item : {"minecraft:chorus_flower", "minecraft:dirt_with_roots",
                                 "minecraft:muddy_mangrove_roots", "minecraft:grass_path"})
            EXPECT_FALSE(takes("minecraft:composter", {}, item)) << item;
        for (const auto& [attachment, direction, yaw, rings] : {std::tuple{"standing", 0, 10.0f, true},
                                                                {"standing", 0, 60.0f, false},
                                                                {"standing", 1, -60.0f, true},
                                                                {"standing", 3, 170.0f, false},
                                                                {"side", 0, -20.0f, false},
                                                                {"side", 1, -160.0f, true},
                                                                {"multiple", 2, 100.0f, true},
                                                                {"hanging", 1, 10.0f, true},
                                                                {"hanging", 1, 100.0f, true}})
            EXPECT_EQ(takes("minecraft:bell",
                            {{"attachment", std::string(attachment)}, {"direction", direction}},
                            "minecraft:oak_log", yaw),
                      rings)
                << attachment << direction << " " << yaw;
        EXPECT_FALSE(takes("minecraft:sweet_berry_bush", {}, "minecraft:oak_log"));
        EXPECT_TRUE(takes("minecraft:sweet_berry_bush", {{"growth", 3}}, "minecraft:oak_log"));
    }

    TEST(PlayerInteraction, BothHalvesOfADoorBreakTogether) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("door-halves", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        proto::SetPlayerGameTypePacket mode;
        mode.gamemode = static_cast<decltype(mode.gamemode)>(1);
        session.InjectIncoming(mode.kId, net::Encode(mode));
        auto& level = session.NetLevel();
        auto& registry = G().blockRegistry;
        level.EnsureChunk(0, 0);
        const auto half = [&](bool upper, bool open) {
            return registry.Intern("minecraft:wooden_door", {{"door_hinge_bit", false},
                                                             {"minecraft:cardinal_direction", "north"},
                                                             {"open_bit", open},
                                                             {"upper_block_bit", upper}});
        };
        const auto breaks = [&](int y) {
            level.SetBlock(2, 64, 3, half(false, true));
            level.SetBlock(2, 65, 3, half(true, false));
            FrameContext frame;
            frame.live = &session;
            auto& aim = r.interactionPlayer.aimHit;
            aim.kind = AimHit::Kind::Block;
            aim.bx = 2;
            aim.by = y;
            aim.bz = 3;
            r.Idle();
            r.Press(Action::Attack);
            interaction::InteractionTestAccess::BreakTick(r.interactionPlayer, frame, {}, 0.05);
            return level.GetBlock(2, 64, 3) == 0 && level.GetBlock(2, 65, 3) == 0;
        };
        EXPECT_TRUE(breaks(65)) << "no half stays in the way";
        proto::UpdateBlockPacket refused;
        refused.position = {2, 65, 3};
        refused.blockRuntimeId = static_cast<uint32_t>(session.Palette().RuntimeId(half(true, false)));
        session.InjectIncoming(refused.kId, net::Encode(refused));
        MovementProtocolTestAccess::FinishBlockUpdates(session);
        EXPECT_EQ(level.GetBlock(2, 64, 3), half(false, true))
            << "a refused break brings the other half back";
        EXPECT_TRUE(breaks(64));
    }

    TEST(PlayerInteraction, CreativeBreaking) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("creative-breaking", 7, kBedrockProtocol);
        MovementProtocolTestAccess::Initialize(session);
        proto::SetPlayerGameTypePacket mode;
        mode.gamemode = static_cast<decltype(mode.gamemode)>(1);
        session.InjectIncoming(mode.kId, net::Encode(mode));
        session.NetLevel().EnsureChunk(0, 0);
        session.NetLevel().SetBlock(2, 64, 3, G().blockRegistry.Intern("minecraft:stone"));
        int destroys = 0, predictions = 0;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            net::ReadStream stream(body.data(), body.size());
            if (id == proto::PlayerActionPacket::kId) {
                proto::PlayerActionPacket packet;
                EXPECT_TRUE(proto::Read(stream, packet)) << "decode creative player action";
                if (packet.action == proto::Action::CreativePlayerDestroyBlock) {
                    ++destroys;
                    EXPECT_EQ(packet.runtimeEntityId, 7)
                        << "creative destroy identifies the player, block and face";
                    EXPECT_EQ(packet.position.x, 2);
                    EXPECT_EQ(packet.position.y, 64);
                    EXPECT_EQ(packet.position.z, 3);
                    EXPECT_EQ(packet.face, 1);
                }
            } else if (id == proto::PlayerAuthInputPacket::kId) {
                proto::PlayerAuthInputPacket packet;
                EXPECT_TRUE(proto::Read(stream, packet)) << "decode creative movement";
                if (packet.blockAction)
                    for (const auto& entry : *packet.blockAction) {
                        EXPECT_NE(entry.action, proto::Action::CreativePlayerDestroyBlock)
                            << "creative destroy stays out of the movement action list";
                        if (entry.action == proto::Action::PredictBreak)
                            ++predictions;
                    }
            }
        });
        FrameContext frame;
        frame.live = &session;
        auto& aim = r.interactionPlayer.aimHit;
        aim.kind = AimHit::Kind::Block;
        aim.bx = 2;
        aim.by = 64;
        aim.bz = 3;
        aim.face = 1;
        r.Press(Action::Attack);
        interaction::InteractionTestAccess::BreakTick(r.interactionPlayer, frame, {}, 0.05);
        session.Actions().SendMove({});
        session.Observers().SetSentTap({});
        EXPECT_EQ(destroys, 1) << "creative attack sends one standalone destroy action";
        EXPECT_EQ(predictions, 1) << "creative attack retains server-authoritative prediction";
    }

    TEST(PlayerInteraction, RecordedActions) {
        // The packets of the player who recorded a replay move their arm, slot and mined block.
        InteractionRig r;
        r.replaying = true;
        bedrock::GameSession session;
        session.BeginReplayMode("recorded-actions", 7, kBedrockProtocol);
        const uint16_t stone = G().blockRegistry.Intern("minecraft:stone");
        session.NetLevel().EnsureChunk(0, 0);
        session.NetLevel().SetBlock(2, 64, 3, stone);
        const auto serverCracks = [&] {
            proto::LevelEventPacket packet;
            packet.event = proto::LevelEventPacketEvent::BlockStartBreak;
            packet.position = {2, 64, 3};
            packet.data = 1000;
            const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
            session.InjectIncoming(packet.kId, net::Encode(packet));
            return session.BlockChanges().Cracks(session.NetLevel()).size();
        };
        const auto frame = [&](bool seeking = false, float played = 0) {
            FrameContext f;
            f.live = &session;
            auto view = r.View(false);
            view.seeking = seeking;
            view.playedSeconds = played;
            r.interactionPlayer.UpdateGameInput(f, view);
        };
        const auto play = [&](const auto& packet, bool seeking = false) {
            session.InjectClientPacket(packet.kId, net::Encode(packet));
            frame(seeking);
        };
        const auto act = [&](proto::Action action, bool seeking = false) {
            proto::PlayerActionPacket packet;
            packet.runtimeEntityId = 7;
            packet.action = action;
            packet.position = {2, 64, 3};
            packet.face = 1;
            play(packet, seeking);
        };
        proto::AnimatePacket swing;
        swing.actionId = proto::AnimatePacketActionId::SwingArm;
        swing.runtimeEntityId = 7;
        const uint32_t& swings = r.interactionPlayer.selfSwing;
        play(swing, true);
        EXPECT_EQ(swings, 0u) << "a seek skips the swings on the way";
        play(swing);
        for (int tick = 0; tick < 3; ++tick)
            r.handRenderer.Tick({}, r.options.hand);
        EXPECT_EQ(swings, 1) << "a recorded swing moves the arm";
        EXPECT_GT(r.handRenderer.SwingProgress(0), 0.0f);

        proto::MobEquipmentPacket slot;
        slot.runtimeEntityId = 7;
        slot.slot = slot.selectedSlot = 3;
        play(slot, true);
        EXPECT_EQ(session.Carried().inventory.selected, 3)
            << "the held slot follows the recording during a seek";

        const auto& crack = r.interactionPlayer.localCrack;
        act(proto::Action::StartBreak);
        EXPECT_FALSE(crack.active) << "a block is intact when its break starts";
        frame(false, 0.051f);
        frame();
        EXPECT_TRUE(crack.active) << "a recorded break cracks the block as the replay plays";
        EXPECT_EQ(crack.x, 2);
        EXPECT_EQ(crack.y, 64);
        EXPECT_EQ(crack.z, 3);
        EXPECT_GT(crack.progress, 0.0f);
        const float progress = crack.progress;
        const uint32_t swung = swings;
        act(proto::Action::ContinueBreak);
        EXPECT_EQ(crack.progress, progress) << "older recordings repeat the block, which is no tick";
        frame(true, 1);
        EXPECT_EQ(crack.progress, progress);
        EXPECT_EQ(swings, swung);
        EXPECT_EQ(serverCracks(), 1);
        act(proto::Action::AbortBreak);
        EXPECT_FALSE(crack.active) << "an abandoned break leaves no crack";
        EXPECT_TRUE(session.BlockChanges().Cracks(session.NetLevel()).empty())
            << "nor the one that the server showed for it";
        act(proto::Action::StartBreak, true);
        act(proto::Action::PredictBreak, true);
        bool loaded = false;
        EXPECT_EQ(session.NetLevel().GetBlock(2, 64, 3, loaded), stone)
            << "a seek leaves the world to the server's packets";
        act(proto::Action::StartBreak);
        act(proto::Action::PredictBreak);
        EXPECT_FALSE(crack.active) << "a recorded break ends with its effects";
        EXPECT_EQ(r.interactionPlayer.lastLocalBreak.x, 2);
        EXPECT_GT(swings, swung);
        EXPECT_EQ(session.NetLevel().GetBlock(2, 64, 3, loaded), 0)
            << "the block goes with its last crack, not when the server answers";
        EXPECT_TRUE(loaded);
    }

    TEST(PlayerInteraction, HeldBreaking) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("held-breaking", 1, kBedrockProtocol);
        auto& palette = G().blockPalette;
        const bool sequential = palette.Sequential();
        const auto customBlock = [](const char* name, float hardness, int32_t blockId = 0) {
            proto::BlockPropertiesEntry entry;
            entry.name = name;
            net::WriteStream stream(entry.state.bytes);
            const auto tag = [&](uint8_t type, std::string key) {
                stream.u8(type);
                uint32_t length = static_cast<uint32_t>(key.size());
                stream.varint(length);
                stream.chars(key, key.size());
            };
            tag(10, "");
            if (blockId) {
                tag(10, "vanilla_block_data");
                tag(3, "block_id");
                stream.zigzag(blockId);
                uint8_t end = 0;
                stream.u8(end);
            }
            tag(10, "components");
            tag(10, "minecraft:destructible_by_mining");
            tag(5, "value");
            stream.le(hardness);
            uint8_t end = 0;
            for (int i = 0; i < 3; ++i)
                stream.u8(end);
            return entry;
        };
        const auto fast = customBlock("test:mine_ore", 0.0001f, 10147);
        const auto instant = customBlock("test:instant_ore", 0.0f, 10088);
        const auto unbreakable = customBlock("test:unbreakable_ore", -1.0f);
        std::map<int, std::string> blockItems;
        EXPECT_EQ(RegisterCustomBlocks({fast, instant, unbreakable}, blockItems), size_t{3})
            << "the network definitions register three custom blocks";
        ASSERT_EQ(blockItems.size(), 2)
            << "missing registry entries use signed block item IDs, not palette order";
        EXPECT_EQ(blockItems[-9892], fast.name);
        EXPECT_EQ(blockItems[-9833], instant.name);
        palette.SetSequential(false);
        const auto registerBlock = [&](const char* name) {
            return G().blockRegistry.Intern(name);
        };
        const uint16_t torch = registerBlock("minecraft:torch");
        const uint16_t stone = registerBlock("minecraft:stone");
        session.NetLevel().EnsureChunk(0, 0);
        {
            auto& level = session.NetLevel();
            AimHit target;
            target.kind = AimHit::Kind::Block;
            target.bx = 2;
            target.by = 64;
            target.bz = 8;
            glm::dvec3 lo{}, hi{};
            const auto outline = [&]() {
                return worldview::BedrockOutline(target, level, G().blockRegistry, nullptr,
                                                 &session.BlockEntities(), lo, hi);
            };
            EXPECT_FALSE(outline()) << "stale hit on air has no outline";
            level.SetBlock(2, 64, 8, stone);
            EXPECT_TRUE(outline()) << "outline follows the current block";
            EXPECT_EQ(lo, glm::dvec3(2, 64, 8));
            EXPECT_EQ(hi, glm::dvec3(3, 65, 9));
            target.buildAssist = true;
            EXPECT_FALSE(outline()) << "downward placement assist does not create a visible target";
            target.buildAssist = false;
            target.kind = AimHit::Kind::Entity;
            EXPECT_FALSE(outline()) << "entity hit suppresses the block behind it";
            target.kind = AimHit::Kind::Block;
            const auto chest = registerBlock("minecraft:chest");
            level.SetBlock(2, 64, 8, chest);
            level.SetBlock(3, 64, 8, chest);
            EXPECT_TRUE(outline()) << "adjacent unpaired chests stay separate";
            EXPECT_LE(hi.x, 3);
            auto data = json::Value::MakeObject();
            data.Set("pairx", json::Value(3));
            data.Set("pairz", json::Value(8));
            session.BlockEntities().Set(2, 64, 8, data);
            EXPECT_TRUE(outline()) << "paired chest has one enclosing outline";
            EXPECT_GT(hi.x, 3);
            EXPECT_LT(lo.x, 3);
            target.bx = 3;
            EXPECT_TRUE(outline()) << "one-sided pairing works from either chest half";
            EXPECT_LT(lo.x, 3);
            EXPECT_GT(hi.x, 3);
            target.bx = 2;
            level.SetBlock(3, 64, 8, 0);
            EXPECT_TRUE(outline()) << "removed chest half stops extending the outline";
            EXPECT_LE(hi.x, 3);
            session.BlockEntities().Remove(2, 64, 8);
            level.SetBlock(2, 64, 8, registerBlock("minecraft:water"));
            EXPECT_FALSE(outline()) << "bucket hit on water does not draw a block outline";
            const auto bedHalf = [&](int head) {
                const StateList states{
                    {"direction", int32_t{0}}, {"head_piece_bit", head != 0}, {"occupied_bit", false}};
                return G().blockRegistry.Intern("minecraft:bed", states);
            };
            level.SetBlock(2, 64, 8, bedHalf(0));
            level.SetBlock(2, 64, 9, bedHalf(1));
            EXPECT_TRUE(outline()) << "bed spans both matching halves";
            EXPECT_EQ(lo.z, 8);
            EXPECT_EQ(hi.z, 10);
            target.bz = 9;
            EXPECT_TRUE(outline()) << "bed outline is independent of aimed half";
            EXPECT_EQ(lo.z, 8);
            EXPECT_EQ(hi.z, 10);
            target.bz = 8;
            level.SetBlock(2, 64, 9, 0);
            level.SetBlock(2, 64, 8,
                           G().blockRegistry.Intern("minecraft:potatoes", {{"growth", int32_t{0}}}));
            EXPECT_TRUE(outline()) << "young potatoes use visual height instead of the taller pick box";
            EXPECT_GT(hi.y, 64.085);
            EXPECT_LT(hi.y, 64.086);
            level.SetBlock(2, 64, 8, registerBlock("minecraft:undyed_shulker_box"));
            auto east = json::Value::MakeObject();
            east.Set("facing", json::Value(5));
            session.BlockEntities().Set(2, 64, 8, east);
            session.BlockEntities().SetLidOpen(2, 64, 8, true);
            EXPECT_TRUE(outline());
            EXPECT_EQ(hi.x, 3) << "a closed shulker box is one block";
            for (int i = 0; i < 24; ++i) {
                session.TickLids();
            }
            EXPECT_TRUE(outline()) << "the outline of a shulker box includes its lid";
            EXPECT_EQ(lo.x, 2);
            EXPECT_EQ(hi.x, 3.5);
            EXPECT_EQ(hi.y, 65);
            const auto aimed = Raycast(
                level, nullptr, {},
                [](const entity::Entity&) {
                    return glm::vec2(0);
                },
                glm::dvec3(6.5, 64.5, 8.5), glm::dvec3(-1, 0, 0), 5.0);
            EXPECT_EQ(aimed.kind, AimHit::Kind::Block) << "the crosshair stops at the open lid";
            EXPECT_EQ(aimed.bx, 2);
            EXPECT_EQ(aimed.distance, 3.0);
            session.BlockEntities().SetLidOpen(2, 64, 8, false);
            for (int i = 0; i < 24; ++i) {
                session.TickLids();
            }
            EXPECT_TRUE(outline()) << "a closed shulker box is no longer looked at";
            EXPECT_EQ(hi.x, 3);
            EXPECT_TRUE(level.ShulkerLids().empty());
            session.BlockEntities().Remove(2, 64, 8);
            level.SetBlock(2, 64, 8, 0);

            ui::HudItem hand;
            EXPECT_FALSE(worldview::AdventureOutline("minecraft:stone", hand, true))
                << "adventure empty hand only highlights usable targets";
            EXPECT_TRUE(worldview::AdventureOutline("minecraft:chest", hand, false));
            hand.name = "minecraft:stone";
            hand.count = 1;
            hand.canPlaceOn = {"dirt"};
            hand.canDestroy = {"minecraft:stone"};
            EXPECT_TRUE(worldview::AdventureOutline("minecraft:dirt", hand, false))
                << "adventure placement and mining permissions are independent";
            EXPECT_TRUE(worldview::AdventureOutline("minecraft:stone", hand, true));
            EXPECT_FALSE(worldview::AdventureOutline("minecraft:stone", hand, false));
        }
        for (int x : {2, 4, 8})
            session.NetLevel().SetBlock(x, 64, 2, torch);
        session.NetLevel().SetBlock(6, 64, 2, stone);
        const uint16_t dirt = registerBlock("minecraft:dirt");
        session.NetLevel().SetBlock(10, 64, 2, dirt);
        session.NetLevel().SetBlock(12, 64, 2, dirt);
        const uint16_t ore = registerBlock("test:mine_ore");
        session.NetLevel().SetBlock(1, 64, 2, ore);
        session.NetLevel().SetBlock(3, 64, 2, ore);
        session.NetLevel().SetBlock(5, 64, 2, registerBlock("test:instant_ore"));
        session.NetLevel().SetBlock(7, 64, 2, registerBlock("test:unbreakable_ore"));
        physics::State grounded;
        grounded.onGround = true;
        MovementProtocolTestAccess::Place(r.player, grounded);
        ui::HudItem held;
        FrameContext f;
        f.live = &session;
        r.Press(Action::Attack);
        const auto mine = [&](int x, double elapsed = 0.05) {
            auto& aim = r.interactionPlayer.aimHit;
            aim.kind = AimHit::Kind::Block;
            aim.bx = x;
            aim.by = 64;
            aim.bz = 2;
            aim.face = 1;
            interaction::InteractionTestAccess::BreakTick(r.interactionPlayer, f, held, elapsed);
            bool loaded = false;
            return session.NetLevel().GetBlock(x, 64, 2, loaded) == 0 && loaded;
        };
        const auto endStone = registerBlock("minecraft:end_stone");
        for (int x : {9, 11})
            session.NetLevel().SetBlock(x, 64, 2, endStone);
        held.name = "minecraft:stone_pickaxe";
        held.count = 1;
        held.enchants = {{15, 1}};
        EXPECT_FALSE(mine(9, 2.0)) << "starting a server-authoritative break does not spend the idle tick";
        EXPECT_FALSE(r.interactionPlayer.localCrack.active);
        for (int tick = 1; tick < 15; ++tick)
            EXPECT_FALSE(mine(9)) << "Efficiency I stone pickaxe needs 15 elapsed ticks on end stone";
        EXPECT_TRUE(mine(9)) << "end stone breaks on the fifteenth elapsed tick";
        for (int tick = 0; tick < 5; ++tick)
            EXPECT_FALSE(mine(11)) << "held attack waits through the break delay";
        for (int tick = 1; tick < 15; ++tick)
            EXPECT_FALSE(mine(11)) << "the next end stone takes the same number of ticks";
        EXPECT_TRUE(mine(11)) << "held attack completes the second end stone after 15 ticks";
        for (int tick = 0; tick < 5; ++tick)
            mine(7);
        held = {};
        EXPECT_TRUE(mine(2)) << "a torch breaks in a single Survival tick";
        EXPECT_FALSE(mine(4, 0.004)) << "a short render frame cannot chain another instant block";
        EXPECT_TRUE(mine(4, 0.0461)) << "holding attack breaks the next one-tick block on the next tick";
        const auto oneTickOnStone = [&] {
            r.Idle();
            mine(7);
            r.Press(Action::Attack);
            mine(6);
            mine(6);
            return r.interactionPlayer.localCrack.progress;
        };
        const float dry = oneTickOnStone();
        session.NetLevel().SetBlock(0, 1, 0, registerBlock("minecraft:water"));
        const float submerged = oneTickOnStone();
        EXPECT_GT(dry, 0.0f) << "mining with the eyes in water takes five times as long";
        EXPECT_NEAR(dry, submerged * 5.0f, 1e-6f);
        grounded.onGround = false;
        MovementProtocolTestAccess::Place(r.player, grounded);
        EXPECT_TRUE(mine(1))
            << "0.0001-hardness custom blocks chain in one tick even underwater and airborne";
        EXPECT_TRUE(mine(3));
        EXPECT_FALSE(mine(7)) << "negative custom hardness prevents mining";
        EXPECT_FALSE(r.interactionPlayer.localCrack.active);
        EXPECT_TRUE(mine(5)) << "zero custom hardness breaks instantly";
        session.NetLevel().SetBlock(0, 1, 0, 0);
        grounded.onGround = true;
        MovementProtocolTestAccess::Place(r.player, grounded);
        for (int tick = 0; tick < 5; ++tick)
            EXPECT_FALSE(mine(10)) << "zero custom hardness gives a five-tick break delay";
        held.name = "minecraft:diamond_shovel";
        held.count = 1;
        held.enchants = {{15, 5}};
        EXPECT_TRUE(mine(10)) << "Efficiency V also chains successive one-tick Survival breaks";
        EXPECT_TRUE(mine(12));
        held = {};
        bool brokeStone = false;
        for (int tick = 0; tick < 300 && !brokeStone; ++tick)
            brokeStone = mine(6);
        EXPECT_TRUE(brokeStone) << "the held attack finishes ordinary Survival mining";
        for (int tick = 0; tick < 4; ++tick)
            EXPECT_FALSE(mine(8)) << "multi-tick Survival mining retains its post-break delay";
        // The server can finish an ore before local prediction. The next ray may already
        // point through it at a different block, even before the mouse release arrives.
        r.Idle();
        mine(7);
        r.Press(Action::Attack);
        session.NetLevel().SetBlock(13, 64, 2, stone);
        session.NetLevel().SetBlock(14, 64, 2, torch);
        mine(13);
        mine(13);
        session.NetLevel().SetBlock(13, 64, 2, 0);
        EXPECT_FALSE(mine(14)) << "server removal must not immediately mine the next block";
        EXPECT_FALSE(r.interactionPlayer.localCrack.active);
        r.Idle();
        mine(14);
        r.Press(Action::Attack);
        EXPECT_TRUE(mine(14)) << "a new attack can break the adjacent block immediately";
        r.Idle();
        mine(7);
        r.Press(Action::Attack);
        session.NetLevel().SetBlock(15, 64, 2, stone);
        mine(15);
        mine(15);
        session.NetLevel().SetBlock(15, 64, 2, torch);
        EXPECT_FALSE(mine(15)) << "a replacement at the same coordinates cannot inherit a pending break";
        EXPECT_FALSE(r.interactionPlayer.localCrack.active);
        RegisterCustomBlocks({}, blockItems);
        EXPECT_FALSE(G().serverBlocks.MiningHardness("test:mine_ore"))
            << "world replacement clears custom mining data";
        palette.SetSequential(sequential);
    }

    TEST(PlayerInteraction, FoodNeedsSurvivalAndHunger) {
        InteractionRig r;
        bedrock::GameSession session;
        r.input.SetCaptured(true);
        const auto answered = [&] {
            return interaction::InteractionTestAccess::PressAnswered(r.interactionPlayer);
        };
        ReceiveGameMode(session, ui::GameMode::Creative);
        r.player.Equipped().hotbar[0].name = "minecraft:apple";
        r.player.Equipped().hotbar[0].count = 3;
        FrameContext f;
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        const auto edible = [&] {
            return interaction::InteractionTestAccess::CanEat(r.interactionPlayer, session,
                                                              "minecraft:apple");
        };
        EXPECT_FALSE(edible()) << "food cannot be eaten in creative mode";

        ReceiveGameMode(session, ui::GameMode::Survival);
        f = FrameContext{};
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_FALSE(edible()) << "food cannot be eaten while the hunger bar is full";

        ReceiveHunger(session, 12);
        f = FrameContext{};
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_TRUE(edible()) << "food can be eaten in survival mode";
        EXPECT_FALSE(answered()) << "nothing is used while the use key is up";
        EXPECT_FALSE(r.interactionPlayer.ItemInUse());
        EXPECT_TRUE(r.modInteractions.empty()) << "mods are not asked about an idle use key";
    }

    TEST(PlayerInteraction, EatingTransactions) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("eater", 1, kBedrockProtocol);
        const auto answered = [&] {
            return interaction::InteractionTestAccess::PressAnswered(r.interactionPlayer);
        };
        std::vector<proto::InventoryTransactionPacket> sent;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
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
        ReceiveHunger(session, 12);
        r.player.Equipped().hotbar[0].name = "minecraft:apple";
        r.player.Equipped().hotbar[0].count = 3;

        r.Press(Action::Use);
        FrameContext f;
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_TRUE(answered()) << "pressing use with food starts eating";
        EXPECT_TRUE(r.interactionPlayer.ItemInUse());
        EXPECT_EQ(sent.size(), size_t{1}) << "starting to eat sends one transaction";
        const auto* start = use(0);
        ASSERT_TRUE(start) << "eating starts with a click in the air";
        EXPECT_EQ(start->actionType, proto::TransactionUseItemActionType::ClickAir);
        ASSERT_TRUE(start) << "the click in the air leaves the trigger type unset";
        EXPECT_EQ(start->triggerType, proto::TransactionUseItemTriggerType::Unknown);
        ASSERT_TRUE(start) << "the click in the air leaves the client prediction unset";
        EXPECT_EQ(start->clientPrediction, proto::TransactionUseItemClientPrediction::Failure);
        ASSERT_TRUE(start) << "the click in the air has no face and uses the main hand";
        EXPECT_EQ(start->face, 255);
        EXPECT_EQ(start->hand, proto::TransactionUseItemHand::MainHand);

        r.Idle();
        f = FrameContext{};
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_FALSE(r.interactionPlayer.ItemInUse()) << "letting go of use stops eating";
        EXPECT_EQ(sent.size(), size_t{2}) << "letting go early sends one release";
        const auto* early = release(1);
        ASSERT_TRUE(early) << "letting go early releases the item instead of consuming it";
        EXPECT_EQ(early->actionType, proto::TransactionTransactionDataCase2ActionType::Release);

        sent.clear();
        ReceiveGameMode(session, ui::GameMode::Creative);
        ReceiveHunger(session, 20);
        r.player.Equipped().hotbar[0].name = "minecraft:potion";
        r.player.Equipped().hotbar[0].count = 1;
        r.Press(Action::Use);
        f = FrameContext{};
        f.frameStart += std::chrono::milliseconds(250);
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_TRUE(r.interactionPlayer.ItemInUse()) << "Creative players can drink a potion at full hunger";
        EXPECT_TRUE(use(0)) << "starting a Creative potion sends an air-use transaction";
        EXPECT_EQ(use(0)->actionType, proto::TransactionUseItemActionType::ClickAir);
        r.Idle();
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);

        sent.clear();
        const float eye[3] = {1, 2, 3};
        session.Carried().useOffhand = true;
        session.Actions().SendUseItemInAir(eye, true);
        session.Actions().SendReleaseItem(eye);
        EXPECT_TRUE(use(0)) << "an off-hand click in the air reports hotbar slot 0";
        EXPECT_EQ(use(0)->hotbarSlot, 0);
        EXPECT_EQ(use(0)->hand, proto::TransactionUseItemHand::OffHand);
        EXPECT_TRUE(release(1)) << "an off-hand release reports hotbar slot 0 and never consumes";
        EXPECT_EQ(release(1)->hotbarSlot, 0);
        EXPECT_EQ(release(1)->hand, 1);
        EXPECT_EQ(release(1)->actionType, proto::TransactionTransactionDataCase2ActionType::Release);
        EXPECT_TRUE(use(0)) << "before any movement input the given position is used";
        EXPECT_EQ(use(0)->playerPos.x, 1);
        EXPECT_EQ(use(0)->playerPos.y, 2);
        EXPECT_EQ(use(0)->playerPos.z, 3);
        session.Observers().SetSentTap({});
    }

    TEST(PlayerInteraction, FoodCooldown) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("cooldown-eater", 1, kBedrockProtocol);
        const auto answered = [&] {
            return interaction::InteractionTestAccess::PressAnswered(r.interactionPlayer);
        };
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
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>&) {
            if (id == proto::InventoryTransactionPacket::kId)
                ++sent;
        });
        r.input.SetCaptured(true);
        ReceiveHunger(session, 12);
        r.player.Equipped().hotbar[0].name = "minecraft:apple";
        r.player.Equipped().hotbar[0].count = 3;
        r.Press(Action::Use);
        FrameContext f;
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_TRUE(answered())
            << "a received food cooldown sends the use attempt without starting local eating";
        EXPECT_FALSE(r.interactionPlayer.ItemInUse());
        r.interactionPlayer.UpdateGameInput(f, r.View(false));
        EXPECT_EQ(sent, 1) << "a cooldown-blocked early use is not sent a second time in block-use input";
        r.Idle();
        f = FrameContext{};
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_EQ(sent, 1) << "releasing a cooldown-blocked use does not release an unstarted item action";
        session.Cooldowns().running.Tick();
        session.Cooldowns().running.Tick();
        r.Press(Action::Use);
        f = FrameContext{};
        f.frameStart += std::chrono::milliseconds(250);
        f.live = &session;
        r.interactionPlayer.UpdateEatingAndDrinking(f, session);
        EXPECT_TRUE(answered()) << "local eating starts again after the server cooldown expires";
        EXPECT_TRUE(r.interactionPlayer.ItemInUse());
        EXPECT_EQ(sent, 2) << "the next use after cooldown sends one new attempt";
        session.Observers().SetSentTap({});
    }

    TEST(PlayerInteraction, HeldGoldenApple) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("held-food", 7, 2193);
        MovementProtocolTestAccess::Initialize(session);
        MovementProtocolTestAccess::SettleColumn(session, 0, 0);
        session.Movement().SetPose(0.5f, 64, 0.5f, 0, 0);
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
        r.player.Equipped().hotbar[0].name = "minecraft:golden_apple";
        r.player.Equipped().hotbar[0].count = 3;
        r.input.SetCaptured(true);
        r.input.OnMouseDown(Mouse::Right);
        struct Air final : physics::World {
            physics::BlockShape Query(int, int, int) const override {
                return {};
            }
        } air;
        int airUses = 0, releases = 0, legacyConsumes = 0;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id != proto::InventoryTransactionPacket::kId)
                return;
            net::ReadStream stream(body.data(), body.size());
            proto::InventoryTransactionPacket packet;
            if (!proto::Read(stream, packet))
                return;
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                airUses += use->actionType == proto::TransactionUseItemActionType::ClickAir;
            if (const auto* release = std::get_if<proto::TransactionTransactionDataCase2>(
                    &packet.transaction.transactionData)) {
                releases += release->actionType == proto::TransactionTransactionDataCase2ActionType::Release;
                legacyConsumes +=
                    release->actionType == proto::TransactionTransactionDataCase2ActionType::Consume;
            }
        });
        std::chrono::steady_clock::time_point now{};
        const auto frame = [&] {
            r.inputManager.Poll();
            FrameContext context;
            context.frameStart = now;
            now += std::chrono::milliseconds(50);
            context.live = &session;
            context.dt = 0.05f;
            r.interactionPlayer.UpdateEatingAndDrinking(context, session);
            MovementProtocolTestAccess::Tick(r.player, session, r.inputManager, r.camera, air);
            interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false));
        };
        for (int tick = 0; tick < 32; ++tick)
            frame();
        EXPECT_EQ(airUses, 1)
            << "held golden apple at full hunger starts once without repeated air-use attempts during eating";
        EXPECT_EQ(releases, 0);
        EXPECT_TRUE(r.interactionPlayer.ItemInUse());
        frame();
        EXPECT_TRUE(airUses == 2 || !r.interactionPlayer.ItemInUse())
            << "a golden apple finishes after exactly 32 ticks of use, not 33";
        for (int tick = 0; tick < 8; ++tick)
            frame();
        EXPECT_EQ(airUses, 2)
            << "held food can restart through ordinary air use after the first timer completes";
        EXPECT_TRUE(r.interactionPlayer.ItemInUse());
        EXPECT_EQ(legacyConsumes, 0)
            << "client food continuation does not invent the server-only legacy Consume transaction";
        r.input.OnMouseUp(Mouse::Right);
        frame();
        EXPECT_EQ(releases, 1)
            << "releasing during the restarted use sends one cancellation and stops local use";
        EXPECT_FALSE(r.interactionPlayer.ItemInUse());
        frame();
        EXPECT_EQ(airUses, 2) << "an idle frame cannot restart eating or duplicate its release";
        EXPECT_EQ(releases, 1);
        session.Observers().SetSentTap({});
    }

    TEST(PlayerInteraction, OnePlacementPerPress) {
        // The backend can repeat a button-down notification while that
        // button is already held. It must not become a second press or a
        // second placement on the next render frame.
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("single-placement", 1, kBedrockProtocol);
        auto& palette = G().blockPalette;
        const bool sequential = palette.Sequential();
        palette.SetSequential(false);
        const int32_t stoneHash = BlockNetworkHash("minecraft:stone", {});
        G().blockRegistry.LearnName(stoneHash, "minecraft:stone");
        const uint16_t stone = G().blockRegistry.Intern(stoneHash);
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
        r.player.Equipped().hotbar[0].name = "minecraft:stone";
        r.player.Equipped().hotbar[0].count = 64;
        r.player.Equipped().hotbar[0].blockRuntimeId = static_cast<uint32_t>(stoneHash);
        std::vector<proto::TransactionUseItem> placements;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id != proto::InventoryTransactionPacket::kId)
                return;
            net::ReadStream stream(body.data(), body.size());
            proto::InventoryTransactionPacket packet;
            if (proto::Read(stream, packet))
                if (const auto* use =
                        std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData);
                    use && use->actionType == proto::TransactionUseItemActionType::ClickBlock)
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
            interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false));
        };
        r.input.SetCaptured(true);
        r.input.OnMouseDown(Mouse::Right);
        frame(2);
        ASSERT_EQ(placements.size(), 1)
            << "one right-button press emits one placement and predicts one item decrement";
        EXPECT_EQ(placements[0].triggerType, proto::TransactionUseItemTriggerType::PlayerInput);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63);
        r.input.OnMouseDown(Mouse::Right);
        frame(4);
        ASSERT_EQ(placements.size(), 1)
            << "duplicate down notification while held cannot place a second block";
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63);
        r.input.OnMouseUp(Mouse::Right);
        frame(4);
        EXPECT_EQ(placements.size(), size_t{1}) << "releasing the button never places a block";
        r.input.OnMouseDown(Mouse::Right);
        frame(6);
        ASSERT_EQ(placements.size(), 2)
            << "a genuine second press remains responsive without a blanket click cooldown";
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 62);
        r.input.OnMouseUp(Mouse::Right);
        frame(6);
        const int32_t chestHash = BlockNetworkHash("minecraft:chest", {});
        G().blockRegistry.LearnName(chestHash, "minecraft:chest");
        session.NetLevel().SetBlock(8, 64, 2, G().blockRegistry.Intern(chestHash));
        definition.name = "minecraft:bow";
        definition.runtimeId = 56;
        registry.itemstates.push_back(definition);
        session.InjectIncoming(registry.kId, net::Encode(registry));
        slot.item.networkId = 56;
        slot.item.count = 1;
        slot.item.blockRuntimeId = 0;
        session.InjectIncoming(slot.kId, net::Encode(slot));
        r.player.ReadEquipment(session);
        EXPECT_EQ(r.player.Equipped().held().name, "minecraft:bow")
            << "the player holds the item of the last inventory packet";
        EXPECT_FALSE(detail::HasAmmo(r.player.Equipped(), &session, "minecraft:bow"))
            << "the interaction fixture holds a bow with no ammunition";
        r.input.OnMouseDown(Mouse::Right);
        frame(8);
        ASSERT_EQ(placements.size(), 3)
            << "an empty bow can still interact with a chest before its own item-use checks";
        EXPECT_EQ(placements.back().blockPosition.x, 8);
        EXPECT_EQ(placements.back().clientPrediction, proto::TransactionUseItemClientPrediction::Success);
        session.Observers().SetSentTap({});
        palette.SetSequential(sequential);
    }

    TEST(PlayerInteraction, RespawnAnchors) {
        // Glowstone charges a respawn anchor and a charged anchor is used by any click.
        // Neither places the held block next to it.
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("anchors", 1, kBedrockProtocol);
        auto& palette = G().blockPalette;
        const bool sequential = palette.Sequential();
        palette.SetSequential(false);
        const std::string anchorName = "minecraft:respawn_anchor", glowstoneName = "minecraft:glowstone";
        std::vector<int32_t> charges;
        for (int charge = 0; charge <= 4; ++charge) {
            const StateList states{{"respawn_anchor_charge", int32_t{charge}}};
            charges.push_back(BlockNetworkHash(anchorName, states));
            G().blockRegistry.LearnName(charges.back(), anchorName);
            G().blockRegistry.LearnState(charges.back(), anchorName, states);
        }
        const int32_t glowstone = BlockNetworkHash(glowstoneName, {});
        G().blockRegistry.LearnName(glowstone, glowstoneName);
        auto& level = session.NetLevel();
        level.EnsureChunk(0, 0);

        proto::ItemRegistryPacket registry;
        const auto define = [&](const std::string& name, int16_t id) {
            proto::ItemstatesEntry definition;
            definition.name = name;
            definition.runtimeId = id;
            registry.itemstates.push_back(definition);
        };
        define(glowstoneName, 71);
        define(anchorName, 72);
        define("minecraft:end_crystal", 73);
        define("minecraft:tnt_minecart", 74);
        session.InjectIncoming(registry.kId, net::Encode(registry));
        const auto hold = [&](const std::string& name, int16_t id, int32_t block) {
            proto::InventorySlotPacket slot;
            slot.windowId = proto::WindowIDVarint::Inventory;
            slot.slot = 0;
            slot.item.networkId = id;
            slot.item.count = 64;
            slot.item.blockRuntimeId = static_cast<uint32_t>(block);
            session.InjectIncoming(slot.kId, net::Encode(slot));
            r.player.Equipped().hotbar[0].name = name;
            r.player.Equipped().hotbar[0].count = 64;
            r.player.Equipped().hotbar[0].blockRuntimeId = static_cast<uint32_t>(block);
        };
        const auto click = [&](int x) {
            r.input.OnMouseDown(Mouse::Right);
            r.inputManager.Poll();
            r.interactionPlayer.aimHit.kind = AimHit::Kind::Block;
            r.interactionPlayer.aimHit.bx = x;
            r.interactionPlayer.aimHit.by = 64;
            r.interactionPlayer.aimHit.bz = 2;
            r.interactionPlayer.aimHit.face = 1;
            r.interactionPlayer.aimHit.point = {x + 0.5, 65, 2.5};
            FrameContext context;
            context.live = &session;
            interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false));
            r.input.OnMouseUp(Mouse::Right);
            r.inputManager.Poll();
            interaction::InteractionTestAccess::BlockUse(r.interactionPlayer, context, r.View(false));
        };
        const auto charge = [&](int x) {
            return G().blockRegistry.StateInt(level.GetBlock(x, 64, 2), "respawn_anchor_charge", -1);
        };
        const auto server = [&](int x, int32_t block) {
            proto::UpdateBlockPacket update;
            update.position = {x, 64, 2};
            update.blockRuntimeId = static_cast<uint32_t>(block);
            session.InjectIncoming(update.kId, net::Encode(update));
            MovementProtocolTestAccess::FinishBlockUpdates(session);
        };
        r.input.SetCaptured(true);

        level.SetBlock(2, 64, 2, G().blockRegistry.Intern(charges[0]));
        hold(glowstoneName, 71, glowstone);
        click(2);
        EXPECT_EQ(charge(2), 1) << "glowstone charges an anchor at once instead of being placed on it";
        EXPECT_EQ(level.GetBlock(2, 65, 2), 0);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63)
            << "the server is told about the glowstone, or it resends the inventory and the slot";
        const auto selectedByServer = [&](uint32_t slot) {
            proto::PlayerHotbarPacket packet;
            packet.selectedSlot = slot;
            packet.selectSlot = true;
            session.InjectIncoming(packet.kId, net::Encode(packet));
            return session.Carried().inventory.selected;
        };
        session.Inventory().SelectHotbarSlot(4);
        EXPECT_EQ(selectedByServer(0), 4) << "a late answer to the click does not undo a newer slot";
        EXPECT_EQ(selectedByServer(3), 3) << "a server may still choose another slot";
        session.Inventory().SelectHotbarSlot(0);
        server(2, charges[0]);
        EXPECT_EQ(charge(2), 0) << "a server that refuses the charge is followed immediately";

        MovementProtocolTestAccess::SetPing(session, 60000.0f);
        click(2);
        server(2, charges[0]);
        EXPECT_EQ(charge(2), 1) << "an update sent before the server saw the click does not undo the charge";
        click(2);
        server(2, charges[1]);
        EXPECT_EQ(charge(2), 2) << "confirming the first charge keeps the second one";
        server(2, charges[4]);
        EXPECT_EQ(charge(2), 4) << "a state that no click replaced always comes from the server";
        MovementProtocolTestAccess::SetPing(session, -1.0f);

        hold(anchorName, 72, charges[0]);
        click(2);
        EXPECT_EQ(level.GetBlock(2, 65, 2), 0) << "a charged anchor is used even with a block in hand";
        level.SetBlock(4, 64, 2, G().blockRegistry.Intern(charges[0]));
        click(4);
        EXPECT_EQ(G().blockRegistry.Name(level.GetBlock(4, 65, 2)), anchorName)
            << "an empty anchor lets another block be placed on it";
        level.SetBlock(6, 64, 2, G().blockRegistry.Intern(charges[4]));
        hold(glowstoneName, 71, glowstone);
        click(6);
        EXPECT_EQ(charge(6), 4) << "a full anchor is used rather than overcharged";
        EXPECT_EQ(level.GetBlock(6, 65, 2), 0);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 64) << "nor does it take the glowstone";

        const int32_t obsidian = BlockNetworkHash("minecraft:obsidian", {});
        G().blockRegistry.LearnName(obsidian, "minecraft:obsidian");
        level.SetBlock(8, 64, 2, G().blockRegistry.Intern(obsidian));
        level.SetBlock(10, 64, 2, G().blockRegistry.Intern(charges[4]));
        hold("minecraft:end_crystal", 73, 0);
        std::vector<proto::TransactionUseItemActionType> uses;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
            if (id != proto::InventoryTransactionPacket::kId)
                return;
            net::ReadStream in(body.data(), body.size());
            proto::InventoryTransactionPacket sent;
            if (!proto::Read(in, sent))
                return;
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&sent.transaction.transactionData))
                uses.push_back(use->actionType);
        });
        using enum proto::TransactionUseItemActionType;
        interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
        click(8);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63) << "a crystal on obsidian is spent";
        EXPECT_EQ(uses, std::vector{ClickBlock}) << "an accepted click uses nothing in the air";
        uses.clear();
        interaction::InteractionTestAccess::ReadyUseRepeat(r.interactionPlayer);
        click(10);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63) << "an anchor takes no crystal";
        EXPECT_EQ(uses, std::vector{ClickBlock}) << "a block that answers the click leaves the item alone";
        session.Observers().SetSentTap({});

        const int32_t rail = BlockNetworkHash("minecraft:rail", {});
        G().blockRegistry.LearnName(rail, "minecraft:rail");
        level.SetBlock(12, 64, 2, G().blockRegistry.Intern(rail));
        hold("minecraft:tnt_minecart", 74, 0);
        click(12);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63) << "a minecart goes on a rail";
        click(8);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 63) << "and nowhere else";
        palette.SetSequential(sequential);
    }

    TEST(PlayerInteraction, TheRayGoesThroughFire) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("fire", 1, kBedrockProtocol);
        auto& palette = G().blockPalette;
        const bool sequential = palette.Sequential();
        palette.SetSequential(false);
        auto& level = session.NetLevel();
        level.EnsureChunk(0, 0);
        const auto put = [&](int x, int y, const std::string& name, const StateList& states) {
            const int32_t hash = BlockNetworkHash(name, states);
            G().blockRegistry.LearnName(hash, name);
            G().blockRegistry.LearnState(hash, name, states);
            level.SetBlock(x, y, 2, G().blockRegistry.Intern(hash));
        };
        for (const char* fire : {"minecraft:fire", "minecraft:soul_fire"}) {
            put(2, 64, "minecraft:obsidian", {});
            put(2, 65, fire, {{"age", int32_t{0}}, {"a_newer_state", int32_t{1}}});
            const auto hit = Raycast(level, nullptr, {},
                                     [](const entity::Entity&) {
                                         return glm::vec2(1.0f);
                                     },
                                     {2.5, 67, 2.5}, {0, -1, 0}, 5, 3, FluidAim::None,
                                     session::bedrockRules.pick, 1.0, {}, {});
            EXPECT_EQ(hit.kind, AimHit::Kind::Block);
            EXPECT_EQ(hit.by, 64) << fire << " does not stand before the block below it";
        }
        palette.SetSequential(sequential);
    }

    TEST(PlayerInteraction, TheRayGoesThroughIgnoredEntities) {
        bedrock::GameSession session;
        std::vector<entity::Entity> cows(2);
        for (size_t i = 0; i < cows.size(); ++i) {
            cows[i].runtimeId = i + 1;
            cows[i].type = "minecraft:cow";
            cows[i].pos = cows[i].prevPos = {1.5 + static_cast<double>(i), 64, 0.5};
        }
        const auto aim = [&](const EntityFilter& ignored) {
            const auto hit = Raycast(
                session.NetLevel(), nullptr, cows,
                [](const entity::Entity&) {
                    return glm::vec2(0.9f, 1.4f);
                },
                {0.5, 65, 0.5}, {1, 0, 0}, 5.7, 3.0, FluidAim::None, session::bedrockRules.pick, 1.0, {},
                ignored);
            return hit.kind == AimHit::Kind::Entity ? hit.entity : 0;
        };
        EXPECT_EQ(aim({}), 1u);
        EXPECT_EQ(aim([](const entity::Entity& e) {
                      return e.runtimeId == 1;
                  }),
                  2u);
        EXPECT_EQ(aim([](const entity::Entity&) {
                      return true;
                  }),
                  0u);
    }

    TEST(PlayerInteraction, DroppingSwingsTheArm) {
        InteractionRig r;
        bedrock::GameSession session;
        session.BeginReplayMode("dropper", 1, kBedrockProtocol);
        std::vector<std::string> swings;
        bool dropSent = false;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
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
        EXPECT_FALSE(dropSent) << "dropping from an empty slot neither drops nor swings";
        EXPECT_TRUE(swings.empty());
        EXPECT_EQ(r.interactionPlayer.selfSwing, before) << "dropping from an empty slot keeps the arm still";

        proto::InventorySlotPacket slot;
        slot.windowId = proto::WindowIDVarint::Inventory;
        slot.slot = 0;
        slot.item.networkId = 5;
        slot.item.count = 3;
        session.InjectIncoming(proto::InventorySlotPacket::kId, net::Encode(slot));
        r.interactionPlayer.DropSelected(session, false);
        EXPECT_TRUE(dropSent) << "dropping a held item sends the drop";
        EXPECT_EQ(r.interactionPlayer.selfSwing, before + 1) << "dropping swings the local arm";
        ASSERT_EQ(swings.size(), 1) << "dropping tells the server the arm swung";
        EXPECT_EQ(swings[0], "dropitem");
        session.Observers().SetSentTap({});
    }
}
