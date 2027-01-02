#include "client/systems/input/TouchControls.hpp"
#include "client/systems/input/Input.hpp"
#include "client/platform/sdl/TouchTimes.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <random>
#include <thread>
#include <tuple>
using namespace perlin;

TEST(TouchInput, PadCorners) {
    TouchControls controls;
    Input input;
    controls.SetViewport(1000, 1000);
    controls.SetState(TouchState{});
    input.SetCaptured(true);
    controls.Update(input);

    // Only the upper corners combine strafing with forward movement.
    auto checkCorner = [&](float x, float y, bool left, bool forward) {
        controls.FingerDown(input, 1, x, y);
        controls.Update(input);
        EXPECT_EQ(input.IsKeyDown('A'), left) << "wrong strafe direction at D-pad corner";
        EXPECT_EQ(input.IsKeyDown('D'), !left);
        EXPECT_EQ(input.IsKeyDown('W'), forward) << "wrong longitudinal movement at D-pad corner";
        EXPECT_FALSE(input.IsKeyDown('S'));
        controls.FingerUp(input, 1, x, y);
        controls.Update(input);
    };
    checkCorner(100, 665, true, true);
    checkCorner(330, 665, false, true);
    checkCorner(100, 860, true, false);
    checkCorner(330, 860, false, false);
}

TEST(TouchInput, EditorTools) {
    TouchControls controls;
    Input input;
    TouchState state;
    state.interaction = 1;
    state.dpad = false;
    state.editing = true;
    controls.SetViewport(1000, 1000);
    controls.SetState(state);
    controls.Update(input);
    auto tap = [&](float x, float y) {
        controls.FingerDown(input, 1, x, y);
        controls.FingerUp(input, 1, x, y);
    };
    tap(860, 830); // Jump
    tap(236, 500); // Enlarge
    tap(388, 500); // Hide
    tap(804, 500); // Done
    std::map<std::string, TouchPlace> edited;
    EXPECT_TRUE(controls.TakeEditResult(edited)) << "missing edited jump button";
    EXPECT_TRUE(edited.contains("jump"));
    EXPECT_TRUE(edited.at("jump").hidden) << "editor lost visibility or scale";
    EXPECT_EQ(edited.at("jump").scale, 1.12f);

    state.layout = edited;
    state.editing = false;
    controls.SetState(state);
    state.editing = true;
    controls.SetState(state);
    controls.Update(input);
    tap(596, 500); // Reset
    tap(804, 500);
    EXPECT_TRUE(controls.TakeEditResult(edited)) << "reset kept saved positions";
    EXPECT_TRUE(edited.empty());
}

TEST(TouchInput, RightShift) {
    Input input;
    input.OnKeyDown(Key::RightShift);
    EXPECT_TRUE(input.IsKeyDown(Key::RightShift));
    EXPECT_TRUE(input.IsKeyDown(Key::Shift));
    InputEvent event;
    EXPECT_TRUE(input.events.try_dequeue(event)) << "right shift does not come before the shared shift";
    EXPECT_EQ(event.key, Key::RightShift);
    EXPECT_TRUE(input.events.try_dequeue(event)) << "right shift hides the shared shift";
    EXPECT_EQ(event.key, Key::Shift);
    input.OnKeyUp(Key::RightShift);
    EXPECT_FALSE(input.IsKeyDown(Key::RightShift)) << "right shift stays held";
    EXPECT_FALSE(input.IsKeyDown(Key::Shift));

    input.OnKeyDown(Key::Shift);
    EXPECT_FALSE(input.IsKeyDown(Key::RightShift)) << "left shift counts as the right one";
}

