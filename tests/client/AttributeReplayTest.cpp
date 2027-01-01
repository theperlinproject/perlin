#include "client/systems/player/system/bedrock/MovementTick.hpp"
#include "client/systems/player/component/shared/Terrain.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "MovementProtocolFixtures.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "network/Stream.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
    using namespace perlin;

    proto::PlayerAttributesEntry Attribute(std::string name, float value,
                                           std::optional<float> base = std::nullopt) {
        proto::PlayerAttributesEntry entry;
        entry.name = std::move(name);
        entry.min = entry.defaultMin = 0;
        entry.max = entry.defaultMax = 10;
        entry.current = value;
        entry.default_ = base.value_or(value);
        return entry;
    }

    bool SameState(const physics::State& a, const physics::State& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.vx == b.vx && a.vy == b.vy && a.vz == b.vz;
    }

    struct Rig {
        bedrock::GameSession session;
        LocalPlayer player;
        Input input;
        Options options;
        InputManager controls{input, options};
        Camera camera;
        LevelCollision world{session.NetLevel(), nullptr};
        std::vector<proto::PlayerAuthInputPacket> sent;
        bool decoded = true;

        explicit Rig(int protocol) {
            session.BeginReplayMode("attribute-replay", 7, protocol);
            MovementProtocolTestAccess::Initialize(session);
            session.NetLevel().EnsureChunk(0, 0);
            MovementProtocolTestAccess::SettleColumn(session, 0, 0);
            physics::State state;
            state.x = state.z = 8;
            state.y = 64;
            MovementProtocolTestAccess::Place(player, state);
            session.Movement().SetPose(8, 64, 8, 0, 0);
            camera.yaw = 90;
            session.Observers().SetSentTap([this](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::PlayerAuthInputPacket::kId)
                    return;
                proto::PlayerAuthInputPacket packet;
                net::ReadStream stream(body.data(), body.size());
                decoded &= proto::Read(stream, packet) && stream.remaining() == 0;
                sent.push_back(std::move(packet));
            });
        }

        ~Rig() {
            session.Observers().SetSentTap({});
        }

        void Update(std::vector<proto::PlayerAttributesEntry> entries, uint64_t tick, uint64_t actor = 7,
                    bool drain = true) {
            proto::UpdateAttributesPacket packet;
            packet.runtimeEntityId = actor;
            packet.tick = tick;
            packet.attributes = std::move(entries);
            const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
            session.InjectIncoming(packet.kId, net::Encode(packet));
            if (drain)
                MovementProtocolTestAccess::Attributes(player, session);
        }

        void Effect(int id, int amplifier, uint64_t tick,
                    proto::MobEffectPacketEventId event = proto::MobEffectPacketEventId::Add) {
            proto::MobEffectPacket packet;
            packet.runtimeEntityId = 7;
            packet.eventId = event;
            packet.effectId = id;
            packet.amplifier = amplifier;
            packet.duration = 600;
            packet.tick = tick;
            const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
            session.InjectIncoming(packet.kId, net::Encode(packet));
            MovementProtocolTestAccess::Effects(player, session);
        }

        void ServerFlags(int64_t value) {
            proto::SetEntityDataPacket packet;
            packet.runtimeEntityId = 7;
            auto& flags = packet.metadata.emplace_back();
            flags.key = proto::MetadataDictionaryEntryKey::Flags;
            flags.type = proto::MetadataDictionaryEntryType::Long;
            flags.value.emplace<1>(value);
            const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
            session.InjectIncoming(packet.kId, net::Encode(packet));
            MovementProtocolTestAccess::Flags(player, session);
        }

        void Seed(float value = .1f, std::optional<float> base = std::nullopt) {
            Update({Attribute("minecraft:movement", value, base),
                    Attribute("minecraft:underwater_movement", .03f),
                    Attribute("minecraft:lava_movement", .04f),
                    Attribute("minecraft:air_drag_modifier", .91f)},
                   0);
        }

        void Frames(const std::array<bool, 8>& sprint = {}, const std::array<float, 8>& freeze = {}) {
            for (size_t i = 0; i < 8; ++i) {
                MovementProtocolTestAccess::AttributeFrame(player, session, 101 + i, sprint[i], freeze[i]);
            }
            MovementProtocolTestAccess::SetAuthTick(session, 108);
        }

        const physics::Attributes& Frame(size_t i) const {
            return MovementProtocolTestAccess::FrameAttributes(player, i);
        }

        void Tick() {
            MovementProtocolTestAccess::Tick(player, session, controls, camera, world);
        }
    };
}

