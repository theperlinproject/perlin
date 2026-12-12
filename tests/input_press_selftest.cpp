#include "client/systems/config/Options.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/input/InputManager.hpp"

#include <cstdio>

using namespace perlin;

static int failures = 0;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                          \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

namespace {
    // The use-button decision a frame makes: a press starts a use, and a held button that was not
    // pressed this frame is a held repeat.
    struct Frame {
        bool press = false;
        bool repeat = false;
    };

    Frame Sample(const InputManager& manager) {
        const bool pressed = manager.Pressed(Action::Use);
        return {pressed, manager.IsDown(Action::Use) && !pressed};
    }
}

int main() {
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetTextMode(true);
        input.OnMouseMove(12, 34);
        input.OnKeyDown(Key::Shift);
        input.OnMouseDown(Mouse::Left);
        input.OnMouseMove(56, 78);
        input.OnKeyUp(Key::Shift);
        input.OnMouseUp(Mouse::Left);
        input.OnMouseDown(Mouse::Right);
        input.OnMouseUp(Mouse::Right);
        manager.Poll();
        auto events = manager.TakeGuiButtons();
        CHECK(events.size() == 5);
        if (events.size() == 5) {
            CHECK(events[0].type == InputEvent::MouseDown && events[0].shift && events[0].x == 12);
            CHECK(events[1].type == InputEvent::MouseMove && events[1].x == 56);
            CHECK(events[2].type == InputEvent::MouseUp && !events[2].shift);
            CHECK(events[3].key == Mouse::Right && events[4].type == InputEvent::MouseUp);
        }
        CHECK(manager.TakeGuiButtons().empty());
        input.RequestFocusPause();
        input.ReleaseAll();
        manager.Poll();
        CHECK(input.FocusPausePending() && input.TakeFocusPause() && !input.TakeFocusPause());
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        manager.Poll();
        input.OnMouseDown(Mouse::Right);
        const Frame clickedAfterPoll = Sample(manager);
        CHECK(!clickedAfterPoll.press && !clickedAfterPoll.repeat);
        manager.Poll();
        const Frame next = Sample(manager);
        CHECK(next.press && !next.repeat);
        manager.Poll();
        const Frame held = Sample(manager);
        CHECK(!held.press && held.repeat);
        input.OnMouseUp(Mouse::Right);
        CHECK(!manager.IsDown(Action::Use));
        manager.Poll();
        CHECK(!manager.IsDown(Action::Use) && !manager.Pressed(Action::Use));
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        int presses = 0, repeats = 0;
        for (int frame = 0; frame < 6; frame++) {
            manager.Poll();
            if (frame == 2)
                input.OnMouseDown(Mouse::Right);
            if (frame == 5)
                input.OnMouseUp(Mouse::Right);
            const Frame f = Sample(manager);
            presses += f.press;
            repeats += f.repeat;
        }
        CHECK(presses == 1);
        CHECK(repeats == 1);
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnMouseDown(Mouse::Right);
        input.OnMouseUp(Mouse::Right);
        manager.Poll();
        CHECK(manager.Pressed(Action::Use) && !manager.IsDown(Action::Use));
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnMouseDown(Mouse::Right);
        manager.Poll();
        CHECK(manager.IsDown(Action::Use));
        input.ReleaseAll();
        manager.Poll();
        CHECK(!manager.IsDown(Action::Use));
        input.OnMouseDown(Mouse::Right);
        CHECK(!manager.IsDown(Action::Use));
        manager.Poll();
        CHECK(manager.Pressed(Action::Use) && manager.IsDown(Action::Use));
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.OnMouseDown(Mouse::Left);
        CHECK(!manager.IsDown(Action::Attack));
        manager.Poll();
        CHECK(manager.Pressed(Action::Attack) && manager.IsDown(Action::Attack));
        input.OnKeyDown(options.GetKey(Action::Forward).code);
        CHECK(manager.IsDown(Action::Forward));
    }

    {
        Input input;
        Options options;
        InputManager manager(input, options);
        input.SetCaptured(true);
        int downs = 0, ups = 0;
        auto filter = [&](int button, bool down, float, float) {
            CHECK(button == Mouse::Left);
            if (down)
                ++downs;
            else
                ++ups;
            return true; // only the down edge is cancellable
        };
        for (int i = 0; i < 3; ++i) {
            input.OnMouseDown(Mouse::Left);
            input.OnMouseDown(Mouse::Left); // duplicate backend notification
            input.OnMouseUp(Mouse::Left);
        }
        manager.Poll(filter);
        CHECK(downs == 3 && ups == 3);
        CHECK(!manager.Pressed(Action::Attack) && !manager.IsDown(Action::Attack));
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        manager.Poll();
        CHECK(downs == 4 && !manager.IsDown(Action::Attack));
        input.OnMouseUp(Mouse::Left);
        manager.Poll(filter);
        input.OnMouseDown(Mouse::Left);
        manager.Poll([](int, bool, float, float) {
            return false;
        });
        CHECK(manager.Pressed(Action::Attack) && manager.IsDown(Action::Attack));
        input.OnMouseUp(Mouse::Left);
        manager.Poll(filter);
        const int before = downs;
        input.OnMouseDown(Mouse::Left, false);
        manager.Poll(filter);
        CHECK(downs == before && manager.Pressed(Action::Attack));
        input.OnMouseUp(Mouse::Left, false);
        manager.Poll();
        input.SetCaptured(false);
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        CHECK(downs == before); // ordinary menus are not intercepted
        input.OnMouseUp(Mouse::Left);
        manager.Poll();
        input.SetCaptured(true);
        manager.SetPluginGrab(true, false);
        input.OnMouseDown(Mouse::Left);
        manager.Poll(filter);
        CHECK(downs == before && !manager.Pressed(Action::Attack));
        CHECK(manager.TakePluginInput().size() == 1);
    }
    {
        Input input;
        Options options;
        InputManager manager(input, options);
        CHECK(!manager.InjectedDown(Action::Sprint));
        input.OnKeyDown(options.GetKey(Action::Sprint).code);
        CHECK(!manager.InjectedDown(Action::Sprint));
        manager.Hold(Action::Sprint, std::chrono::steady_clock::now() + std::chrono::seconds(1));
        CHECK(manager.InjectedDown(Action::Sprint));
        manager.SetModFreeze(true);
        CHECK(!manager.InjectedDown(Action::Sprint));
        manager.SetModFreeze(false);
        manager.SetBlocked(true);
        CHECK(!manager.InjectedDown(Action::Sprint));
        manager.SetBlocked(false);
        manager.Hold(Action::Sprint, {});
        CHECK(!manager.InjectedDown(Action::Sprint));
    }

    std::printf(failures ? "%d FAILED\n" : "input press self-tests passed\n", failures);
    return failures ? 1 : 0;
}