TEST(TouchInput, TouchAtlas) {
    touchlayout::TouchAtlas atlas;
    touchlayout::TouchAtlas::Region regions[9];
    std::vector<uint8_t> pixels(64 * 64 * 4);
    for (int i = 0; i < 9; ++i) {
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                auto* pixel = pixels.data() + (y * 64 + x) * 4;
                pixel[0] = i;
                pixel[1] = x;
                pixel[2] = y;
                pixel[3] = 127;
            }
        EXPECT_TRUE(atlas.Add(64, 64, pixels.data(), regions[i])) << "touch atlas rejected a fitting icon";
    }
    touchlayout::TouchAtlas::Region extra;
    EXPECT_FALSE(atlas.Add(65, 1, pixels.data(), extra)) << "oversized icon should stay standalone";
    EXPECT_FALSE(atlas.Add(64, 64, pixels.data(), extra)) << "full atlas should reject another icon";
    for (int i = 0; i < 9; ++i) {
        const auto [left, top] = regions[i];
        for (int y = -1; y <= 64; ++y)
            for (int x = -1; x <= 64; ++x) {
                const auto* pixel = atlas.Data() + ((top + y) * atlas.side + left + x) * 4;
                EXPECT_EQ(pixel[0], i) << "touch icon or clamped border corrupted";
                EXPECT_EQ(pixel[1], std::clamp(x, 0, 63));
                EXPECT_EQ(pixel[2], std::clamp(y, 0, 63));
                EXPECT_EQ(pixel[3], 127);
            }
    }
}

class TouchInputTest : public testing::Test {
protected:
    // Everything the fingers did so far, as a later frame sees it.
    static void TakeLook(Input& in, float& dx, float& dy) {
        in.TakeLook(dx, dy, std::chrono::steady_clock::now() + std::chrono::milliseconds(50));
    }
    void PlayWithCrosshair() {
        state.interaction = 1;
        state.dpad = false;
        touch.SetViewport(1000, 1000);
        touch.SetState(state);
        input.SetCaptured(true);
        touch.Update(input);
    }

    TouchControls touch;
    Input input;
    TouchState state;
};

namespace {
    // A finger that moves one pixel per millisecond, seen by a screen that shows even frames.
    struct Swipe {
        double touchMs = 8, lateMs = 3, unevenMs = 0;
        int batch = 1;
        double frameMs = 1000.0 / 60, frameUnevenMs = 0;

        struct Result {
            double judder = 0, turned = 0, moved = 0;
        };
        Result Run() const {
            using Clock = TouchLook::Clock;
            const auto at = [](double ms) {
                return Clock::time_point(std::chrono::seconds(100)) +
                       std::chrono::duration_cast<Clock::duration>(
                           std::chrono::duration<double, std::milli>(ms));
            };
            constexpr double endMs = 3000, settledMs = 1000;
            TouchLook look;
            std::minstd_rand random(5);
            const auto uneven = [&](double most) {
                return most * std::uniform_real_distribution<double>(0, 1)(random);
            };
            Result out;
            double sampled = 0, arrives = 0, last = 0, squares = 0;
            int waiting = 0, frames = 0;
            for (double frame = frameMs; frame < endMs + 200; frame += frameMs) {
                const double now = frame + uneven(frameUnevenMs);
                while (sampled < endMs) {
                    if (waiting == 0) {
                        waiting = batch;
                        arrives = std::max(arrives, sampled + batch * touchMs + lateMs + uneven(unevenMs));
                    }
                    if (arrives > now)
                        break;
                    sampled += touchMs;
                    --waiting;
                    look.add({static_cast<float>(sampled - last), 0}, at(sampled), at(arrives));
                    out.moved += sampled - last;
                    last = sampled;
                }
                const double step = look.take(at(now)).x;
                out.turned += step;
                if (frame > settledMs && frame < endMs - 100) {
                    squares += (step - frameMs) * (step - frameMs);
                    ++frames;
                }
            }
            out.judder = std::sqrt(squares / frames) / frameMs;
            return out;
        }
    };
}

TEST(TouchLook, TurnsEvenlyWhateverComesUnevenly) {
    const std::tuple<const char*, Swipe, double> swipes[] = {
        {"an even screen", {}, 0.02},
        {"late reports", {.unevenMs = 6}, 0.12},
        {"several reports at once", {.touchMs = 1000.0 / 240, .unevenMs = 2, .batch = 4}, 0.06},
        {"uneven frames", {.frameUnevenMs = 4}, 0.06},
        {"120 Hz", {.unevenMs = 2, .frameMs = 1000.0 / 120, .frameUnevenMs = 2}, 0.12},
        {"a slow touch screen", {.touchMs = 1000.0 / 60, .unevenMs = 3}, 0.12},
    };
    for (const auto& [name, swipe, most] : swipes) {
        const auto result = swipe.Run();
        EXPECT_LT(result.judder, most) << name;
        EXPECT_NEAR(result.turned, result.moved, 0.5) << name << ": the camera lost motion";
    }
}