namespace perlin::test {
    class AttributeReplay : public testing::TestWithParam<int> {};
    INSTANTIATE_TEST_SUITE_P(Protocols, AttributeReplay, testing::Values(944, 2193, kBedrockProtocol),
                             testing::PrintToStringParamName());

    TEST_P(AttributeReplay, ReplayFollowsTheStampedTick) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .2f), Attribute("minecraft:underwater_movement", .07f),
                    Attribute("minecraft:lava_movement", .09f),
                    Attribute("minecraft:air_drag_modifier", .8f)},
                   103);
        for (size_t i = 0; i < 8; ++i) {
            EXPECT_EQ(rig.Frame(i).speed, (i < 3 ? .1f : .2f))
                << "stamped movement and fluid attributes begin at the following saved frame";
            EXPECT_EQ(rig.Frame(i).underwaterSpeed, (i < 3 ? .03f : .07f));
            EXPECT_EQ(rig.Frame(i).lavaSpeed, (i < 3 ? .04f : .09f));
            EXPECT_EQ(rig.Frame(i).airDrag, (i < 3 ? .91f : .8f));
        }
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 3), size_t{1})
            << "a correction retains its full attribute event at the first affected frame";
        rig.Update({Attribute("minecraft:movement", .3f)}, 106);
        rig.Update({Attribute("minecraft:movement", .4f)}, 102);
        for (size_t i = 0; i < 8; ++i) {
            const float expected = i < 2 ? .1f : i == 2 ? .4f : i < 6 ? .2f : .3f;
            EXPECT_EQ(rig.Frame(i).speed, expected)
                << "replaying an earlier attribute update reapplies later retained updates";
        }
        EXPECT_EQ(rig.Frame(7).underwaterSpeed, .07f)
            << "a partial speed correction preserves later fluid and drag attributes";
        EXPECT_EQ(rig.Frame(7).lavaSpeed, .09f);
        EXPECT_EQ(rig.Frame(7).airDrag, .8f);
    }

    TEST_P(AttributeReplay, SpeedEffectReplays) {
        const int protocol = GetParam();
        // A server that sends only the final movement value, with no modifier list.
        Rig rig(protocol);
        rig.Seed();
        constexpr std::array<bool, 8> sprint{false, false, true, true, true, true, true, true};
        const auto approxEqual = [](float a, float b) {
            return std::fabs(a - b) < 1e-6f;
        };
        rig.Frames(sprint);
        rig.Effect(1, 1, 100);
        for (size_t i = 0; i < 8; ++i)
            EXPECT_TRUE(approxEqual(rig.Frame(i).speed, (sprint[i] ? .13f : .1f) * 1.4f))
                << "a stamped speed effect replays every saved frame with its movement modifier";
        rig.Effect(1, 0, 104, proto::MobEffectPacketEventId::Remove);
        for (size_t i = 0; i < 8; ++i)
            EXPECT_TRUE(approxEqual(rig.Frame(i).speed, (sprint[i] ? .13f : .1f) * (i < 4 ? 1.4f : 1.0f)))
                << "a stamped speed removal restores the plain speed from the next frame";
        rig.Effect(1, 1, 0);
        rig.Update({Attribute("minecraft:movement", .14f, .1f)}, 0);
        const auto live = [&](bool sprinting) {
            return rig.session.Player().movementState.Predict(
                sprinting, std::nullopt,
                rig.session.Player().EffectsAt(rig.session.Movement().LastAuthTick()));
        };
        EXPECT_TRUE(approxEqual(live(false), .14f))
            << "a sprint start evaluates the server's modifier list, which omits the effect";
        EXPECT_TRUE(approxEqual(live(true), .13f));
        rig.Update({Attribute("minecraft:movement", .182f, .1f)}, 0);
        EXPECT_TRUE(approxEqual(live(true), .182f))
            << "the server's answer to the sprint holds until its answer to the end";
        EXPECT_TRUE(approxEqual(live(false), .182f));
        rig.Update({Attribute("minecraft:movement", .14f, .1f)}, 0);
        EXPECT_TRUE(approxEqual(live(false), .14f)) << "the server's walking speed applies as sent";
        rig.Effect(2, 0, 0);
        EXPECT_TRUE(approxEqual(live(false), .085f))
            << "a new effect evaluates the server's modifier list with its own modifier";
    }

    TEST_P(AttributeReplay, SpeedCountsOnce) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Effect(1, 0, 0);
        const auto live = [&](bool sprinting) {
            return rig.session.Player().movementState.Predict(
                sprinting, std::nullopt,
                rig.session.Player().EffectsAt(rig.session.Movement().LastAuthTick()));
        };
        EXPECT_NEAR(live(false), .12f, 1e-6f) << "Speed I initially modifies the plain base";
        rig.Update({Attribute("minecraft:movement", .12f, .12f)}, 0);
        EXPECT_NEAR(live(false), .12f, 1e-6f)
            << "sprint toggles do not duplicate Speed I after a server-adjusted base";
        EXPECT_NEAR(live(true), .156f, 1e-6f);
        EXPECT_NEAR(live(false), .12f, 1e-6f);
    }

    TEST_P(AttributeReplay, RecentDefaultsAccountForSpeed) {
        const int protocol = GetParam();
        for (const int delay : {0, 1, 2}) {
            Rig rig(protocol);
            rig.Seed();
            const auto adjusted = Attribute("minecraft:movement", .12f, .12f);
            const auto live = [&](bool sprinting) {
                return rig.session.Player().movementState.Predict(
                    sprinting, std::nullopt,
                    rig.session.Player().EffectsAt(rig.session.Movement().LastAuthTick()));
            };
            rig.Update({adjusted}, 0);
            for (int i = 0; i < delay; ++i) {
                EXPECT_NEAR(live(false), .12f, 1e-6f) << "the new default applies immediately";
                rig.Update({adjusted}, 0);
            }
            rig.Effect(1, 0, 0);
            const float expected = delay < 2 ? .12f : .144f;
            EXPECT_NEAR(live(true), expected * 1.3f, 1e-6f)
                << "only a recent default change can account for an incoming Speed I effect";
            EXPECT_NEAR(live(false), expected, 1e-6f);
        }
    }

    TEST_P(AttributeReplay, DefaultMayIncludeSpeed) {
        const int protocol = GetParam();
        for (const bool attributeFirst : {true, false}) {
            Rig rig(protocol);
            rig.Seed();
            const auto snapshot = Attribute("minecraft:movement", .12f, .12f);
            if (attributeFirst)
                rig.Update({snapshot}, 0, 7, false);
            rig.Effect(1, 0, 0);
            if (attributeFirst)
                MovementProtocolTestAccess::Attributes(rig.player, rig.session);
            else
                rig.Update({snapshot}, 0);
            const auto live = [&](bool sprinting) {
                return rig.session.Player().movementState.Predict(
                    sprinting, std::nullopt,
                    rig.session.Player().EffectsAt(rig.session.Movement().LastAuthTick()));
            };
            EXPECT_NEAR(live(false), .12f, 1e-6f)
                << "Speed I already included in the server default is counted once on its first tick";
            EXPECT_NEAR(live(true), .156f, 1e-6f);
        }
    }

    TEST_P(AttributeReplay, CorrectionHoldsThroughTheSprint) {
        const int protocol = GetParam();
        for (float defaultSpeed : {.1f, .12f}) {
            Rig rig(protocol);
            rig.Seed();
            rig.Frames({false, false, true, true, true, false, true, true});
            rig.Effect(1, 0, 100);
            rig.Update({Attribute("minecraft:movement", .12f, defaultSpeed)}, 103);
            EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 3), 1)
                << "a replayed correction holds through the sprint it arrives in, until the next start";
            EXPECT_NEAR(rig.Frame(2).speed, .156f, 1e-6f);
            EXPECT_NEAR(rig.Frame(3).speed, .12f, 1e-6f);
            EXPECT_NEAR(rig.Frame(5).speed, .12f, 1e-6f);
            EXPECT_NEAR(rig.Frame(6).speed, defaultSpeed * 1.3f, 1e-6f);
        }
    }

    TEST_P(AttributeReplay, SprintAndFreezeReplayInOrder) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed(.3f, .2f);
        constexpr std::array<bool, 8> sprint{false, true, true, false, false, true, false, false};
        constexpr std::array<float, 8> freeze{0, .2f, .4f, .6f, .8f, 1, .5f, 0};
        rig.Frames(sprint, freeze);
        rig.Update({Attribute("minecraft:movement", .6f, .4f)}, 101);
        EXPECT_EQ(rig.Frame(0).speed, .3f) << "the stamped frame retains its original raw current value";
        for (size_t i = 1; i < 8; ++i) {
            const float expected = (.4f - .05f * freeze[i]) * (sprint[i] ? 1.3f : 1.0f);
            EXPECT_NEAR(rig.Frame(i).speed, expected, 0.0000001f)
                << "attribute replay evaluates each saved sprint and freeze state in sequence";
        }
        EXPECT_EQ(rig.Frame(7).speed, .4f)
            << "removing a predicted sprint modifier retains the recomputed base, not packet current";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .6f)
            << "historical modifier evaluation does not overwrite the separately updated live model";
    }

    TEST_P(AttributeReplay, EqualValuesKeepLaterUpdates) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .4f)}, 106);
        auto acknowledgment = Attribute("minecraft:movement", .1f, .8f);
        proto::PlayerAttributesEntryModifiersEntry modifier;
        modifier.id = "4807483d-ec4e-4c8f-8c98-cb6e335f48b6";
        modifier.name = "Server modifier snapshot";
        modifier.amount = .15f;
        modifier.operation = 0;
        modifier.operand = 2;
        modifier.serializable = true;
        acknowledgment.modifiers.push_back(modifier);
        rig.Update({acknowledgment}, 101);
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .4f)
            << "an equal historical current value preserves newer live values and modifiers";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().base[2], .4f);
        EXPECT_TRUE(rig.session.Player().CaptureMovementAttribute().modifiers.empty());
        EXPECT_EQ(rig.Frame(1).speed, .1f)
            << "a matching acknowledgment does not create a history correction";
        EXPECT_EQ(rig.Frame(7).speed, .4f);
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 1), 0);
        rig.Update({acknowledgment, Attribute("minecraft:air_drag_modifier", .7f)}, 101);
        const auto& saved = MovementProtocolTestAccess::FrameMovementAttribute(rig.player, 1);
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .4f)
            << "mixed acknowledgments update only differing live attributes";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().base[2], .4f);
        EXPECT_EQ(rig.session.Player().AirDragAttribute(), .7f);
        EXPECT_EQ(saved.base[2], .8f)
            << "a required rewind retains even the matching entry's complete historical modifiers";
        ASSERT_EQ(saved.modifiers.size(), 1);
        EXPECT_EQ(saved.modifiers[0].id, modifier.id);
        EXPECT_EQ(saved.modifiers[0].amount, .15f);
        EXPECT_EQ(rig.Frame(7).speed, .4f)
            << "mixed attribute replay preserves a later separate movement update";
        EXPECT_EQ(rig.Frame(7).airDrag, .7f);
    }

    TEST_P(AttributeReplay, PendingRewindKeepsLaterArrivals) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .2f)}, 103, 7, false);
        rig.Update({Attribute("minecraft:movement", .1f, .7f)}, 101, 7, false);
        MovementProtocolTestAccess::Attributes(rig.player, rig.session);
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .1f)
            << "a pending attribute rewind suppresses the equal-value shortcut for later arrivals";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().base[2], .7f);
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 1), 1)
            << "same-drain attribute corrections preserve packet arrival and frame boundary order";
        EXPECT_EQ(rig.Frame(1).speed, .1f);
        EXPECT_EQ(rig.Frame(3).speed, .2f);
    }

    TEST_P(AttributeReplay, LatestFrameAcknowledgment) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        constexpr std::array<float, 8> freeze{.5f, .5f, .5f, .5f, .5f, .5f, .5f, .5f};
        rig.Frames({}, freeze);
        const float used = rig.Frame(7).speed;
        EXPECT_NE(used, rig.session.Player().CaptureMovementAttribute().value)
            << "latest-frame acknowledgment fixture separates evaluated and raw movement values";
        rig.Update({Attribute("minecraft:movement", used, .8f)}, 108);
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .1f)
            << "a latest-stamp acknowledgment compares the evaluated live value including freeze";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().base[2], .1f);
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 0);
        rig.Update({Attribute("minecraft:movement", .2f)}, 108);
        EXPECT_EQ(rig.Frame(7).speed, used)
            << "a changed latest-stamp value updates live state and queues the following frame";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .2f);
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 1);
        rig.Tick();
        EXPECT_EQ(rig.player.PredictionHistorySize(), 9)
            << "the next actual input records a changed latest-stamp attribute once";
        EXPECT_EQ(rig.Frame(8).speed, .2f);
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 8), 1);
    }

    TEST_P(AttributeReplay, OtherActorsAreIgnored) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .9f)}, 104, 8);
        EXPECT_EQ(rig.Frame(7).speed, .1f)
            << "another actor's attributes do not alter local movement or replay history";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .1f);
        rig.Update({Attribute("minecraft:movement", .5f)}, 0);
        EXPECT_EQ(rig.Frame(7).speed, .1f)
            << "an unstamped update applies live and records a future boundary without rewinding";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .5f);
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 1);
        MovementProtocolTestAccess::ReplayTransport(rig.session, false);
        rig.Tick();
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 1)
            << "failed transmission retains an unrecorded attribute event";
        EXPECT_EQ(rig.player.PredictionHistorySize(), 8);
        MovementProtocolTestAccess::ReplayTransport(rig.session, true);
        rig.Tick();
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 0)
            << "the next accepted frame records the pending attribute boundary exactly once";
        EXPECT_EQ(rig.player.PredictionHistorySize(), 9);
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 8), 1);
        rig.Update({Attribute("minecraft:movement", .2f)}, 104);
        EXPECT_EQ(rig.Frame(4).speed, .2f)
            << "earlier replay preserves an unstamped update across a failed-send gap";
        EXPECT_EQ(rig.Frame(7).speed, .2f);
        EXPECT_EQ(rig.Frame(8).speed, .5f);
    }

    TEST_P(AttributeReplay, StampsOutsideTheWindow) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .2f)}, 100);
        rig.Update({Attribute("minecraft:movement", .3f)}, 200);
        EXPECT_EQ(rig.Frame(0).speed, .1f)
            << "out-of-window stamps update the live state without inventing retained frames";
        EXPECT_EQ(rig.Frame(7).speed, .1f);
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().value, .3f);
        EXPECT_EQ(MovementProtocolTestAccess::PendingAttributes(rig.player), 2);
    }

    TEST_P(AttributeReplay, SubstitutedDefaults) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Frames();
        rig.Update({Attribute("minecraft:movement", .1f, .7f)}, 101);
        EXPECT_TRUE(rig.session.Player().CaptureMovementAttribute().known)
            << "a substituted default value is not mistaken for a present matching attribute";
        EXPECT_EQ(rig.session.Player().CaptureMovementAttribute().base[2], .7f);
        EXPECT_EQ(MovementProtocolTestAccess::AttributeEvents(rig.player, 1), 1);
    }

    TEST_P(AttributeReplay, SprintBoostStartsWithTheSprint) {
        const int protocol = GetParam();
        // Fast sprint resets at a high ping: the server's answers arrive in later sprints.
        Rig rig(protocol);
        rig.Seed();
        rig.input.OnKeyDown(rig.options.GetKey(Action::Forward).code);
        rig.input.OnKeyDown(rig.options.GetKey(Action::Sprint).code);
        const auto step = [&] {
            rig.Tick();
            return rig.Frame(rig.player.PredictionHistorySize() - 1).speed;
        };
        EXPECT_NEAR(step(), .13f, 1e-6f) << "the sprint boost applies on the tick it starts";
        rig.Update({Attribute("minecraft:movement", .1f)}, 0);
        EXPECT_EQ(step(), .1f) << "a late walking speed holds while the sprint goes on";
        EXPECT_EQ(step(), .1f);
        EXPECT_TRUE(rig.player.Sprinting());
        rig.ServerFlags(0);
        EXPECT_FALSE(rig.player.Sprinting()) << "the server's unstamped flags replace ours";
        const float restarted = step();
        EXPECT_NEAR(restarted, .13f, 1e-6f) << "the held key starts the sprint again and tells the server";
        EXPECT_TRUE(rig.player.Sprinting());
        EXPECT_NE(std::ranges::find(rig.sent.back().inputData, proto::InputData::StartSprinting),
                  rig.sent.back().inputData.end());
    }

    TEST_P(AttributeReplay, RealInputTicksReplay) {
        const int protocol = GetParam();
        Rig rig(protocol);
        rig.Seed();
        rig.input.OnKeyDown(rig.options.GetKey(Action::Forward).code);
        for (int i = 0; i < 4; ++i)
            rig.Tick();
        ASSERT_EQ(rig.player.PredictionHistorySize(), 4)
            << "attribute integration starts from four fully decoded, actually simulated input ticks";
        ASSERT_EQ(rig.sent.size(), 4);
        EXPECT_TRUE(rig.decoded);
        entt::registry actors;
        const entt::entity actor = actors.create();
        actors.ctx().insert_or_assign(movement::Terrain{&rig.world});
        MovementProtocolTestAccess::FrameBefore(rig.player, 1).restore(actors, actor);
        for (size_t i = 1; i < 4; ++i) {
            MovementProtocolTestAccess::FrameOrders(rig.player, i).restore(actors, actor);
            auto& attributes = actors.get<physics::Attributes>(actor);
            attributes.speed = .2f;
            attributes.airDrag = .5f;
            ecs::run(movement::bedrockMovement.travel, actors);
        }
        const auto& expected = actors.get<physics::State>(actor);
        const auto old = rig.player.State();
        rig.Update({Attribute("minecraft:movement", .2f), Attribute("minecraft:air_drag_modifier", .5f)}, 1);
        EXPECT_TRUE(SameState(rig.player.State(), expected))
            << "a real stamped packet replays the trajectory with corrected movement and drag values";
        EXPECT_FALSE(SameState(old, expected));
        EXPECT_EQ(rig.sent.size(), size_t{4}) << "history replay does not duplicate old input packets";
        rig.Tick();
        ASSERT_EQ(rig.sent.size(), 5)
            << "the next outgoing input uses the corrected trajectory and post-step velocity";
        EXPECT_TRUE(rig.decoded);
        EXPECT_EQ(rig.sent.back().delta.x, static_cast<float>(rig.player.State().vx));
        EXPECT_EQ(rig.sent.back().delta.y, static_cast<float>(rig.player.State().vy));
        EXPECT_EQ(rig.sent.back().delta.z, static_cast<float>(rig.player.State().vz));
    }

    TEST(ReplayTransfer, TheNextServerStartsWithAnEmptyWorld) {
        for (const bool keepWorld : {false, true}) {
            bedrock::GameSession session;
            session.BeginReplayMode("transfer", 7, kBedrockProtocol);
            session.NetLevel().EnsureChunk(0, 0);
            session.Player().vitals.health = 3;
            // A jump back in the replay keeps the blocks of a later moment.
            session.Observers().worldRetained = keepWorld;
            session.InjectIncoming(recording::kTransferRecord, {});
            EXPECT_EQ(session.NetLevel().HasChunk(0, 0), keepWorld);
            EXPECT_EQ(session.Player().vitals.health, session::Vitals{}.health);
        }
    }
}
