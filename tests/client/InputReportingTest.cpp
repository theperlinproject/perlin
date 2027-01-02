#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "MovementProtocolFixtures.hpp"
#include "client/systems/config/LookSpeed.hpp"
#include "client/systems/input/InputManager.hpp"
#include "client/systems/input/Zoom.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "network/Stream.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <limits>

namespace perlin::test {
    namespace {
        // Turns the camera and says by how many steps, which may be a fraction.
        LookDelta StepsOf(LocalPlayer& player, Camera& camera, LookDelta turn, float step) {
            const float yaw = camera.yaw, pitch = camera.pitch;
            player.Look(camera, turn, step);
            return {(camera.yaw - yaw) / step, (camera.pitch - pitch) / step};
        }

        void ExpectWhole(LookDelta steps) {
            EXPECT_NEAR(steps.yaw, std::round(steps.yaw), 2e-3f);
            EXPECT_NEAR(steps.pitch, std::round(steps.pitch), 2e-3f);
        }
    }

    TEST(InputReporting, RenderMotionSamplesLocalPositionAndVelocityTogether) {
        physics::State start, end;
        start.x = 16777216.0;
        end.x = start.x + 0.5;
        start.vz = -0.25;
        end.vz = 0.75;
        const auto sample = RenderMotion::Sample(start, end, physics::kTickSeconds / 4);
        EXPECT_DOUBLE_EQ(sample.feet[0], start.x + 0.125);
        EXPECT_DOUBLE_EQ(sample.velocity[2], 0);
        EXPECT_DOUBLE_EQ(RenderMotion::Sample(start, end, -1).feet[0], start.x);
        EXPECT_DOUBLE_EQ(RenderMotion::Sample(start, end, 1).feet[0], end.x);
    }

    TEST(InputReporting, ZoomKeepsFractionalTurns) {
        LocalPlayer player;
        Camera camera;
        const float yaw = camera.yaw;
        for (int i = 0; i < 16; ++i) {
            const float before = camera.yaw;
            player.Look(camera, {0.009375f, 0}, 0.15f, true);
            EXPECT_GT(camera.yaw, before);
        }
        EXPECT_NEAR(camera.yaw - yaw, 0.15f, 0.0001f);
    }

    TEST(InputReporting, OrdinaryMouseInputKeepsWholeSteps) {
        constexpr float step = 0.15f;
        LocalPlayer player;
        Camera camera;
        for (int frame = 0; frame < 900; ++frame) {
            const float right = static_cast<float>(frame % 7 - 3);
            const float up = static_cast<float>(frame % 5 - 2);
            const auto steps = StepsOf(player, camera, {right * step, up * step}, step);
            ExpectWhole(steps);
            EXPECT_NEAR(steps.yaw, right, 2e-3f);
            EXPECT_NEAR(steps.pitch, up, 2e-3f);
        }
    }

    TEST(InputReporting, SmallTurnsSurviveLongSessionsAndCameraChanges) {
        LocalPlayer player;
        Camera camera;
        constexpr float step = 0.125f;
        for (int frame = 0; frame < 100000; ++frame)
            player.Look(camera, {1.0f, 0}, step);
        EXPECT_NEAR(std::remainder(camera.yaw - 99910.0, 360.0), 0, 1e-5);
        camera.yaw = 170;
        camera.pitch = -42;
        for (int frame = 0; frame < 16; ++frame) {
            const auto steps = StepsOf(player, camera, {step / 16, -step / 16}, step);
            EXPECT_FLOAT_EQ(steps.yaw, 0.0625f);
            EXPECT_FLOAT_EQ(steps.pitch, -0.0625f);
        }
        EXPECT_FLOAT_EQ(camera.yaw, 170 + step);
        EXPECT_FLOAT_EQ(camera.pitch, -42 - step);
    }

    TEST(InputReporting, JavaFractionalInputMovesImmediately) {
        LocalPlayer player;
        Camera camera;
        camera.yaw = 90;
        player.JavaLook(camera, 0.0375f, -0.0375f, 0.15f);
        EXPECT_NEAR(player.JavaYaw(), 0.0375, 1e-6);
        EXPECT_NEAR(player.JavaPitch(), 0.0375, 1e-6);
    }