TEST(TouchTimes, MovementsLeadToTheReportedPlace) {
    using namespace std::chrono_literals;
    platform::TouchTimes times;
    times.Start(1, 0.1f, 0.5f);
    times.Moved(1, 0.2f, 0.5f, 10ms);
    times.Moved(1, 0.4f, 0.5f, 14ms);
    times.Moved(1, 0.5f, 0.6f, 18ms); // of a later event
    const auto samples = times.Take(1, 0.4f, 0.5f);
    ASSERT_EQ(samples.size(), 2u);
    EXPECT_NEAR(samples[0].dx, 0.1f, 1e-6f);
    EXPECT_NEAR(samples[1].dx, 0.2f, 1e-6f);
    EXPECT_EQ(samples[1].time.time_since_epoch(), 14ms);
    EXPECT_EQ(times.Take(1, 0.5f, 0.6f).size(), 1u);
    times.Moved(1, 0.7f, 0.7f, 22ms);
    EXPECT_TRUE(times.Take(1, 0.9f, 0.9f).empty()) << "SDL's own report counts then";
    times.Moved(1, 0.95f, 0.9f, 26ms);
    times.End(1);
    times.Start(1, 0.3f, 0.3f);
    EXPECT_TRUE(times.Take(1, 0.95f, 0.9f).empty()) << "a new touch does not go on with the old one";
}

TEST_F(TouchInputTest, OneFingerTurnsTheCamera) {
    PlayWithCrosshair();
    float dx = 0, dy = 0;
    touch.FingerDown(input, 1, 860, 830); // Jump
    touch.FingerDown(input, 2, 700, 300);
    touch.FingerMove(input, 2, 720, 300, 20, 0);
    touch.FingerMove(input, 1, 870, 830, 10, 0);
    TakeLook(input, dx, dy);
    EXPECT_EQ(dx, 11) << "the finger on the button turned the camera too";
    touch.FingerDown(input, 3, 600, 200);
    touch.FingerMove(input, 3, 640, 200, 40, 0);
    TakeLook(input, dx, dy);
    EXPECT_EQ(dx, 0) << "a second finger turned the camera too";
    touch.FingerUp(input, 2, 720, 300);
    touch.FingerUp(input, 3, 640, 200);
    touch.FingerMove(input, 1, 890, 830, 20, 0);
    TakeLook(input, dx, dy);
    EXPECT_EQ(dx, 11) << "jumping and looking with one finger stopped working";
}

TEST_F(TouchInputTest, SlidingPressesTheNextButton) {
    PlayWithCrosshair();
    touch.FingerDown(input, 1, 860, 830); // Jump
    touch.FingerMove(input, 1, 860, 700, 0, -130);
    EXPECT_TRUE(input.IsKeyDown(Key::Space)) << "the gap between buttons released jump";
    touch.FingerMove(input, 1, 860, 590, 0, -110); // Use
    EXPECT_FALSE(input.IsKeyDown(Key::Space));
    EXPECT_TRUE(input.IsMouseDown(Mouse::Right));
    touch.FingerMove(input, 1, 860, 830, 0, 240);
    EXPECT_TRUE(input.IsKeyDown(Key::Space));
    EXPECT_FALSE(input.IsMouseDown(Mouse::Right));
    touch.FingerUp(input, 1, 860, 830);
    EXPECT_FALSE(input.IsKeyDown(Key::Space));

    touch.FingerDown(input, 2, 700, 300);
    touch.FingerMove(input, 2, 860, 830, 160, 530);
    EXPECT_FALSE(input.IsKeyDown(Key::Space)) << "looking around pressed a button";
    touch.FingerUp(input, 2, 860, 830);
}

