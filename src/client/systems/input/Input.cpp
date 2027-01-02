#include "client/systems/input/Input.hpp"

namespace perlin {
    void Input::QueueKey(InputEvent::Type type, int key) {
        InputEvent event{type, key, 0, 0, false, IsKeyDown(Key::Shift), IsKeyDown(Key::Control)};
#ifdef __APPLE__
        // Command may already be released by the time the UI polls this event.
        event.command = IsKeyDown(Key::LeftWin) || IsKeyDown(Key::RightWin);
#endif
        events.enqueue(event);
    }

    void Input::OnKeyDown(int key) {
        keys[key & kKeyMask] = true;
        QueueKey(InputEvent::KeyDown, key);
        // Second, so capturing a binding takes the more specific key.
        if (key == Key::RightShift)
            OnKeyDown(Key::Shift);
    }

    void Input::OnKeyUp(int key) {
        keys[key & kKeyMask] = false;
        QueueKey(InputEvent::KeyUp, key);
        if (key == Key::RightShift)
            OnKeyUp(Key::Shift);
    }

    void Input::OnKeyRepeat(int key) {
        QueueKey(InputEvent::KeyRepeat, key);
    }

    void Input::OnChar(int codepoint) {
        events.enqueue({InputEvent::Char, codepoint, 0, 0});
    }

    void Input::OnMouseMove(float x, float y) {
        mouseX = x;
        mouseY = y;
        events.enqueue({InputEvent::MouseMove, 0, MouseX(), MouseY()});
    }

    void Input::OnMouseDown(int button, bool physical) {
        if (button < 0 || button >= kMouseButtonCount)
            return;
        // A press is a released-to-held transition. A duplicate backend down
        // notification must not restart item use or placement on another frame.
        if (buttons[button].exchange(true, std::memory_order_relaxed))
            return;
        events.enqueue({InputEvent::MouseDown, button, MouseX(), MouseY(), physical, QuickMoveHeld(),
                        IsKeyDown(Key::Control)});
    }

    void Input::OnMouseUp(int button, bool physical) {
        if (button < 0 || button >= kMouseButtonCount)
            return;
        if (!buttons[button].exchange(false, std::memory_order_relaxed))
            return;
        events.enqueue({InputEvent::MouseUp, button, MouseX(), MouseY(), physical, QuickMoveHeld(),
                        IsKeyDown(Key::Control)});
    }

    void Input::OnPadDown(int code) {
        if (code < 0 || code >= Pad::kCount)
            return;
        pad[code] = true;
        events.enqueue({InputEvent::PadDown, code, 0, 0});
    }

    void Input::OnPadUp(int code) {
        if (code < 0 || code >= Pad::kCount)
            return;
        pad[code] = false;
        events.enqueue({InputEvent::PadUp, code, 0, 0});
    }

    void Input::ReleaseAll() {
        consumedPrimary = false;
        menuTap = false;
        SetPadMove(0, 0);
        SetPadLook(0, 0);
        SetTouchMove(0, 0);
        for (auto& p : pad)
            p = false;
        for (auto& k : keys)
            k = false;
        for (auto& b : buttons)
            b = false;
        padQuickMove = false;
        padTabs = 0;
    }

    bool Input::IsKeyDown(int key) const {
        return keys[key & kKeyMask] && !keyConsumed[key & kKeyMask].load(std::memory_order_relaxed);
    }
    bool Input::IsMouseDown(int button) const {
        return buttons[button & kMouseButtonMask] &&
               !mouseConsumed[button & kMouseButtonMask].load(std::memory_order_relaxed) &&
               (button != Mouse::Left || !consumedPrimary);
    }
}