    TEST(InputReporting, ThePitchStopsStraightUpAndDown) {
        constexpr float step = 0.15f;
        LocalPlayer player;
        Camera camera;
        for (const float direction : {1.0f, -1.0f}) {
            for (int frame = 0; frame < 40; ++frame)
                StepsOf(player, camera, {0, direction * 47 * step}, step);
            EXPECT_EQ(camera.pitch, direction * 90.0f);
            const glm::vec3 look = camera.Direction();
            EXPECT_NEAR(glm::degrees(std::atan2(look.z, look.x)), camera.yaw, 0.01f)
                << "the player still faces the same way";
        }
        EXPECT_NEAR(StepsOf(player, camera, {0, step}, step).pitch, 1, 2e-3f)
            << "the way back starts at once";
    }

    TEST(InputReporting, TheCameraTurnsAsFastAsInTheGame) {
        EXPECT_NEAR(look::MouseStep(0.5f, 1920), 0.13669f, 1e-4f);
        EXPECT_NEAR(look::MouseStep(0.5f, 3840), 0.06834f, 1e-4f) << "a wider window turns less";
        EXPECT_NEAR(look::JavaMouseStep(0.5f), 0.15f, 1e-5f);
        EXPECT_NEAR(look::StickSpeed(0.5f), 118.098f, 1e-2f);
        EXPECT_NEAR(look::StickSpeed(1.0f), 546.75f, 1e-2f);

        Options options;
        options.mouseSensitivity = 0.24f;
        EXPECT_NEAR(look::MouseStep(options.MouseSlider(2560), 2560), 0.24f, 1e-4f)
            << "settings from before keep their speed";
        options.SetMouseSlider(0.7f);
        EXPECT_FLOAT_EQ(options.MouseSlider(1280), 0.7f);
        EXPECT_FLOAT_EQ(options.MouseSlider(2560), 0.7f);
        EXPECT_FLOAT_EQ(options.mouseSensitivity, look::JavaMouseStep(0.7f));
        options.mouseSensitivity = 0.05f;
        EXPECT_NEAR(look::MouseStep(options.MouseSlider(1920), 1920), 0.05f, 1e-4f)
            << "a mod that sets the degrees gets them";
        EXPECT_NEAR(look::StickSpeed(options.PadSlider()), 170.0f, 0.01f);
        options.SetPadSlider(0.5f);
        EXPECT_NEAR(options.PadSlider(), 0.5f, 1e-4f);
    }

    TEST(InputReporting, SubpixelMouseDeltasSurviveCancellation) {
        Input input;
        input.OnMouseDelta(4096, -4096);
        input.OnMouseDelta(0.0001f, -0.0001f);
        input.OnMouseDelta(-4096, 4096);
        float dx = 0, dy = 0;
        input.TakeLook(dx, dy);
        EXPECT_FLOAT_EQ(dx, 0.0001f);
        EXPECT_FLOAT_EQ(dy, -0.0001f);
        input.TakeLook(dx, dy);
        EXPECT_EQ(dx, 0);
        EXPECT_EQ(dy, 0);
    }

    TEST(InputReporting, MouseCountsFollowTheWindowOnlyInBedrock) {
        Input input;
        Options options;
        options.SetMouseSlider(0.5f);
        InputManager manager(input, options);
        input.SetCaptured(true);
        const auto turn = [&](float width, bool java) {
            manager.SetLookRules(width, java);
            input.OnMouseDelta(10, 0);
            manager.Poll();
            return manager.Look().yaw;
        };
        EXPECT_NEAR(turn(1920, false), 1.3669f, 1e-3f);
        EXPECT_NEAR(turn(960, false), 2.7338f, 1e-3f);
        EXPECT_NEAR(turn(1920, true), 1.5f, 1e-4f);
        EXPECT_NEAR(turn(960, true), 1.5f, 1e-4f);
    }