TEST_F(TouchInputTest, AttackStaysDownWhileTheFingerSlides) {
    PlayWithCrosshair();
    touch.FingerDown(input, 1, 640, 640); // Attack
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left));
    touch.FingerMove(input, 1, 860, 590, 220, -50); // Use
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left)) << "sliding to the next button released attack";
    EXPECT_TRUE(input.IsMouseDown(Mouse::Right));
    touch.FingerMove(input, 1, 860, 830, 0, 240); // Jump
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left));
    EXPECT_FALSE(input.IsMouseDown(Mouse::Right)) << "the finger left the second button";
    EXPECT_TRUE(input.IsKeyDown(Key::Space));
    touch.FingerMove(input, 1, 640, 640, -220, -190);
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left));
    EXPECT_FALSE(input.IsKeyDown(Key::Space));
    touch.FingerMove(input, 1, 860, 830, 220, 190);
    touch.FingerUp(input, 1, 860, 830);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left));
    EXPECT_FALSE(input.IsKeyDown(Key::Space));
}

TEST_F(TouchInputTest, SlidingFromSneakUsesThePad) {
    touch.SetViewport(1000, 1000);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 1, 216, 784);
    EXPECT_TRUE(input.IsKeyDown(Key::Shift));
    EXPECT_FALSE(input.IsKeyDown('W'));
    touch.FingerMove(input, 1, 216, 663, 0, -121);
    EXPECT_TRUE(input.IsKeyDown('W'));
    touch.FingerUp(input, 1, 216, 663);
    EXPECT_FALSE(input.IsKeyDown('W'));
}

TEST_F(TouchInputTest, AnotherDeviceKeepsAFinishedTap) {
    touch.SetViewport(1000, 1000);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 1, 500, 300);
    touch.FingerUp(input, 1, 500, 300);
    touch.FingerDown(input, 2, 222, 663);
    EXPECT_TRUE(touch.Touched());
    EXPECT_TRUE(input.IsKeyDown('W'));
    touch.HandOver(input);
    EXPECT_FALSE(touch.Touched());
    EXPECT_FALSE(input.IsKeyDown('W'));
    EXPECT_EQ(input.TakeTouchTaps(), 1) << "the tap was lost before a frame saw it";
}

TEST_F(TouchInputTest, MenuTapsAndCameraDrags) {
    TouchControls controls;
    Input in;
    controls.SetViewport(1000, 1000);
    controls.SetState(state);
    controls.FingerDown(in, 1, 300, 300);
    controls.FingerUp(in, 1, 300, 300);
    controls.FingerDown(in, 2, 400, 300);
    EXPECT_FALSE(in.IsMouseDown(Mouse::Left)) << "previous tap carried into a new menu gesture";
    controls.FingerUp(in, 2, 400, 300);
    InputEvent event;
    int presses = 0;
    while (in.events.try_dequeue(event))
        if (event.type == InputEvent::MouseDown)
            ++presses;
    EXPECT_EQ(presses, 2) << "rapid menu taps merged";
    in.SetCaptured(true);
    controls.FingerDown(in, 3, 222, 663);
    controls.Update(in);
    EXPECT_FALSE(in.IsMouseDown(Mouse::Left)) << "first movement lost on gameplay entry";
    EXPECT_TRUE(in.IsKeyDown('W'));
    controls.FingerUp(in, 3, 222, 663);
    controls.FingerDown(in, 4, 500, 300);
    controls.FingerMove(in, 4, 515, 300, 15, 0);
    float dx = 0, dy = 0;
    TakeLook(in, dx, dy);
    EXPECT_NEAR(dx, 15 * 0.55f, 0.01f) << "the camera waited for more movement";
    EXPECT_EQ(dy, 0);
    controls.FingerMove(in, 4, 520, 300, 5, 0);
    TakeLook(in, dx, dy);
    EXPECT_NEAR(dx, 5 * 0.55f, 0.01f);
    EXPECT_EQ(dy, 0);
    controls.FingerUp(in, 4, 520, 300);
    controls.FingerDown(in, 5, 500, 300);
    controls.FingerUp(in, 5, 500, 300);
    controls.Cancel(in);
    EXPECT_EQ(in.TakeTouchTaps(), 0) << "cancel left an attack queued";
    in.SetCaptured(false);
    controls.FingerDown(in, 6, 300, 300);
    controls.FingerMove(in, 6, 300, 284, 0, -16);
    controls.Update(in);
    controls.FingerMove(in, 6, 300, 264, 0, -20);
    EXPECT_EQ(in.TakeWheel(), -1) << "scroll lost motion before the tap threshold";
    controls.FingerUp(in, 6, 300, 264);
}

