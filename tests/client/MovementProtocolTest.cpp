#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "MovementProtocolFixtures.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "network/Stream.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace {
    using namespace perlin;

    template <class P> void Inject(GameSession& session, const P& packet) {
        session.InjectIncoming(P::kId, net::Encode(packet));
    }

    bool Has(const proto::PlayerAuthInputPacket& packet, proto::InputData flag) {
        return std::ranges::find(packet.inputData, flag) != packet.inputData.end();
    }

    struct Rig {
        bedrock::GameSession session;
        movement::MoveInput move;
        std::vector<proto::PlayerAuthInputPacket> attempts;
        std::vector<uint8_t> predictionSyncBody;
        int predictionSyncs = 0;
        bool decodeOk = true;
        std::function<void()> afterAttempt;

        explicit Rig(int protocol = kBedrockProtocol) {
            session.BeginReplayMode("movement", 7, protocol);
            MovementProtocolTestAccess::Initialize(session);
            session.Movement().SetPose(0, 64, 0, 0, 0);
            move.position[1] = 64;
            session.Observers().SetSentTap([this](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id == proto::ClientMovementPredictionSyncPacket::kId) {
                    ++predictionSyncs;
                    predictionSyncBody = bytes;
                }
                if (id != proto::PlayerAuthInputPacket::kId)
                    return;
                proto::PlayerAuthInputPacket packet;
                net::ReadStream stream(bytes.data(), bytes.size());
                decodeOk &= proto::Read(stream, packet) && stream.remaining() == 0;
                attempts.push_back(std::move(packet));
                if (auto callback = std::exchange(afterAttempt, {}))
                    callback();
            });
        }

        ~Rig() {
            session.Observers().SetSentTap({});
        }

        void Teleport(float x) {
            proto::MovePlayerPacket packet;
            packet.runtimeId = 7;
            packet.position = {x, 65.62001f, 0};
            packet.mode = proto::MovePlayerPacketMode::Teleport;
            packet.teleport.emplace();
            Inject(session, packet);
        }

        void BlockAction(proto::Action action, int x) {
            session.Actions().SendBreakAction(static_cast<uint32_t>(action), x, 64, 0, 1);
        }

        void MovementAttributes() {
            proto::UpdateAttributesPacket attributes;
            attributes.runtimeEntityId = 7;
            for (const char* name :
                 {"minecraft:movement", "minecraft:underwater_movement", "minecraft:lava_movement",
                  "minecraft:horse.jump_strength", "minecraft:health", "minecraft:player.hunger"}) {
                proto::PlayerAttributesEntry entry;
                entry.name = name;
                entry.max = entry.defaultMax = 100;
                entry.current = entry.default_ = 1;
                attributes.attributes.push_back(std::move(entry));
            }
            Inject(session, attributes);
            for (const auto& update : session.Player().TakeAttributeUpdates())
                session.Player().ApplyAttributeUpdate(update);
        }
    };
}