    TEST(InputReporting, SticksLeaveTheirDeadZoneFromZero) {
        EXPECT_EQ(look::AxisPastDeadzone(0.23f, look::kMoveDeadzone), 0.0f);
        EXPECT_NEAR(look::AxisPastDeadzone(-1.0f, look::kMoveDeadzone), -1.0f, 1e-6f);
        EXPECT_EQ(look::StickPastDeadzone({0.28f, 0.27f}, look::kLookDeadzone).x, 0.0f);
        const auto slanted = look::StickPastDeadzone({0.6f, 0.3f}, look::kLookDeadzone);
        EXPECT_NEAR(slanted.x / slanted.y, 2.0f, 1e-4f) << "the direction of the push stays";
        EXPECT_NEAR(look::StickPastDeadzone({0, 1}, look::kLookDeadzone).y, 1.0f, 1e-6f);
    }

    TEST(InputReporting, FullscreenKeyWorksInMenus) {
        // Menus put the keyboard in text mode; the fullscreen key still toggles there.
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetTextMode(true);
        const int fullscreen = options.GetKey(Action::Fullscreen).code;
        input.OnKeyDown(fullscreen);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Fullscreen)) << "the fullscreen key toggles from menus";
        input.OnKeyUp(fullscreen);
        manager.BeginRebind(Action::Fullscreen);
        input.OnKeyDown(fullscreen);
        manager.Poll();
        EXPECT_FALSE(manager.Pressed(Action::Fullscreen)) << "rebinding a key does not toggle fullscreen";
        input.OnKeyUp(fullscreen);
        input.OnKeyDown(options.GetKey(Action::Forward).code);
        manager.Poll();
        EXPECT_FALSE(manager.Pressed(Action::Forward))
            << "other actions stay inactive while a menu has the keyboard";
    }

    TEST(InputReporting, DevicesShareTheMovementAxes) {
        const auto approxEqual = [](float a, float b) {
            return std::fabs(a - b) < 0.00001f;
        };
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnMouseDown(Mouse::Right);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Use)) << "the first button transition reports use pressed";
        input.OnMouseDown(Mouse::Right);
        manager.Poll();
        EXPECT_FALSE(manager.Pressed(Action::Use))
            << "a repeated mouse-down notification preserves held state without another press";
        EXPECT_TRUE(manager.IsDown(Action::Use));
        input.OnMouseUp(Mouse::Right);
        manager.Poll();
        input.OnMouseDown(Mouse::Right);
        manager.Poll();
        EXPECT_TRUE(manager.Pressed(Action::Use)) << "a real release and new press creates a new input edge";
        input.OnMouseUp(Mouse::Right);
        manager.Poll();
        EXPECT_EQ(manager.Device(), InputDevice::Mouse) << "default input remains mouse and keyboard";
        input.SetPadConnected(true);
        EXPECT_EQ(manager.Device(), InputDevice::Mouse) << "connecting an idle controller does not select it";
        input.NoteDevice(InputDevice::Gamepad);
        input.SetPadMove(0.2f, -0.35f);
        input.OnPadDown(Pad::LeftStickUp);
        EXPECT_TRUE(approxEqual(manager.Axis(Action::Forward, Action::Back), 0.35f))
            << "stick movement preserves magnitude instead of becoming virtual-button speed";
        EXPECT_TRUE(approxEqual(manager.Axis(Action::Right, Action::Left), 0.2f));
        EXPECT_TRUE(approxEqual(manager.AnalogMovement().forward, 0.35f))
            << "effective analog and raw movement use the same underlying stick sample";
        EXPECT_TRUE(approxEqual(manager.AxisBeforeServerLocks(Action::Forward, Action::Back), 0.35f));
        manager.SetServerLocks(512u);
        EXPECT_EQ(manager.Axis(Action::Forward, Action::Back), 0)
            << "a forward permission lock filters effective analog but preserves raw analog";
        EXPECT_EQ(manager.AnalogMovement().forward, 0);
        EXPECT_TRUE(approxEqual(manager.AxisBeforeServerLocks(Action::Forward, Action::Back), 0.35f));
        manager.SetServerLocks(4u);
        EXPECT_EQ(manager.AnalogMovement().forward, 0)
            << "the all-movement lock does not rewrite raw stick input";
        EXPECT_EQ(manager.AnalogMovement().strafe, 0);
        EXPECT_TRUE(approxEqual(manager.AxisBeforeServerLocks(Action::Right, Action::Left), 0.2f));
        manager.SetServerLocks(0);
        manager.SetModFreeze(true);
        EXPECT_EQ(manager.AnalogMovement().forward, 0) << "mod freeze applies to effective and raw movement";
        EXPECT_EQ(manager.AxisBeforeServerLocks(Action::Forward, Action::Back), 0);
        manager.SetModFreeze(false);
        manager.SetBlocked(true);
        EXPECT_EQ(manager.AnalogMovement().forward, 0) << "blocking gameplay prevents stick movement";
        EXPECT_EQ(manager.AxisBeforeServerLocks(Action::Forward, Action::Back), 0);
        manager.SetBlocked(false);
        input.SetTextMode(true);
        EXPECT_EQ(manager.AnalogMovement().forward, 0) << "text entry prevents stick movement";
        input.SetTextMode(false);
        input.OnKeyDown(options.GetKey(Action::Forward).code);
        input.OnMouseMove(50, 50);
        EXPECT_EQ(manager.Device(), InputDevice::Gamepad)
            << "synthetic key and cursor events do not misreport the physical controller";
        input.NoteDevice(InputDevice::Mouse);
        EXPECT_EQ(manager.Axis(Action::Forward, Action::Back), 1)
            << "actual keyboard activity selects digital movement";
        EXPECT_EQ(manager.AnalogMovement().forward, 0);
        input.NoteDevice(InputDevice::Touch);
        input.SetTouchMove(-0.25f, -0.5f);
        input.SetTouchInteract(true);
        EXPECT_TRUE(approxEqual(manager.Axis(Action::Right, Action::Left), -0.25f))
            << "touch stick magnitude reaches movement without synthetic-key quantization";
        EXPECT_TRUE(approxEqual(manager.Axis(Action::Forward, Action::Back), 0.5f));
        EXPECT_EQ(manager.Interaction(), InputInteraction::Touch) << "touch aiming reports touch interaction";
        input.SetTouchInteract(false);
        EXPECT_EQ(manager.Interaction(), InputInteraction::Crosshair)
            << "touch crosshair controls retain their selected interaction model";
        manager.SetPluginGrab(false, true);
        EXPECT_EQ(manager.AnalogMovement().forward, 0)
            << "touch analog movement respects a plugin keyboard grab";
        EXPECT_EQ(manager.AxisBeforeServerLocks(Action::Forward, Action::Back), 0);
        manager.SetPluginGrab(false, false);
        input.ReleaseAll();
        EXPECT_EQ(manager.AnalogMovement().forward, 0) << "focus release clears all analog movement";
        EXPECT_EQ(manager.AnalogMovement().strafe, 0);
        input.NoteDevice(InputDevice::Gamepad);
        input.SetPadMove(1, -1);
        const auto diagonal = manager.AnalogMovement();
        EXPECT_TRUE(approxEqual(std::hypot(diagonal.strafe, diagonal.forward), 1))
            << "diagonal stick input is bounded by the unit circle";
        options.SetPadKey(Action::Forward, Binding::PadButton(Pad::LeftStickRight));
        options.SetPadKey(Action::Right, Binding{});
        input.SetPadMove(0.4f, 0);
        EXPECT_TRUE(approxEqual(manager.Axis(Action::Forward, Action::Back), 0.4f))
            << "analog movement follows the configured direction binding";
        EXPECT_EQ(manager.Axis(Action::Right, Action::Left), 0);
    }

    TEST(InputReporting, AlternateAnalogBindingsPreserveTheStrongestInput) {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.NoteDevice(InputDevice::Gamepad);
        auto& alternates = options.alternateKeys[static_cast<size_t>(Action::Forward)];
        alternates = {Binding::PadButton(Pad::RightStickUp), Binding::PadButton(Pad::A),
                      Binding::KeyboardKey(Pad::RightStickDown)};

        input.SetPadMove(0.0f, -0.25f);
        input.SetPadLook(0.0f, -0.75f);
        EXPECT_FLOAT_EQ(manager.AnalogMovement().forward, 0.75f);
        input.SetPadMove(0.0f, -0.9f);
        EXPECT_FLOAT_EQ(manager.AnalogMovement().forward, 0.9f);

        options.SetPadKey(Action::Forward, Binding{});
        EXPECT_FLOAT_EQ(manager.AnalogMovement().forward, 0.75f);
        input.SetPadLook(0.0f, 0.8f);
        EXPECT_FLOAT_EQ(manager.AnalogMovement().forward, 0.0f);
    }

    TEST(InputReporting, AnalogInputReachesPhysics) {
        const auto approxEqual = [](float a, float b) {
            return std::fabs(a - b) < 0.00001f;
        };
        struct Air final : physics::World {
            physics::BlockShape Query(int, int, int) const override {
                return {};
            }
        } world;
        const auto simulate = [&](float stick, uint32_t locks) {
            Input input;
            Options options;
            InputManager manager(input, options);
            input.NoteDevice(InputDevice::Gamepad);
            input.SetPadMove(0, -stick);
            manager.SetServerLocks(locks);
            bedrock::GameSession session;
            session.BeginReplayMode("input", 7, kBedrockProtocol);
            MovementProtocolTestAccess::Initialize(session);
            session.Movement().SetPose(0, 64, 0, 0, 0);
            // The supplied physics world is ready, but the session also waits for its column.
            // Replay initialization alone leaves that guard closed and would skip every step.
            MovementProtocolTestAccess::SettleColumn(session, 0, 0);
            EXPECT_TRUE(session.ColumnSettled(0, 0)) << "the simulation fixture has a settled player column";
            proto::PlayerAuthInputPacket sent;
            bool captured = false;
            session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id != proto::PlayerAuthInputPacket::kId)
                    return;
                net::ReadStream stream(bytes.data(), bytes.size());
                captured = proto::Read(stream, sent) && stream.remaining() == 0;
            });
            LocalPlayer player;
            player.ReplayPlace(0, 64, 0);
            Camera camera;
            MovementProtocolTestAccess::Tick(player, session, manager, camera, world);
            session.Observers().SetSentTap({});
            EXPECT_TRUE(captured) << "a simulation tick emits a decodable auth-input packet";
            EXPECT_EQ(sent.inputMode, proto::PlayerAuthInputPacketInputMode::GamePad)
                << "the packet reports the active physical gamepad";
            EXPECT_EQ(sent.interactionModel, proto::PlayerAuthInputPacketInteractionModel::Crosshair)
                << "gamepad aiming reports crosshair interaction";
            EXPECT_TRUE(approxEqual(sent.rawMoveVector.z, stick))
                << "the packet preserves raw stick magnitude";
            EXPECT_TRUE(approxEqual(sent.analogueMoveVector.z, locks ? 0.0f : stick))
                << "packet effective movement and analog fields agree with permission filtering";
            EXPECT_TRUE(approxEqual(sent.moveVector.z, locks ? 0.0f : stick));
            const auto& state = player.State();
            EXPECT_TRUE(approxEqual(sent.delta.x, static_cast<float>(state.vx)))
                << "the packet velocity is the resulting local simulation velocity";
            EXPECT_TRUE(approxEqual(sent.delta.z, static_cast<float>(state.vz)));
            return std::hypot(state.vx, state.vz);
        };
        const double full = simulate(1, 0);
        const double quarter = simulate(0.25f, 0);
        const double locked = simulate(0.25f, 512u);
        EXPECT_GT(full, 0) << "quarter stick input produces quarter movement acceleration";
        EXPECT_GT(quarter, 0);
        EXPECT_NEAR(quarter / full, 0.25, 0.0001);
        EXPECT_EQ(locked, 0) << "permission-locked analog input does not move local physics";
    }
}