TEST_F(TouchInputTest, PadPressesForward) {
    TouchControls pad;
    Input padInput;
    pad.SetViewport(1000, 1000);
    pad.SetState(state);
    padInput.SetCaptured(true);
    pad.Update(padInput);
    pad.FingerDown(padInput, 1, 222, 663);
    pad.Update(padInput);
    EXPECT_TRUE(padInput.IsKeyDown('W')) << "dpad up did not move forward";
    pad.FingerUp(padInput, 1, 222, 663);
    pad.Update(padInput);
    EXPECT_FALSE(padInput.IsKeyDown('W')) << "dpad release leaves forward held";
}

TEST_F(TouchInputTest, TapsHoldsAndDragsInTheWorld) {
    TouchControls t;
    Input in;
    TouchState ts;
    ts.interaction = 0;
    ts.holdDelay = 0.1f;
    t.SetViewport(1000, 1000);
    t.SetState(ts);
    in.SetCaptured(true);
    t.Update(in);
    t.FingerDown(in, 1, 500, 300);
    float ax = 0, ay = 0;
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    };
    EXPECT_TRUE(in.TouchAim(now(), ax, ay)) << "touch aim not at finger";
    EXPECT_EQ(ax, 0.5f);
    EXPECT_EQ(ay, 0.3f);
    t.FingerUp(in, 1, 500, 300);
    EXPECT_EQ(in.TakeTouchTaps(), 1) << "touch tap not reported";
    t.FingerDown(in, 2, 500, 300);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    t.Update(in);
    EXPECT_TRUE(in.TouchHold()) << "touch hold not reported";
    t.FingerUp(in, 2, 500, 300);
    EXPECT_FALSE(in.TouchHold()) << "touch hold leaks";
    EXPECT_EQ(in.TakeTouchTaps(), 0);
    t.FingerDown(in, 3, 500, 300);
    t.FingerMove(in, 3, 600, 300, 100, 0);
    EXPECT_TRUE(in.TouchAim(now(), ax, ay)) << "drag does not move touch aim";
    EXPECT_EQ(ax, 0.6f);
    t.FingerUp(in, 3, 600, 300);
    EXPECT_EQ(in.TakeTouchTaps(), 0) << "drag counted as tap";
    EXPECT_FALSE(in.TouchAim(now(), ax, ay)) << "touch aim outlives drag";
    ts.interaction = 1;
    t.SetState(ts);
    t.FingerDown(in, 4, 500, 300);
    t.FingerUp(in, 4, 500, 300);
    EXPECT_EQ(in.TakeTouchTaps(), 0) << "crosshair mode taps world";
}