namespace perlin::test {
    TEST(MovementProtocol, LatencyReplies) {
        for (const int profile : {2193, kBedrockProtocol}) {
            Rig rig(profile);
            std::vector<std::vector<uint8_t>> replies;
            rig.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id == proto::NetworkStackLatencyPacket::kId)
                    replies.push_back(bytes);
            });
            constexpr auto id = proto::NetworkStackLatencyPacket::kId;
            rig.session.InjectIncoming(id, {7, 0, 0, 0, 0, 0, 0, 0, 0});
            EXPECT_TRUE(replies.empty()) << "client-origin latency packets do not trigger a reply";
            rig.session.InjectIncoming(id, {7, 0, 0, 0, 0, 0, 0, 0, 1});
            EXPECT_EQ(replies, (std::vector<std::vector<uint8_t>>{{192, 207, 106, 0, 0, 0, 0, 0, 1}}))
                << "latency replies encode the native nanosecond timestamp and server flag";
            rig.session.Observers().SetSentTap({});
        }
    }

    TEST(MovementProtocol, ActionsUseTheTickPosition) {
        Rig rig;
        rig.move.position[0] = 3;
        rig.session.Actions().SendMove(rig.move);
        const auto ticked = rig.attempts.back().position;
        std::vector<proto::TransactionTransactionDataCase1> sent;
        rig.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            proto::InventoryTransactionPacket packet;
            net::ReadStream stream(bytes.data(), bytes.size());
            if (id == packet.kId && proto::Read(stream, packet))
                if (const auto* data = std::get_if<proto::TransactionTransactionDataCase1>(
                        &packet.transaction.transactionData))
                    sent.push_back(*data);
        });
        // The frame is drawn between two ticks while the player moves.
        const float eye[3] = {3.14f, 65.7f, 0.2f}, click[3] = {5, 65, 0};
        rig.session.Actions().SendAttackEntity(9, eye, click);
        rig.session.Actions().SendInteractEntity(9, eye, click);
        EXPECT_EQ(sent.size(), size_t{2}) << "a hit and an interaction are sent";
        for (const auto& action : sent) {
            EXPECT_EQ(action.playerPos.x, ticked.x)
                << "acting on an entity reports the position of the last movement tick";
            EXPECT_EQ(action.playerPos.y, ticked.y);
            EXPECT_EQ(action.playerPos.z, ticked.z);
            EXPECT_EQ(action.clickPos.x, click[0]);
        }
    }

    TEST(MovementProtocol, CustomItemUseMovement) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            Rig rig(protocol);
            rig.session.NetLevel().EnsureChunk(0, 0);
            MovementProtocolTestAccess::SettleColumn(rig.session, 0, 0);
            LevelCollision world(rig.session.NetLevel(), nullptr);
            Input input;
            Options options;
            InputManager controls(input, options);
            input.OnKeyDown(options.GetKey(Action::Forward).code);
            input.OnMouseDown(Mouse::Right);
            controls.Poll();
            LocalPlayer player;
            Camera camera;
            camera.yaw = 90;
            physics::State state;
            state.x = state.z = 8;
            state.y = 64;
            MovementProtocolTestAccess::Place(player, state);
            const std::array<float, 5> modifiers{0.5f, 0.2f, 1.0f, 0.0f, -0.5f};
            for (const float modifier : modifiers) {
                player.SetItemSlow(true, 0, false, modifier);
                const size_t before = rig.attempts.size();
                MovementProtocolTestAccess::Tick(player, rig.session, controls, camera, world);
                EXPECT_TRUE(rig.decodeOk)
                    << "custom item-use movement produces a fully decoded auth-input packet";
                ASSERT_EQ(rig.attempts.size(), before + 1);
                ASSERT_GT(rig.attempts.size(), before)
                    << "item-use movement squares the configured modifier once without clamping it";
                EXPECT_EQ(rig.attempts.back().moveVector.z, modifier * modifier);
                EXPECT_EQ(rig.attempts.back().moveVector.x, 0);
            }
            bool snapshot = player.PredictionHistorySize() == modifiers.size();
            if (snapshot)
                for (size_t i = 0; i < modifiers.size(); ++i)
                    snapshot &= MovementProtocolTestAccess::FrameOrders(player, i)
                                    .get<physics::MoveVector>()
                                    .forward == modifiers[i] * modifiers[i];
            EXPECT_TRUE(snapshot)
                << "prediction records retain each tick's already attenuated movement input";
            const auto predicted = player.State();
            player.SetItemSlow(true, 0, false, 0.8f);
            MovementProtocolTestAccess::Replay(player, rig.session, 0);
            EXPECT_EQ(player.State().x, predicted.x)
                << "replaying earlier movement uses its saved modifiers after the active item changes";
            EXPECT_EQ(player.State().y, predicted.y);
            EXPECT_EQ(player.State().z, predicted.z);
            EXPECT_EQ(player.State().vx, predicted.vx);
            EXPECT_EQ(player.State().vy, predicted.vy);
            EXPECT_EQ(player.State().vz, predicted.vz);
        }
    }

    TEST(MovementProtocol, CameraControl) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            struct Air final : physics::World {
                physics::BlockShape Query(int, int, int) const override {
                    return {};
                }
            } world;
            Rig rig(protocol);
            MovementProtocolTestAccess::SettleColumn(rig.session, 0, 0);
            Input input;
            Options options;
            InputManager controls(input, options);
            LocalPlayer player;
            Camera actorView;
            actorView.yaw = 90;
            actorView.pitch = 23;
            const auto step = [&] {
                physics::State state;
                state.x = state.z = 0.5;
                state.y = 64;
                MovementProtocolTestAccess::Place(player, state);
                const size_t before = rig.attempts.size();
                MovementProtocolTestAccess::Tick(player, rig.session, controls, actorView, world);
                EXPECT_TRUE(rig.decodeOk)
                    << "camera control simulation emits one fully decoded movement packet";
                EXPECT_EQ(rig.attempts.size(), before + 1);
            };
            const auto orientation = [&] {
                if (rig.attempts.empty())
                    return false;
                const auto& packet = rig.attempts.back();
                return packet.yaw == 0 && packet.pitch == -23 && player.State().yaw == 0;
            };
            player.SetCameraControl(0, 0);
            player.SetCameraView(std::array<float, 3>{0.8f, 0.6f, 0});
            step();
            EXPECT_TRUE(orientation())
                << "locked player-relative control does not turn an idle actor toward a detached camera";
            EXPECT_EQ(player.State().vx, 0);
            EXPECT_EQ(player.State().vz, 0);
            ASSERT_FALSE(rig.attempts.empty())
                << "auth input carries independent camera direction without replacing actor or interaction rotation";
            EXPECT_EQ(rig.attempts.back().cameraOrientation.x, 0.8f);
            EXPECT_EQ(rig.attempts.back().cameraOrientation.y, 0.6f);
            EXPECT_EQ(rig.attempts.back().cameraOrientation.z, 0);
            EXPECT_NEAR(rig.attempts.back().interactRotation.x, -23, 0.006f);
            EXPECT_NEAR(rig.attempts.back().interactRotation.z, 0, 0.006f);
            input.OnKeyDown(options.GetKey(Action::Forward).code);
            step();
            EXPECT_TRUE(orientation())
                << "locked player-relative forward motion follows actor yaw rather than detached camera yaw";
            EXPECT_GT(player.State().vz, 0);
            EXPECT_LT(std::fabs(player.State().vx), 0.00001);
            input.OnKeyUp(options.GetKey(Action::Forward).code);
            input.OnKeyDown(options.GetKey(Action::Right).code);
            player.SetCameraControl(0, -90);
            step();
            EXPECT_TRUE(orientation())
                << "locked player-relative strafe preserves actor orientation while the detached camera turns";
            EXPECT_LT(player.State().vx, 0);
            EXPECT_LT(std::fabs(player.State().vz), 0.00001);
            player.SetCameraControl(-1, 180);
            step();
            EXPECT_TRUE(orientation())
                << "clearing camera controls resumes the same player-relative movement and look";
            EXPECT_LT(player.State().vx, 0);
            player.SetCameraView(std::nullopt);
            step();
            EXPECT_TRUE(orientation())
                << "clearing a camera view restores the existing actor-derived direction fallback";
            ASSERT_FALSE(rig.attempts.empty());
            EXPECT_LT(std::fabs(rig.attempts.back().cameraOrientation.x), 0.00001f);
            EXPECT_NEAR(rig.attempts.back().cameraOrientation.y, std::sin(glm::radians(23.0f)), 0.00001f);
            EXPECT_NEAR(rig.attempts.back().cameraOrientation.z, std::cos(glm::radians(23.0f)), 0.00001f);
        }
    }

    TEST(MovementProtocol, CameraRelativeMovement) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            struct Air final : physics::World {
                physics::BlockShape Query(int, int, int) const override {
                    return {};
                }
            } world;
            Rig rig(protocol);
            MovementProtocolTestAccess::SettleColumn(rig.session, 0, 0);
            const auto approxEqual = [](float a, float b) {
                return std::fabs(a - b) < 0.00002f;
            };
            struct Sample {
                proto::PlayerAuthInputPacket packet;
                physics::State state;
            };
            const auto simulate = [&](int scheme, float forward, float strafe, bool itemSlow = false,
                                      bool sneak = false) {
                Input input;
                Options options;
                InputManager controls(input, options);
                input.NoteDevice(InputDevice::Gamepad);
                input.SetPadMove(strafe, -forward);
                if (itemSlow)
                    input.OnMouseDown(Mouse::Right);
                if (sneak)
                    input.OnKeyDown(options.GetKey(Action::Sneak).code);
                controls.Poll();
                LocalPlayer player;
                player.SetCameraControl(scheme, 0);
                player.SetItemSlow(itemSlow);
                Camera actorView;
                actorView.yaw = 90;
                actorView.pitch = 23;
                physics::State state;
                state.x = state.z = 0.5;
                state.y = 64;
                MovementProtocolTestAccess::Place(player, state);
                const size_t before = rig.attempts.size();
                MovementProtocolTestAccess::Tick(player, rig.session, controls, actorView, world);
                EXPECT_TRUE(rig.decodeOk)
                    << "native camera movement transform emits one decodable auth-input packet";
                EXPECT_EQ(rig.attempts.size(), before + 1);
                return Sample{rig.attempts.size() > before ? rig.attempts.back()
                                                           : proto::PlayerAuthInputPacket{},
                              player.State()};
            };
            const auto relative = simulate(1, 0.25f, 0);
            EXPECT_TRUE(approxEqual(relative.packet.yaw, -90))
                << "camera-relative movement faces its travel direction without losing analog magnitude";
            EXPECT_EQ(relative.packet.pitch, 0);
            EXPECT_TRUE(approxEqual(relative.packet.moveVector.z, 0.25f));
            EXPECT_EQ(relative.packet.moveVector.x, 0);
            EXPECT_GT(relative.state.vx, 0);
            EXPECT_LT(std::fabs(relative.state.vz), 0.00001);
            const auto independent = simulate(2, 1, 0);
            EXPECT_EQ(independent.packet.yaw, 0)
                << "camera-relative strafe rotates movement into actor space and preserves actor yaw";
            EXPECT_EQ(independent.packet.pitch, 0);
            EXPECT_TRUE(approxEqual(independent.packet.moveVector.x, 1));
            EXPECT_LT(std::fabs(independent.packet.moveVector.z), 0.00001);
            EXPECT_GT(independent.state.vx, 0);
            EXPECT_LT(std::fabs(independent.state.vz), 0.00001);
            const auto diagonal = simulate(2, 0.6f, 0.8f);
            EXPECT_EQ(diagonal.packet.yaw, 0)
                << "camera-relative strafe preserves both components and length of diagonal input";
            EXPECT_TRUE(approxEqual(diagonal.packet.moveVector.x, 0.6f));
            EXPECT_TRUE(approxEqual(diagonal.packet.moveVector.z, 0.8f));
            const auto right = simulate(3, 0, 1);
            EXPECT_TRUE(approxEqual(right.packet.yaw, 10))
                << "player-relative right input turns ten degrees without lateral travel or erasing raw intent";
            EXPECT_EQ(right.packet.pitch, 0);
            EXPECT_EQ(right.packet.moveVector.x, 0);
            EXPECT_EQ(right.packet.moveVector.z, 0);
            EXPECT_EQ(right.state.vx, 0);
            EXPECT_EQ(right.state.vz, 0);
            EXPECT_TRUE(Has(right.packet, proto::InputData::Right));
            const auto left = simulate(3, 0, -1);
            EXPECT_TRUE(approxEqual(left.packet.yaw, -10))
                << "player-relative left input turns in the opposite direction without strafing";
            EXPECT_EQ(left.packet.moveVector.x, 0);
            EXPECT_EQ(left.packet.moveVector.z, 0);
            const auto forward = simulate(3, 1, 0);
            EXPECT_EQ(forward.packet.yaw, 0)
                << "player-relative full forward input follows actor orientation and clears pitch";
            EXPECT_EQ(forward.packet.pitch, 0);
            EXPECT_TRUE(approxEqual(forward.packet.moveVector.z, 1));
            EXPECT_GT(forward.state.vz, 0);
            const auto back = simulate(3, -1, 0);
            EXPECT_EQ(back.packet.yaw, 0) << "player-relative full backward input keeps actor yaw";
            EXPECT_TRUE(approxEqual(back.packet.moveVector.z, -1));
            EXPECT_LT(back.state.vz, 0);
            const auto turn = simulate(3, 0.75f, 0.25f);
            EXPECT_TRUE(approxEqual(turn.packet.yaw, 5.78125f))
                << "player-relative partial turn uses the recovered cubic curve and retains shallow travel";
            EXPECT_TRUE(approxEqual(turn.packet.moveVector.z, 0.75f));
            EXPECT_TRUE(approxEqual(turn.packet.moveVector.x, -0.25f));
            const auto slowed = simulate(3, 0.75f, 0.25f, true);
            EXPECT_TRUE(approxEqual(slowed.packet.yaw, 5.78125f))
                << "item-use slowdown follows camera turning rather than changing the turn threshold";
            EXPECT_TRUE(approxEqual(slowed.packet.moveVector.z, 0.091875f));
            EXPECT_TRUE(approxEqual(slowed.packet.moveVector.x, -0.030625f));
            const auto sneak = simulate(3, 1, 0, false, true);
            EXPECT_TRUE(approxEqual(sneak.packet.yaw, -9.73f))
                << "native player-relative transform sees the already sneak-scaled movement vector";
            EXPECT_EQ(sneak.packet.moveVector.x, 0);
            EXPECT_EQ(sneak.packet.moveVector.z, 0);
            const auto deadzone = simulate(3, 0, 0.1f);
            EXPECT_EQ(deadzone.packet.yaw, 0)
                << "player-relative movement at the native deadzone neither travels nor resets pitch";
            EXPECT_EQ(deadzone.packet.pitch, -23);
            EXPECT_EQ(deadzone.packet.moveVector.x, 0);
            EXPECT_EQ(deadzone.packet.moveVector.z, 0);
            const auto above = simulate(3, 0, 0.1001f);
            EXPECT_TRUE(approxEqual(above.packet.yaw, 10))
                << "player-relative movement above the deadzone applies turning and pitch reset";
            EXPECT_EQ(above.packet.pitch, 0);
            EXPECT_EQ(above.packet.moveVector.x, 0);
            EXPECT_EQ(above.packet.moveVector.z, 0);

            Input input;
            Options options;
            InputManager controls(input, options);
            LocalPlayer player;
            Camera actorView;
            actorView.yaw = 90;
            actorView.pitch = 23;
            physics::State state;
            state.x = state.z = 0.5;
            state.y = 64;
            for (int scheme : {2, 4}) {
                player.SetCameraControl(scheme, 0);
                MovementProtocolTestAccess::Place(player, state);
                MovementProtocolTestAccess::Tick(player, rig.session, controls, actorView, world);
                ASSERT_FALSE(rig.attempts.empty())
                    << "entering an absolute-aim strafe control resets pitch even without movement";
                EXPECT_EQ(rig.attempts.back().pitch, 0);
                EXPECT_EQ(rig.attempts.back().yaw, 0);
                player.RequestCameraControlPitchReset();
                actorView.pitch = 47;
                MovementProtocolTestAccess::Place(player, state);
                MovementProtocolTestAccess::Tick(player, rig.session, controls, actorView, world);
                ASSERT_FALSE(rig.attempts.empty())
                    << "a repeated strafe control packet can request another idle pitch reset";
                EXPECT_EQ(rig.attempts.back().pitch, 0);
                EXPECT_EQ(rig.attempts.back().yaw, 0);
            }
        }
    }

    TEST(MovementProtocol, InvalidInputKeepsTheFrame) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            Rig rig(protocol);
            rig.Teleport(4);
            rig.session.Movement().QueueInputFlag(InputFlag::StartUsingItem);
            rig.BlockAction(proto::Action::StartBreak, 1);
            // AbortBreak carries coordinates in all three formats; the older
            // StopBreak action has no position payload.
            rig.BlockAction(proto::Action::AbortBreak, 2);

            auto malformed = rig.move;
            if (protocol == 944) {
                // This older codec requires a transaction when its flag is set.
                // Protocols 2193/2225 encode the transaction as an independent
                // presence optional, so this is not their encoding-failure case.
                malformed.flags.push_back(static_cast<uint32_t>(proto::InputData::ItemInteract));
                EXPECT_FALSE(rig.session.Actions().SendMove(malformed))
                    << "944 absent flagged transaction fails before transport or frame-tick mutation";
                EXPECT_EQ(rig.session.Movement().LastAuthTick(), 0);
                EXPECT_TRUE(rig.attempts.empty());
            }
            malformed = rig.move;
            malformed.rawX = std::numeric_limits<float>::quiet_NaN();
            EXPECT_FALSE(rig.session.Actions().SendMove(malformed))
                << "invalid raw input leaves the movement frame and pending actions intact";
            EXPECT_EQ(rig.session.Movement().LastAuthTick(), 0);
            EXPECT_TRUE(rig.attempts.empty());
            malformed = rig.move;
            malformed.cameraOrientation = std::array<float, 3>{0, std::numeric_limits<float>::quiet_NaN(), 1};
            EXPECT_FALSE(rig.session.Actions().SendMove(malformed))
                << "invalid camera direction leaves the movement frame and pending actions intact";
            EXPECT_EQ(rig.session.Movement().LastAuthTick(), 0);
            EXPECT_TRUE(rig.attempts.empty());

            MovementProtocolTestAccess::ReplayTransport(rig.session, false);
            EXPECT_FALSE(rig.session.Actions().SendMove(rig.move))
                << "an encoded frame advances simulation time even if transport fails";
            EXPECT_EQ(rig.session.Movement().LastAuthTick(), 1);
            MovementProtocolTestAccess::ReplayTransport(rig.session, true);
            EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
                << "the next movement frame can retry pending protocol state";
            ASSERT_EQ(rig.attempts.size(), 2);
            EXPECT_TRUE(rig.decodeOk);
            if (rig.attempts.size() >= 2) {
                const auto& retry = rig.attempts.back();
                EXPECT_EQ(retry.tick, 2)
                    << "failed transmission does not lose the teleport acknowledgment or queued input flag";
                EXPECT_TRUE(Has(retry, proto::InputData::HandledTeleport));
                EXPECT_TRUE(Has(retry, proto::InputData::StartUsingItem));
                ASSERT_TRUE(retry.blockAction)
                    << "the pending actions survive failed encoding and transmission";
                ASSERT_EQ(retry.blockAction->size(), 2) << "one packet takes all of them, in their order";
                EXPECT_EQ(retry.blockAction->front().action, proto::Action::StartBreak);
                EXPECT_EQ(retry.blockAction->front().position.x, 1);
                EXPECT_EQ(retry.blockAction->back().action, proto::Action::AbortBreak);
                EXPECT_EQ(retry.blockAction->back().position.x, 2);
            }
            EXPECT_TRUE(rig.session.Actions().SendMove(rig.move));
            if (!rig.attempts.empty()) {
                const auto& next = rig.attempts.back();
                EXPECT_FALSE(next.blockAction) << "accepted state is consumed once";
                EXPECT_FALSE(Has(next, proto::InputData::HandledTeleport));
                EXPECT_FALSE(Has(next, proto::InputData::StartUsingItem));
            }
        }
    }

    TEST(MovementProtocol, FailedSendsRetainEffectsOnlyWithinThePredictionWindow) {
        Rig rig;
        rig.session.NetLevel().EnsureChunk(0, 0);
        MovementProtocolTestAccess::SettleColumn(rig.session, 0, 0);
        LevelCollision world(rig.session.NetLevel(), nullptr);
        Input input;
        Options options;
        InputManager controls(input, options);
        LocalPlayer player;
        Camera camera;
        physics::State state;
        state.x = state.z = 8;
        state.y = 64;
        MovementProtocolTestAccess::Place(player, state);
        MovementProtocolTestAccess::ReplayTransport(rig.session, false);
        constexpr size_t limit = movement::PredictedTicks::kLimit;
        for (size_t tick = 0; tick < limit; ++tick) {
            rig.session.Player().pendingEffectUpdates.push_back({.id = 1, .active = true, .duration = 40});
            MovementProtocolTestAccess::Effects(player, rig.session);
            ASSERT_EQ(MovementProtocolTestAccess::PendingEffects(player), tick + 1);
            MovementProtocolTestAccess::Tick(player, rig.session, controls, camera, world);
        }
        EXPECT_EQ(MovementProtocolTestAccess::PendingEffects(player), 0u);
        EXPECT_EQ(rig.attempts.size(), limit);
    }

    TEST(MovementProtocol, HeadRotationKeepsThisFramesMouseYaw) {
        Rig rig;
        LocalPlayer player;
        Camera camera;
        camera.yaw = 107.25f;
        session::ServerMotion head;
        head.hasRotation = true;
        head.pitch = 17;
        MovementProtocolTestAccess::ReceiveMotion(player, rig.session, camera, head);
        EXPECT_FLOAT_EQ(camera.yaw, 107.25f);
        EXPECT_FLOAT_EQ(camera.pitch, -17);
    }

    TEST(MovementProtocol, RepeatedFlagsStayBoundedAcrossFailedAndReentrantSends) {
        Rig rig;
        auto& movement = rig.session.Movement();
        for (int i = 0; i < 100000; ++i)
            movement.QueueInputFlag(InputFlag::MissedSwing);
        ASSERT_EQ(movement.pendingInputFlags.size(), 1u);
        MovementProtocolTestAccess::ReplayTransport(rig.session, false);
        rig.afterAttempt = [&] {
            movement.QueueInputFlag(InputFlag::MissedSwing);
        };
        EXPECT_FALSE(rig.session.Actions().SendMove(rig.move));
        EXPECT_EQ(movement.pendingInputFlags.size(), 1u);
        MovementProtocolTestAccess::ReplayTransport(rig.session, true);
        rig.afterAttempt = [&] {
            movement.QueueInputFlag(InputFlag::MissedSwing);
        };
        ASSERT_TRUE(rig.session.Actions().SendMove(rig.move));
        ASSERT_TRUE(rig.session.Actions().SendMove(rig.move));
        ASSERT_EQ(rig.attempts.size(), 3u);
        EXPECT_TRUE(Has(rig.attempts[1], proto::InputData::MissedSwing));
        EXPECT_TRUE(Has(rig.attempts[2], proto::InputData::MissedSwing));
        EXPECT_TRUE(movement.pendingInputFlags.empty());
    }

    TEST(MovementProtocol, QueuedBreakPrecedesCurrentInput) {
        Rig rig;
        rig.BlockAction(proto::Action::StartBreak, 1);
        rig.move.hasBlockAction = true;
        rig.move.blockAction = {static_cast<uint32_t>(proto::Action::AbortBreak), 2, 64, 0, 1};
        ASSERT_TRUE(rig.session.Actions().SendMove(rig.move));
        ASSERT_EQ(rig.attempts.size(), 1u);
        const auto& actions = rig.attempts.front().blockAction;
        ASSERT_TRUE(actions);
        ASSERT_EQ(actions->size(), 2u);
        EXPECT_EQ(actions->front().action, proto::Action::StartBreak);
        EXPECT_EQ(actions->back().action, proto::Action::AbortBreak);
    }

    TEST(MovementProtocol, StateQueuedDuringASend) {
        Rig rig;
        rig.Teleport(1);
        rig.session.Movement().QueueInputFlag(InputFlag::StartUsingItem);
        rig.BlockAction(proto::Action::StartBreak, 1);
        rig.afterAttempt = [&] {
            rig.Teleport(2);
            rig.session.Movement().QueueInputFlag(InputFlag::MissedSwing);
            rig.BlockAction(proto::Action::StopBreak, 2);
        };
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
            << "new state may be queued while an earlier movement packet is transmitted";
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move));
        ASSERT_EQ(rig.attempts.size(), 2);
        const auto& next = rig.attempts.back();
        EXPECT_TRUE(Has(next, proto::InputData::HandledTeleport))
            << "committing the old snapshot preserves newly queued flags, actions, and teleport";
        EXPECT_TRUE(Has(next, proto::InputData::MissedSwing));
        EXPECT_FALSE(Has(next, proto::InputData::StartUsingItem));
        ASSERT_TRUE(next.blockAction);
        EXPECT_EQ(next.blockAction->size(), 1);
        EXPECT_EQ(next.blockAction->front().position.x, 2);
    }

    TEST(MovementProtocol, PredictionSyncWaitsForAttributes) {
        Rig rig;
        rig.session.Movement().ArmPredictionSync();
        bool sent = true;
        for (int i = 0; i < 200; ++i)
            sent &= rig.session.Actions().SendMove(rig.move);
        EXPECT_TRUE(sent) << "a due prediction sync waits for its required player attributes";
        EXPECT_EQ(rig.predictionSyncs, 0);
        rig.MovementAttributes();
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
            << "a previously due sync retries once the required attributes arrive";
        EXPECT_EQ(rig.predictionSyncs, 1);
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
            << "an accepted prediction sync does not repeat on every movement frame";
        EXPECT_EQ(rig.predictionSyncs, 1);
    }

    TEST(MovementProtocol, ResetClearsMovement) {
        Rig rig;
        rig.Teleport(4);
        rig.session.Movement().QueueInputFlag(InputFlag::MissedSwing);
        rig.BlockAction(proto::Action::StartBreak, 1);
        MovementProtocolTestAccess::Reset(rig.session);
        EXPECT_FALSE(rig.session.Loading().Initialized())
            << "a connection reset clears movement initialization and frame state";
        EXPECT_EQ(rig.session.Movement().LastAuthTick(), 0);
        MovementProtocolTestAccess::ReplayTransport(rig.session, false);
        EXPECT_FALSE(MovementProtocolTestAccess::SendInitialized(rig.session))
            << "failed initialization transmission cannot enable movement packets";
        EXPECT_FALSE(rig.session.Loading().Initialized());
        MovementProtocolTestAccess::ReplayTransport(rig.session, true);
        EXPECT_TRUE(MovementProtocolTestAccess::SendInitialized(rig.session))
            << "accepted initialization enables movement packets";
        EXPECT_TRUE(rig.session.Loading().Initialized());
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
            << "a new connection does not inherit the old movement queues";
        ASSERT_EQ(rig.attempts.size(), 1);
        EXPECT_FALSE(rig.attempts.back().blockAction);
        EXPECT_FALSE(Has(rig.attempts.back(), proto::InputData::HandledTeleport));
        EXPECT_FALSE(Has(rig.attempts.back(), proto::InputData::MissedSwing));
    }

    TEST(MovementProtocol, SpawnOnTheSameConnection) {
        Rig rig;
        MovementProtocolTestAccess::MarkInitialSpawn(rig.session);
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move)) << "initial movement can be sent";
        const auto tick = rig.session.Movement().LastAuthTick();
        // A proxy can issue another PlayerSpawn without sending StartGame.
        rig.session.Movement().SetPose(320, 64, 0, 0, 0);
        proto::PlayStatusPacket spawn;
        spawn.status = proto::PlayStatusPacketStatus::PlayerSpawn;
        Inject(rig.session, spawn);
        EXPECT_FALSE(rig.session.Loading().Initialized())
            << "same-connection spawn begins a new initialization cycle";
        EXPECT_TRUE(MovementProtocolTestAccess::RepeatedSpawn(rig.session));
        const auto started = MovementProtocolTestAccess::SpawnTime(rig.session);
        Inject(rig.session, spawn);
        EXPECT_EQ(started, MovementProtocolTestAccess::SpawnTime(rig.session))
            << "duplicate pending spawn does not restart the loading deadline";
        MovementProtocolTestAccess::FinishSpawn(rig.session);
        EXPECT_FALSE(rig.session.Loading().Initialized()) << "the world waits for current spawn terrain";
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move)) << "the player goes on reporting its input";
        // At the corner of four columns, merely announcing the central
        // column cannot prove that the collision footprint is loaded.
        for (int z = -1; z <= 0; ++z)
            for (int x = 19; x <= 20; ++x) {
                rig.session.NetLevel().EnsureChunk(x, z, true);
                MovementProtocolTestAccess::SettleColumn(rig.session, x, z);
            }
        MovementProtocolTestAccess::FinishSpawn(rig.session);
        EXPECT_FALSE(rig.session.Loading().Initialized()) << "streaming placeholders are not ready terrain";
        for (int z = -1; z <= 0; ++z)
            for (int x = 19; x <= 20; ++x)
                rig.session.NetLevel().MarkComplete(x, z);
        MovementProtocolTestAccess::FinishSpawn(rig.session);
        EXPECT_TRUE(rig.session.Loading().Initialized())
            << "new spawn is acknowledged when its collision footprint is ready";
        EXPECT_FALSE(MovementProtocolTestAccess::RepeatedSpawn(rig.session));
        EXPECT_EQ(rig.session.Movement().LastAuthTick(), tick + 1)
            << "same-connection spawn preserves the movement tick sequence";
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move));
        EXPECT_EQ(rig.session.Movement().LastAuthTick(), tick + 2);
    }

    TEST(MovementProtocol, StartPosition) {
        bedrock::GameSession session;
        session.BeginReplayMode("start-position", 7, kBedrockProtocol);
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.playerPosition = {150000, 20000, -150000};
        Inject(session, start);
        float position[3]{};
        session.Loading().GetStartPosition(position);
        EXPECT_TRUE(session.Movement().Pose().known)
            << "StartGame accepts finite distant coordinates inside Perlin's simulation envelope";
        EXPECT_EQ(session.Movement().Pose().x, 150000);
        EXPECT_EQ(session.Movement().Pose().y, 20000);
        EXPECT_EQ(session.Movement().Pose().z, -150000);
        EXPECT_TRUE(session.Loading().HasStartPosition());
        EXPECT_EQ(position[0], 150000);
        EXPECT_EQ(position[1], 20000);
    }

    TEST(MovementProtocol, InvalidStartPosition) {
        for (float invalidY :
             {std::numeric_limits<float>::quiet_NaN(), movement::kPositionLimit, -movement::kPositionLimit}) {
            bedrock::GameSession session;
            session.BeginReplayMode("invalid-start-position", 7, kBedrockProtocol);
            proto::StartGamePacket start;
            start.runtimeEntityId = 7;
            start.playerPosition = {1, invalidY, 3};
            Inject(session, start);
            EXPECT_FALSE(session.Movement().Pose().known)
                << "StartGame validates all axes before storing its initial or fallback position";
            EXPECT_FALSE(session.Loading().HasStartPosition());
        }
    }

    TEST(MovementProtocol, RespawnPosition) {
        Rig rig;
        proto::RespawnPacket respawn;
        respawn.state = 1;
        respawn.position = {150000, 20000, -150000};
        Inject(rig.session, respawn);
        session::ServerMotion motion;
        EXPECT_EQ(rig.session.Movement().Pose().x, 150000)
            << "Respawn converts distant eye coordinates into a queued feet-position teleport";
        EXPECT_EQ(rig.session.Movement().Pose().y, 20000 - kPlayerEyeHeight);
        EXPECT_TRUE(rig.session.Movement().TakeServerMotion(motion));
        EXPECT_TRUE(motion.teleport);
        respawn.position.x = movement::kPositionLimit;
        Inject(rig.session, respawn);
        EXPECT_EQ(rig.session.Movement().Pose().x, 150000)
            << "Respawn rejects coordinates outside Perlin's simulation envelope";
        EXPECT_FALSE(rig.session.Movement().TakeServerMotion(motion));
    }

    TEST(MovementProtocol, DimensionChange) {
        Rig rig;
        proto::ChangeDimensionPacket dimension;
        dimension.dimension = 1;
        dimension.position = {-150000, 20000, 150000};
        Inject(rig.session, dimension);
        session::ServerMotion motion;
        EXPECT_EQ(rig.session.Movement().Pose().x, -150000)
            << "ChangeDimension preserves its position convention at distant coordinates";
        EXPECT_EQ(rig.session.Movement().Pose().y, 20000);
        EXPECT_EQ(rig.session.World().DimensionId(), 1);
        EXPECT_TRUE(rig.session.Movement().TakeServerMotion(motion));
        EXPECT_TRUE(motion.teleport);
        dimension.position.z = -movement::kPositionLimit;
        Inject(rig.session, dimension);
        EXPECT_EQ(rig.session.Movement().Pose().z, 150000)
            << "ChangeDimension cannot inject a position beyond Perlin's simulation envelope";
        EXPECT_FALSE(rig.session.Movement().TakeServerMotion(motion));
    }

    TEST(MovementProtocol, ForcedLocalMoves) {
        Rig rig;
        proto::MoveEntityPacket absolute;
        absolute.runtimeEntityId = 7;
        absolute.position = {96967.5f, 117.62001f, 35.5f};
        session::ServerMotion motion;
        Inject(rig.session, absolute);
        EXPECT_FALSE(rig.session.Movement().TakeServerMotion(motion))
            << "ordinary actor updates do not control the local player";
        absolute.flags = 5;
        Inject(rig.session, absolute);
        EXPECT_TRUE(rig.session.Movement().TakeServerMotion(motion))
            << "a server-forced local actor update places the player without changing velocity";
        EXPECT_TRUE(motion.poseChanged);
        EXPECT_TRUE(motion.onGround);
        EXPECT_FALSE(motion.hasVelocity);
        EXPECT_FALSE(motion.teleport);
        EXPECT_EQ(motion.pos[0], 96967.5f);
        EXPECT_EQ(motion.pos[1], absolute.position.y - kPlayerEyeHeight);
        proto::MoveEntityDeltaPacket partial;
        partial.runtimeEntityId = 7;
        partial.forceMoveLocalEntity = true;
        partial.z = 36.5f;
        Inject(rig.session, partial);
        EXPECT_TRUE(rig.session.Movement().TakeServerMotion(motion))
            << "a partial forced update keeps the omitted coordinates";
        EXPECT_EQ(motion.pos[0], 96967.5f);
        EXPECT_EQ(motion.pos[1], absolute.position.y - kPlayerEyeHeight);
        EXPECT_EQ(motion.pos[2], 36.5f);
        EXPECT_TRUE(rig.session.Actions().SendMove(rig.move))
            << "local actor placements do not acknowledge a MovePlayer teleport";
        EXPECT_FALSE(Has(rig.attempts.back(), proto::InputData::HandledTeleport));
    }

    TEST(MovementProtocol, PredictionCorrections) {
        Rig rig;
        proto::CorrectPlayerMovePredictionPacket correction;
        correction.predictionType = proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        correction.position = {150000, 20000, -150000};
        correction.delta = {0.125f, -0.25f, 0.5f};
        session::ServerMotion motion;
        Inject(rig.session, correction);
        EXPECT_EQ(rig.session.Movement().Pose().x, 0)
            << "tick zero is ineligible for player prediction correction";
        EXPECT_EQ(rig.session.Movement().CorrectionCount(), 0);
        EXPECT_FALSE(rig.session.Movement().TakeServerMotion(motion));
        correction.tick = 1;
        Inject(rig.session, correction);
        EXPECT_EQ(rig.session.Movement().Pose().x, 150000)
            << "nonzero distant player corrections retain the existing replay/fallback path";
        EXPECT_EQ(rig.session.Movement().CorrectionCount(), 1);
        EXPECT_TRUE(rig.session.Movement().TakeServerMotion(motion));
        EXPECT_TRUE(motion.correction);
        EXPECT_EQ(motion.pos[1], 20000 - kPlayerEyeHeight);
        EXPECT_EQ(motion.velocity[2], 0.5f);
        correction.position.x = movement::kPositionLimit;
        Inject(rig.session, correction);
        EXPECT_EQ(rig.session.Movement().CorrectionCount(), 1)
            << "player corrections respect Perlin's finite simulation envelope";
        EXPECT_FALSE(rig.session.Movement().TakeServerMotion(motion));
        correction.predictionType = proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
        correction.position.x = -150000;
        correction.tick = 0;
        Inject(rig.session, correction);
        session::VehicleCorrection vehicle;
        EXPECT_FALSE(rig.session.Movement().TakeVehicleCorrection(vehicle))
            << "tick zero is also ineligible for vehicle prediction correction";
        correction.tick = 2;
        Inject(rig.session, correction);
        EXPECT_TRUE(rig.session.Movement().TakeVehicleCorrection(vehicle))
            << "vehicle correction keeps its own position convention at distant coordinates";
        EXPECT_EQ(vehicle.pos[0], -150000);
        EXPECT_EQ(vehicle.pos[1], 20000);

        for (uint64_t tick = 1; tick <= 65; ++tick) {
            correction.tick = tick;
            Inject(rig.session, correction);
        }
        for (uint64_t tick = 2; tick <= 65; ++tick) {
            EXPECT_TRUE(rig.session.Movement().TakeVehicleCorrection(vehicle))
                << "overflow retains the newest 64 vehicle corrections in arrival order";
            EXPECT_EQ(vehicle.tick, tick);
        }
        EXPECT_FALSE(rig.session.Movement().TakeVehicleCorrection(vehicle))
            << "vehicle correction queue drains once";
    }

    TEST(MovementProtocol, StaleAndFutureCorrectionsCannotOverwriteThePose) {
        Rig rig;
        auto& state = rig.session.Movement();
        state.authTick = 300;
        state.rewindHistorySize = 1000;
        proto::CorrectPlayerMovePredictionPacket correction;
        correction.predictionType = proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        correction.position = {4, 64, 3};
        correction.tick = 299;
        Inject(rig.session, correction);
        ASSERT_EQ(state.Pose().x, 4);
        correction.position.x = 90;
        for (uint64_t tick : {299, 298, 301, 100}) {
            correction.tick = tick;
            Inject(rig.session, correction);
        }
        EXPECT_EQ(state.Pose().x, 4);
        EXPECT_EQ(state.CorrectionCount(), 1u);
        EXPECT_EQ(state.serverMotions.size(), 1u);
        state.vehicleCorrections.emplace_back();
        state.ResetProtocol();
        EXPECT_TRUE(state.serverMotions.empty());
        EXPECT_TRUE(state.vehicleCorrections.empty());
        EXPECT_EQ(state.lastPlayerCorrection, 0u);
    }

    TEST(MovementProtocol, LateCorrectionsAreIgnored) {
        Rig rig;
        proto::CorrectPlayerMovePredictionPacket correction;
        correction.predictionType = proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        // A server that keeps no history sent the feet of an earlier tick instead of the eyes.
        correction.position = {246.83f, 209.753f, 244.797f};
        correction.tick = 208;
        const auto taken = [&](int32_t window, uint64_t now) {
            MovementProtocolTestAccess::SetRewindWindow(rig.session, window);
            MovementProtocolTestAccess::SetAuthTick(rig.session, now);
            Inject(rig.session, correction);
            session::ServerMotion motion;
            return rig.session.Movement().TakeServerMotion(motion);
        };
        const float height = rig.session.Movement().Pose().y;
        EXPECT_FALSE(taken(0, 212));
        EXPECT_EQ(rig.session.Movement().Pose().y, height) << "an ignored correction does not move us";
        EXPECT_FALSE(taken(0, 209)) << "without a history only the newest tick can be corrected";
        EXPECT_TRUE(taken(0, 208));
        rig.session.Movement().ResetProtocol();
        EXPECT_TRUE(taken(40, 247)) << "the oldest tick of the window";
        EXPECT_FALSE(taken(40, 248));
        rig.session.Movement().ResetProtocol();
        EXPECT_FALSE(taken(5000, 408)) << "the local history only retains 200 ticks";
        correction.predictionType = proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
        taken(0, 212);
        session::VehicleCorrection vehicle;
        EXPECT_FALSE(rig.session.Movement().TakeVehicleCorrection(vehicle));
    }

    TEST(MovementProtocol, MetadataOfProtocol2193) {
        Rig rig(2193);
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.entityId = 70;
        start.playerPosition = {0, 64, 0};
        Inject(rig.session, start);
        const std::vector<uint8_t> sleeping{7, 1, 92, 7, 0, 0x80, 0x40, 0, 0, 1};
        rig.session.InjectIncoming(proto::SetEntityDataPacket::kId, sleeping);
        EXPECT_TRUE(rig.session.Player().Sleeping())
            << "2193 literal sleeping metadata reaches the own-player movement state without shifting";
        EXPECT_EQ(rig.session.Player().ActorFlags()[1], (uint64_t{1} << 12));
        const std::vector<uint8_t> laying{7, 1, 92, 7, 0, 2, 0, 0, 1};
        rig.session.InjectIncoming(proto::SetEntityDataPacket::kId, laying);
        EXPECT_FALSE(rig.session.Player().Sleeping())
            << "2193 laying-down metadata retains bit zero and does not imply sleeping";
        EXPECT_EQ(rig.session.Player().ActorFlags()[1], 1);
        const std::vector<uint8_t> sneezing{7, 1, 92, 7, 0, 4, 0, 0, 1};
        rig.session.InjectIncoming(proto::SetEntityDataPacket::kId, sneezing);
        EXPECT_EQ(rig.session.Player().ActorFlags()[1], 2) << "2193 sneezing metadata retains bit one";
        const std::vector<uint8_t> escape{7, 1, 92, 7, 0, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x10, 0, 0, 1};
        rig.session.InjectIncoming(proto::SetEntityDataPacket::kId, escape);
        EXPECT_TRUE(rig.session.Player().PushTowardsClosestSpace())
            << "2193 closest-space escape metadata reaches the movement consumer";
        rig.session.Entities().AddEntity(8, 80, "minecraft:pig", {0, 64, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        auto remoteFlags = sleeping;
        remoteFlags[0] = 8;
        rig.session.InjectIncoming(proto::SetEntityDataPacket::kId, remoteFlags);
        entity::Entity remote;
        EXPECT_TRUE(rig.session.Entities().Find(8, remote))
            << "2193 extended metadata reaches remote actors without shifting";
        EXPECT_EQ(remote.flagsExtended, (uint64_t{1} << 12));
        rig.MovementAttributes();
        EXPECT_TRUE(MovementProtocolTestAccess::SendPrediction(rig.session))
            << "the live session emits prediction sync for a 2193 connection";
        EXPECT_EQ(rig.predictionSyncs, 1);
        const auto& bytes = rig.predictionSyncBody;
        ASSERT_GE(bytes.size(), 3)
            << "prediction sync sends unique ID70 as literal ZigZag bytes, not runtime ID7 or zero";
        EXPECT_EQ(bytes[bytes.size() - 3], 0x8c);
        EXPECT_EQ(bytes[bytes.size() - 2], 1);
        EXPECT_EQ(bytes.back(), 0);
        proto::ClientMovementPredictionSyncPacket sync;
        net::ReadStream stream(bytes.data(), bytes.size());
        EXPECT_TRUE(proto::Read(stream, sync))
            << "2193 prediction sync preserves the selected actor identity and corrected flag word";
        EXPECT_EQ(stream.remaining(), 0);
        EXPECT_EQ(sync.entityUniqueId, 70);
        EXPECT_EQ(sync.dataFlags[1], (uint64_t{1} << 45));
    }
}