// A finger on the world follows the rules of the game.
TEST_F(TouchInputTest, TheCameraTurnsFromTheFirstMovement) {
    state.holdDelay = 0.05f;
    touch.SetViewport(1000, 500);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    float dx = 0, dy = 0;
    touch.FingerDown(input, 1, 600, 200);
    touch.FingerMove(input, 1, 603, 200, 3, 0);
    TakeLook(input, dx, dy);
    EXPECT_GT(dx, 0) << "a small movement waited";
    touch.FingerUp(input, 1, 603, 200);
    EXPECT_EQ(input.TakeTouchTaps(), 1) << "a trembling finger is still a tap";

    // Sideways 12.5 pixels of 1000 end the tap, upright it takes 25.
    touch.FingerDown(input, 2, 600, 200);
    touch.FingerMove(input, 2, 600, 220, 0, 20);
    touch.FingerUp(input, 2, 600, 220);
    EXPECT_EQ(input.TakeTouchTaps(), 1);
    touch.FingerDown(input, 3, 600, 200);
    touch.FingerMove(input, 3, 614, 200, 14, 0);
    touch.FingerUp(input, 3, 614, 200);
    EXPECT_EQ(input.TakeTouchTaps(), 0) << "a turn is no tap";

    // There and back counts as well.
    touch.FingerDown(input, 4, 600, 200);
    touch.FingerMove(input, 4, 607, 200, 7, 0);
    touch.FingerMove(input, 4, 600, 200, -7, 0);
    touch.FingerUp(input, 4, 600, 200);
    EXPECT_EQ(input.TakeTouchTaps(), 0);

    touch.FingerDown(input, 5, 600, 200);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    touch.Update(input);
    ASSERT_TRUE(input.TouchHold());
    TakeLook(input, dx, dy);
    touch.FingerMove(input, 5, 700, 200, 100, 0);
    TakeLook(input, dx, dy);
    EXPECT_GT(dx, 0) << "the camera stands still while a block breaks";
    EXPECT_TRUE(input.TouchHold()) << "turning let go of the block";
    touch.FingerUp(input, 5, 700, 200);
    EXPECT_FALSE(input.TouchHold());
    EXPECT_EQ(input.TakeTouchTaps(), 0);
}

TEST_F(TouchInputTest, ButtonsFollowTheSafeArea) {
    TouchControls controls;
    Input in;
    TouchState settings;
    settings.interaction = 1;
    settings.dpad = false;
    controls.SetViewport(2000, 1000);
    controls.SetState(settings);
    in.SetCaptured(true);
    controls.Update(in);
    controls.SetSafeInsets(0, 0, 150, 100);
    controls.FingerDown(in, 1, 1710, 730);
    EXPECT_TRUE(in.IsKeyDown(Key::Space)) << "jump missed the inset hit box";
    controls.FingerUp(in, 1, 1710, 730);
    settings.leftHanded = true;
    controls.SetState(settings);
    controls.SetSafeInsets(150, 0, 0, 100);
    controls.FingerDown(in, 2, 290, 730);
    EXPECT_TRUE(in.IsKeyDown(Key::Space)) << "mirrored jump missed after landscape rotation";
    controls.FingerUp(in, 2, 290, 730);
    settings.layout["jump"] = {0.4f, 0.4f};
    controls.SetState(settings);
    controls.FingerDown(in, 3, 800, 400);
    EXPECT_TRUE(in.IsKeyDown(Key::Space)) << "insets moved a saved button";
}

TEST_F(TouchInputTest, TheHotbarIsWhereTheInterfaceIs) {
    TouchControls controls;
    Input in;
    TouchState settings;
    settings.hudScale = 4;
    settings.area = {100, 0, 1800, 900};
    settings.keepsToArea = true;
    controls.SetViewport(2000, 1000);
    controls.SetState(settings);
    in.SetCaptured(true);
    controls.Update(in);
    // The hotbar is 22 units high. Its middle slot stands above the 100 free pixels.
    controls.FingerDown(in, 1, 1000, 860);
    EXPECT_TRUE(in.IsKeyDown('5')) << "the hotbar did not move with the interface";
    controls.Cancel(in);
}

TEST_F(TouchInputTest, FloatingStickStartsUnderTheFinger) {
    state.interaction = 1;
    state.dpad = false;
    touch.SetViewport(1000, 1000);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 1, 400, 300);
    touch.FingerMove(input, 1, 400, 200, 0, -100);
    EXPECT_FALSE(input.IsKeyDown('W')) << "a fixed stick reacts only near its place";
    touch.Cancel(input);

    state.floatingStick = true;
    touch.SetState(state);
    touch.Update(input);
    touch.FingerDown(input, 2, 400, 300);
    EXPECT_FALSE(input.IsKeyDown('W')) << "the stick starts centered";
    touch.FingerMove(input, 2, 400, 200, 0, -100);
    EXPECT_TRUE(input.IsKeyDown('W'));
    touch.FingerMove(input, 2, 400, 400, 0, 200);
    EXPECT_TRUE(input.IsKeyDown('S')) << "it stays where the finger came down";
    touch.FingerUp(input, 2, 400, 400);
    EXPECT_FALSE(input.IsKeyDown('S'));
    touch.FingerDown(input, 3, 600, 300);
    touch.FingerMove(input, 3, 600, 200, 0, -100);
    EXPECT_FALSE(input.IsKeyDown('W')) << "the other half looks around";
    touch.Cancel(input);
}

TEST_F(TouchInputTest, EditingReleasesEveryButton) {
    state.interaction = 1;
    state.dpad = false;
    touch.SetViewport(1000, 1000);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 1, 860, 830);
    EXPECT_TRUE(input.IsKeyDown(Key::Space)) << "jump touch did not press";
    state.editing = true;
    touch.SetState(state);
    touch.Update(input);
    EXPECT_FALSE(input.IsKeyDown(Key::Space)) << "editor leaves jump held";
    touch.FingerUp(input, 1, 860, 830);
    state.editing = false;
    touch.SetState(state);
    touch.Update(input);
    touch.FingerDown(input, 2, 200, 800);
    touch.FingerMove(input, 2, 200, 660, 0, -140);
    EXPECT_TRUE(input.IsKeyDown('W')) << "stick did not move forward";
    state.editing = true;
    touch.SetState(state);
    touch.FingerDown(input, 3, 500, 400);
    EXPECT_FALSE(input.IsKeyDown('W')) << "editor event leaves stick held";
    touch.Update(input);
    state.editing = false;
    touch.SetState(state);
    touch.Update(input);
    input.SetCaptured(false);
    touch.Update(input);
    touch.FingerDown(input, 6, 300, 300);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left)) << "menu scroll presses before it knows";
    touch.FingerMove(input, 6, 300, 200, 0, -100);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left)) << "menu scroll grabbed a slider";
    EXPECT_NE(input.TakeWheel(), 0.0f) << "menu drag did not scroll";
    touch.FingerUp(input, 6, 300, 200);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left)) << "menu scroll left the mouse down";
    touch.FingerDown(input, 7, 300, 300);
    touch.FingerUp(input, 7, 300, 300);
    touch.Update(input);
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left)) << "quick menu tap released before a frame saw it";
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    touch.Update(input);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left)) << "quick menu tap never released";
    touch.FingerDown(input, 4, 300, 300);
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    touch.Update(input);
    EXPECT_TRUE(input.IsMouseDown(Mouse::Left)) << "menu pointer did not press";
    state.editing = true;
    touch.SetState(state);
    touch.Update(input);
    EXPECT_FALSE(input.IsMouseDown(Mouse::Left)) << "editor loses pointer release";
    state.editing = false;
    touch.SetState(state);
    touch.Update(input);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 5, 860, 830);
    EXPECT_TRUE(input.IsKeyDown(Key::Space)) << "jump broken after editor exit";
    touch.Cancel(input);
    EXPECT_FALSE(input.IsKeyDown(Key::Space)) << "cancel leaves jump held";
    touch.FingerDown(input, 10, 200, 660);
    EXPECT_TRUE(input.IsKeyDown(Key::Control)) << "full stick did not sprint";
    touch.Cancel(input);
    state.autoSprint = false;
    touch.SetState(state);
    touch.FingerDown(input, 12, 200, 660);
    EXPECT_TRUE(input.IsKeyDown('W'));
    EXPECT_FALSE(input.IsKeyDown(Key::Control)) << "full stick sprinted without the option";
    touch.Cancel(input);
    state.autoSprint = true;
    touch.SetState(state);
    touch.FingerDown(input, 11, 200, 730);
    EXPECT_TRUE(input.IsKeyDown('W')) << "cancel leaked sprint into a walk";
    EXPECT_FALSE(input.IsKeyDown(Key::Control));
    touch.Cancel(input);
    state.editing = true;
    touch.SetState(state);
    touch.Update(input);
    touch.FingerDown(input, 8, 860, 830);
    touch.FingerMove(input, 8, 800, 700, -60, -130);
    touch.FingerUp(input, 8, 800, 700);
    touch.FingerDown(input, 9, 840, 500);
    touch.SetState(state);
    std::map<std::string, TouchPlace> edited;
    EXPECT_TRUE(touch.TakeEditResult(edited)) << "Done result lost when state refreshes";
    EXPECT_FALSE(touch.Editing()) << "Done reopens the editor";
    EXPECT_TRUE(edited.contains("jump")) << "Done lost the dragged button position";
    EXPECT_EQ(edited["jump"].x, .8f);
    EXPECT_EQ(edited["jump"].y, .7f);
    state.editing = false;
    touch.SetState(state);
    touch.Update(input);
}

TEST_F(TouchInputTest, InventoryButtonFollowsTheHand) {
    PlayWithCrosshair();
    touch.FingerDown(input, 1, 900, 956);
    EXPECT_TRUE(input.IsKeyDown('E')) << "the button is not right of the hotbar";
    touch.Cancel(input);
    state.leftHanded = true;
    touch.SetState(state);
    touch.FingerDown(input, 2, 900, 956);
    EXPECT_FALSE(input.IsKeyDown('E'));
    touch.Cancel(input);
    touch.FingerDown(input, 3, 100, 956);
    EXPECT_TRUE(input.IsKeyDown('E')) << "the button is not left of the hotbar";
}

TEST_F(TouchInputTest, InventoryButtonMovesAndGrows) {
    PlayWithCrosshair();
    const auto edit = [&] {
        state.editing = true;
        touch.SetState(state);
        touch.Update(input);
    };
    const auto finish = [&] {
        touch.FingerDown(input, 9, 804, 500); // Done
        touch.FingerUp(input, 9, 804, 500);
        EXPECT_TRUE(touch.TakeEditResult(state.layout));
        state.editing = false;
        touch.SetState(state);
        touch.Update(input);
    };
    edit();
    touch.FingerDown(input, 1, 900, 956);
    touch.FingerUp(input, 1, 900, 956);
    touch.FingerDown(input, 2, 236, 500); // Enlarge
    touch.FingerUp(input, 2, 236, 500);
    finish();
    ASSERT_TRUE(state.layout.contains("inventory"));
    EXPECT_FLOAT_EQ(state.layout["inventory"].scale, 1.12f);
    EXPECT_LT(state.layout["inventory"].x, 0) << "growing took the button off the hotbar";
    touch.FingerDown(input, 3, 957, 950);
    EXPECT_TRUE(input.IsKeyDown('E')) << "a larger button has a larger touch area";
    touch.Cancel(input);

    edit();
    touch.FingerDown(input, 4, 900, 956);
    touch.FingerMove(input, 4, 500, 700, -400, -256);
    touch.FingerUp(input, 4, 500, 700);
    finish();
    touch.FingerDown(input, 5, 900, 956);
    EXPECT_FALSE(input.IsKeyDown('E'));
    touch.Cancel(input);
    touch.FingerDown(input, 6, 500, 700);
    EXPECT_TRUE(input.IsKeyDown('E')) << "the button did not stay where it was dragged";
    EXPECT_FLOAT_EQ(state.layout["inventory"].scale, 1.12f);
}

TEST(TouchInput, SlotButtonsOfAPack) {
    TouchControls touch;
    Input input;
    TouchState state;
    state.hudScale = 2;
    state.slotButtons = {{10, 60, 50, 50, 2}};
    touch.SetViewport(1000, 1000);
    touch.SetState(state);
    input.SetCaptured(true);
    touch.Update(input);
    touch.FingerDown(input, 1, 119, 219);
    EXPECT_TRUE(input.IsKeyDown('3')) << "the button covers 50 GUI units";
    touch.Cancel(input);
    EXPECT_FALSE(input.IsKeyDown('3'));
    touch.FingerDown(input, 2, 121, 219);
    EXPECT_FALSE(input.IsKeyDown('3'));
    touch.Cancel(input);
}
