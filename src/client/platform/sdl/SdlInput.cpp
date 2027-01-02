#include "client/platform/sdl/SdlAppPlatform.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/config/LookSpeed.hpp"
#include "client/systems/input/Input.hpp"
#include "util/Log.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#ifdef SDL_PLATFORM_ANDROID
#include "client/platform/sdl/TouchTimes.hpp"
#include <jni.h>
#endif

namespace {
    constexpr int64_t kTouchEditorMouseId = 9999;
    constexpr float kTriggerThreshold = 0.4f;

    int KeyFromScancode(SDL_Scancode sc) {
        namespace K = perlin::Key;
        if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
            return 'A' + (sc - SDL_SCANCODE_A);
        if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
            return '1' + (sc - SDL_SCANCODE_1);
        if (sc == SDL_SCANCODE_0)
            return '0';
        if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)
            return K::F1 + (sc - SDL_SCANCODE_F1);
        if (sc >= SDL_SCANCODE_F13 && sc <= SDL_SCANCODE_F24)
            return K::F12 + 1 + (sc - SDL_SCANCODE_F13);
        if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9)
            return K::Keypad0 + 1 + (sc - SDL_SCANCODE_KP_1);
        switch (sc) {
        case SDL_SCANCODE_KP_0:
            return K::Keypad0;
        case SDL_SCANCODE_KP_MULTIPLY:
            return K::KeypadMultiply;
        case SDL_SCANCODE_KP_PLUS:
            return K::KeypadAdd;
        case SDL_SCANCODE_KP_MINUS:
            return K::KeypadSubtract;
        case SDL_SCANCODE_KP_PERIOD:
            return K::KeypadDecimal;
        case SDL_SCANCODE_KP_DIVIDE:
            return K::KeypadDivide;
        case SDL_SCANCODE_KP_ENTER:
            return K::Enter;
        case SDL_SCANCODE_NUMLOCKCLEAR:
            return K::NumLock;
        case SDL_SCANCODE_SCROLLLOCK:
            return K::ScrollLock;
        case SDL_SCANCODE_PAUSE:
            return K::Pause;
        case SDL_SCANCODE_CAPSLOCK:
            return K::CapsLock;
        case SDL_SCANCODE_PRINTSCREEN:
            return K::PrintScreen;
        case SDL_SCANCODE_INSERT:
            return K::Insert;
        case SDL_SCANCODE_LGUI:
            return K::LeftWin;
        case SDL_SCANCODE_RGUI:
            return K::RightWin;
        case SDL_SCANCODE_APPLICATION:
            return K::Menu;
        case SDL_SCANCODE_SEMICOLON:
            return K::Semicolon;
        case SDL_SCANCODE_EQUALS:
            return K::Equal;
        case SDL_SCANCODE_COMMA:
            return K::Comma;
        case SDL_SCANCODE_MINUS:
            return K::Minus;
        case SDL_SCANCODE_PERIOD:
            return K::Period;
        case SDL_SCANCODE_GRAVE:
            return K::Grave;
        case SDL_SCANCODE_LEFTBRACKET:
            return K::LeftBracket;
        case SDL_SCANCODE_BACKSLASH:
            return K::Backslash;
        case SDL_SCANCODE_RIGHTBRACKET:
            return K::RightBracket;
        case SDL_SCANCODE_APOSTROPHE:
            return K::Apostrophe;
        case SDL_SCANCODE_NONUSBACKSLASH:
            return K::World2;
        case SDL_SCANCODE_SPACE:
            return K::Space;
        case SDL_SCANCODE_LSHIFT:
            return K::Shift;
        case SDL_SCANCODE_RSHIFT:
            return K::RightShift;
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL:
            return K::Control;
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT:
            return K::Alt;
        case SDL_SCANCODE_ESCAPE:
        case SDL_SCANCODE_AC_BACK:
            return K::Escape;
        case SDL_SCANCODE_RETURN:
            return K::Enter;
        case SDL_SCANCODE_TAB:
            return K::Tab;
        case SDL_SCANCODE_BACKSPACE:
            return K::Backspace;
        case SDL_SCANCODE_PAGEUP:
            return K::PageUp;
        case SDL_SCANCODE_PAGEDOWN:
            return K::PageDown;
        case SDL_SCANCODE_HOME:
            return K::Home;
        case SDL_SCANCODE_END:
            return K::End;
        case SDL_SCANCODE_DELETE:
            return K::Delete;
        case SDL_SCANCODE_SLASH:
            return K::Slash;
        case SDL_SCANCODE_LEFT:
            return K::Left;
        case SDL_SCANCODE_UP:
            return K::Up;
        case SDL_SCANCODE_RIGHT:
            return K::Right;
        case SDL_SCANCODE_DOWN:
            return K::Down;
        default:
            return 0;
        }
    }

    int ButtonIndex(Uint8 button) {
        switch (button) {
        case SDL_BUTTON_LEFT:
            return perlin::Mouse::Left;
        case SDL_BUTTON_RIGHT:
            return perlin::Mouse::Right;
        case SDL_BUTTON_MIDDLE:
            return perlin::Mouse::Middle;
#ifdef SDL_PLATFORM_ANDROID
        // SDL's Android backend reports forward as X1 and back as X2, the reverse of every other platform.
        case SDL_BUTTON_X1:
            return perlin::Mouse::Forward;
        case SDL_BUTTON_X2:
            return perlin::Mouse::Back;
#else
        case SDL_BUTTON_X1:
            return perlin::Mouse::Back;
        case SDL_BUTTON_X2:
            return perlin::Mouse::Forward;
#endif
        default:
            return -1;
        }
    }

}

#ifdef SDL_PLATFORM_ANDROID
namespace {
    perlin::platform::TouchTimes gTouchTimes;
}

// Called by the Java class TouchTimes, right before SDL gets the same touch.
extern "C" JNIEXPORT void JNICALL Java_io_perlin_client_TouchTimes_moved(JNIEnv*, jclass, jint pointer,
                                                                         jfloat x, jfloat y,
                                                                         jlong nanoseconds) {
    // SDL numbers fingers from one.
    gTouchTimes.Moved(static_cast<int64_t>(pointer) + 1, x, y, std::chrono::nanoseconds(nanoseconds));
}
#endif

void AppPlatform_SDL::SetTouchState(const perlin::TouchState& state) {
    touch.SetState(state);
}

bool AppPlatform_SDL::TakeTouchLayout(std::map<std::string, perlin::TouchPlace>& out) {
    return touch.TakeEditResult(out);
}

void AppPlatform_SDL::SetTouchMode(bool on) {
    if (on == touchMode)
        return;
    if (game)
        touch.HandOver(game->GetInput());
    touchMode = on;
#ifdef PERLIN_UWP
    SyncUwpCursor();
    if (!on) {
        keyboardRequested = false;
        keyboardShown = false;
        SDL_StopTextInput(window);
    }
#else
    if (on) {
        cursorReturn.reset();
#ifndef PERLIN_MOBILE
        nativeCaptureWanted = false;
        if (window && SDL_GetWindowRelativeMouseMode(window))
            SDL_SetWindowRelativeMouseMode(window, false);
        SyncNativeCursorCapture();
#endif
        if (game)
            game->GetInput().SetCaptured(true);
    } else {
        if (game)
            game->GetInput().SetCaptured(cursorCaptured);
#ifndef PERLIN_MOBILE
        keyboardShown = false;
        SDL_StopTextInput(window);
#endif
    }
#endif
}

void AppPlatform_SDL::MouseTakesOver() {
    // A captured mouse and fingers on the screen play together.
    if (!cursorCaptured || !touch.Touched())
        SetTouchMode(false);
}

void AppPlatform_SDL::MovePointer(float dx, float dy) {
    if (!game)
        return;
    const auto pixels = FramebufferExtent();
    const float w = static_cast<float>(pixels.width), h = static_cast<float>(pixels.height);
    if (!pointerShown) {
        perlin::Input& in = game->GetInput();
        pointerX = in.WindowMouseX() > 0 ? in.WindowMouseX() : w * 0.5f;
        pointerY = in.WindowMouseY() > 0 ? in.WindowMouseY() : h * 0.5f;
        pointerShown = true;
    }
    pointerX = std::clamp(pointerX.load() + dx, 0.0f, std::max(0.0f, w - 1.0f));
    pointerY = std::clamp(pointerY.load() + dy, 0.0f, std::max(0.0f, h - 1.0f));
    game->GetInput().OnMouseMove(pointerX, pointerY);
}

void AppPlatform_SDL::SyncPointer(float x, float y, perlin::Input& input) {
    input.OnMouseMove(windowMetrics.X(x), windowMetrics.Y(y));
}

float AppPlatform_SDL::PointerStep() const {
    const auto pixels = FramebufferExtent();
    constexpr float stepsAcrossShortAxis = 18.0f;
    return static_cast<float>(std::min(pixels.width, pixels.height)) / stepsAcrossShortAxis;
}

void AppPlatform_SDL::OnFocusLost(const SDL_Event& e, perlin::Input* input) {
    if (args.hidden)
        return;
    if (input && input->pauseOnLostFocus && !input->TextMode() && !input->FreeCursor() &&
#ifdef PERLIN_UWP
        uwpCaptureRequested.load(std::memory_order_acquire))
#else
        cursorRequested.load(std::memory_order_acquire))
#endif
        input->RequestFocusPause();
    (void)e;
    if (input) {
        input->ReleaseAll();
        input->DropLook();
        input->TakeWheel();
        input->SetTouchHold(false);
        input->TakeTouchTaps();
        touch.Cancel(*input);
    }
    padClick = -1;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    padLast = {};
    std::fill(std::begin(padState), std::end(padState), false);
    padScroll = 0.0f;
    pointerShown = false;
#endif
#ifdef PERLIN_MOBILE
    mobileFocused = false;
    tvClick = 0;
    keyboardRequested = keyboardShown = false;
    if (window)
        SDL_StopTextInput(window);
#endif
#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    cursorReturn.reset();
    nativeCaptureWanted = false;
    if (window && SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, false);
    SyncNativeCursorCapture();
#endif
}

void AppPlatform_SDL::OnGamepadAdded(const SDL_Event& e, perlin::Input* input) {
    devices.PadAdded();
    if (gamepad)
        return;
    gamepad = SDL_OpenGamepad(e.gdevice.which);
    if (gamepad && input)
        input->SetPadConnected(true);
}

void AppPlatform_SDL::OnGamepadRemoved(const SDL_Event& e, perlin::Input* input) {
    devices.PadRemoved(e.gdevice.which);
    if (!gamepad || SDL_GetGamepadID(gamepad) != e.gdevice.which)
        return;
    SDL_CloseGamepad(gamepad);
    gamepad = nullptr;
    if (!input)
        return;
    ReleasePadClick(*input);
    input->SetPadConnected(false);
    input->SetPadMove(0, 0);
    input->SetPadLook(0, 0);
    ReleasePadButtons(*input);
}

void AppPlatform_SDL::PressPadClick(perlin::Input& input, int code) {
    ReleasePadClick(input);
    padClick = code;
    input.SetPadQuickMove(code == perlin::Pad::Y);
    input.OnMouseDown(code == perlin::Pad::X ? perlin::Mouse::Right : perlin::Mouse::Left, false);
}

void AppPlatform_SDL::ReleasePadClick(perlin::Input& input) {
    const int code = std::exchange(padClick, -1);
    if (code < 0)
        return;
    input.OnMouseUp(code == perlin::Pad::X ? perlin::Mouse::Right : perlin::Mouse::Left, false);
    input.SetPadQuickMove(false);
}

void AppPlatform_SDL::StepPointer(perlin::Input& input, int code) {
    const float pitch = input.SlotPitch();
    const float step = pitch > 0.0f ? pitch : PointerStep();
    const float dx = code == perlin::Pad::DpadLeft ? -step : code == perlin::Pad::DpadRight ? step : 0.0f;
    const float dy = code == perlin::Pad::DpadUp ? -step : code == perlin::Pad::DpadDown ? step : 0.0f;
    NudgePointer(dx, dy);
}

void AppPlatform_SDL::NudgePointer(float dx, float dy) {
    if (virtualPointer || tvMode) {
        MovePointer(dx, dy);
        return;
    }
    pointerRestX += dx / windowMetrics.X(1.0f);
    pointerRestY += dy / windowMetrics.Y(1.0f);
    const float wholeX = std::trunc(pointerRestX), wholeY = std::trunc(pointerRestY);
    if (wholeX == 0.0f && wholeY == 0.0f)
        return;
    pointerRestX -= wholeX;
    pointerRestY -= wholeY;
    float x = 0, y = 0;
    SDL_GetMouseState(&x, &y);
    SDL_WarpMouseInWindow(window, x + wholeX, y + wholeY);
}

void AppPlatform_SDL::SyncPadCursor(const perlin::Input& input) {
    const bool hide = input.TextMode() && input.HidesPadCursor();
    if (hide == padCursorHidden)
        return;
    padCursorHidden = hide;
    if (hide)
        SDL_HideCursor();
    else
        SDL_ShowCursor();
}

void AppPlatform_SDL::SetPadButton(perlin::Input& input, int code, bool pressed) {
    if (padState[code] == pressed)
        return;
    padState[code] = pressed;
    if (pressed)
        input.OnPadDown(code);
    else
        input.OnPadUp(code);
}

void AppPlatform_SDL::ReleasePadButtons(perlin::Input& input) {
    for (int code = 0; code < perlin::Pad::kCount; ++code)
        SetPadButton(input, code, false);
}

void AppPlatform_SDL::OnGamepadButton(const SDL_Event& e, perlin::Input* input) {
    if (!input || !gamepad || SDL_GetGamepadID(gamepad) != e.gbutton.which)
        return;
    const bool pressed = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (!WindowFocused())
        return;
#endif
    const int code = e.gbutton.button;
    // Only the standard buttons through D-pad right share SDL's numbering.
    static_assert(SDL_GAMEPAD_BUTTON_DPAD_RIGHT == perlin::Pad::DpadRight);
    if (code < perlin::Pad::A || code > perlin::Pad::DpadRight)
        return;
    if (pressed)
        input->NoteDevice(perlin::InputDevice::Gamepad);
    if (pressed && touchMode)
        SetTouchMode(false);
    if (!pressed && code == padClick) {
        ReleasePadClick(*input);
        return;
    }
    if (input->TextMode() && !input->PadCapture()) {
        if (pressed && code >= perlin::Pad::DpadUp && code <= perlin::Pad::DpadRight) {
            StepPointer(*input, code);
            return;
        }
        // Bedrock takes half a stack with X, moves one at once with Y and turns the tabs with the shoulders.
        const bool slots = input->SlotPitch() > 0.0f;
        if (slots && pressed && (code == perlin::Pad::LeftShoulder || code == perlin::Pad::RightShoulder)) {
            input->StepPadTab(code == perlin::Pad::LeftShoulder ? -1 : 1);
        } else if (code == perlin::Pad::A || (slots && (code == perlin::Pad::X || code == perlin::Pad::Y))) {
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
            if (pressed && virtualPointer && !pointerShown)
                MovePointer(0, 0);
#endif
            if (pressed)
                PressPadClick(*input, code);
        } else if ((code == perlin::Pad::B || code == perlin::Pad::Start) && pressed) {
            input->OnKeyDown(perlin::Key::Escape);
            input->OnKeyUp(perlin::Key::Escape);
        }
        return;
    }
    SetPadButton(*input, code, pressed);
}

bool AppPlatform_SDL::IsTvPointerKey(const SDL_KeyboardEvent& k, perlin::Input* input) const {
#ifdef PERLIN_UWP
    (void)k;
    (void)input;
    return false;
#else
    return input && tvMode && input->TextMode() && !input->Keyboard() &&
           (k.scancode == SDL_SCANCODE_UP || k.scancode == SDL_SCANCODE_DOWN ||
            k.scancode == SDL_SCANCODE_LEFT || k.scancode == SDL_SCANCODE_RIGHT ||
            k.scancode == SDL_SCANCODE_SELECT || k.scancode == SDL_SCANCODE_RETURN);
#endif
}

void AppPlatform_SDL::OnKeyDown(const SDL_KeyboardEvent& k, perlin::Input* input) {
#ifdef PERLIN_UWP
    // System BackRequested is also delivered for controller B. Do not
    // switch away from gamepad navigation on its duplicate synthetic key.
    if (!WindowFocused() || k.scancode == SDL_SCANCODE_AC_BACK)
        return;
#endif
    if (input && !k.repeat)
        input->NoteDevice(perlin::InputDevice::Mouse);
    if (IsTvPointerKey(k, input)) {
        const float step = PointerStep();
        switch (k.scancode) {
        case SDL_SCANCODE_UP:
            MovePointer(0, -step);
            break;
        case SDL_SCANCODE_DOWN:
            MovePointer(0, step);
            break;
        case SDL_SCANCODE_LEFT:
            MovePointer(-step, 0);
            break;
        case SDL_SCANCODE_RIGHT:
            MovePointer(step, 0);
            break;
        default:
            if (!k.repeat) {
#ifdef PERLIN_MOBILE
                tvClick = k.scancode;
                if (!pointerShown)
                    MovePointer(0, 0);
#endif
                input->OnMouseDown(perlin::Mouse::Left, false);
            }
        }
        return;
    }
    if (!input)
        return;
    const int key = KeyFromScancode(k.scancode);
    if (key && !k.repeat)
        input->OnKeyDown(key);
    else if (key && k.repeat && input->TextMode())
        input->OnKeyRepeat(key);
}

void AppPlatform_SDL::OnKeyUp(const SDL_KeyboardEvent& k, perlin::Input* input) {
#ifdef PERLIN_UWP
    if (k.scancode == SDL_SCANCODE_AC_BACK)
        return;
#endif
#ifdef PERLIN_MOBILE
    if (input && tvClick && tvClick == k.scancode) {
        tvClick = 0;
        input->OnMouseUp(perlin::Mouse::Left, false);
        return;
    }
#else
    if (IsTvPointerKey(k, input) &&
        (k.scancode == SDL_SCANCODE_SELECT || k.scancode == SDL_SCANCODE_RETURN)) {
        input->OnMouseUp(perlin::Mouse::Left, false);
        return;
    }
#endif
    if (input)
        if (int key = KeyFromScancode(k.scancode))
            input->OnKeyUp(key);
}

void AppPlatform_SDL::OnTextInput(const SDL_TextInputEvent& t, perlin::Input* input) {
    if (!input || !input->TextMode())
        return;
    const char* p = t.text;
    while (p && *p) {
        Uint32 cp = SDL_StepUTF8(&p, nullptr);
        if (cp == 0)
            break;
        input->OnChar(static_cast<int>(cp));
    }
}

void AppPlatform_SDL::OnMouseMotion(const SDL_MouseMotionEvent& m, perlin::Input* input) {
#ifdef PERLIN_UWP
    if (!WindowFocused() || (m.timestamp && m.timestamp < uwpRelativeChangeTimestamp))
        return;
#endif
    if (m.which == SDL_TOUCH_MOUSEID || (!args.hidden && !WindowFocused()))
        return;
    if (!touchMode && touch.Editing() && input) {
        if (editMouseDown) {
            touch.FingerMove(*input, kTouchEditorMouseId, windowMetrics.X(m.x), windowMetrics.Y(m.y),
                             windowMetrics.X(m.xrel), windowMetrics.Y(m.yrel));
        }
        return;
    }
    // SDL resets relative deltas for its generated cursor-warp events. Those
    // move the pointer, but do not change the physical device in use.
    if (m.xrel != 0 || m.yrel != 0) {
        MouseTakesOver();
        if (input)
            input->NoteDevice(perlin::InputDevice::Mouse);
    } else if (touchMode) {
        return;
    }
#ifdef PERLIN_UWP
    if (m.xrel != 0 || m.yrel != 0)
        pointerShown = false;
    else if (pointerShown && input && input->ActiveDevice() == perlin::InputDevice::Gamepad)
        return;
#else
    pointerShown = false;
#endif
    if (input) {
        // Gameplay consumes relative deltas directly. Keep high-rate motion
        // out of the UI queue while the cursor is captured.
        if (cursorCaptured)
            input->OnMouseDelta(m.xrel, m.yrel);
        else
            SyncPointer(m.x, m.y, *input);
    }
}

void AppPlatform_SDL::OnMouseButtonDown(const SDL_MouseButtonEvent& b, perlin::Input* input) {
    if (b.which == SDL_TOUCH_MOUSEID)
        return;
    if (!args.hidden && !WindowFocused())
        return;
    if (!touchMode && touch.Editing() && input) {
        const auto pixels = FramebufferExtent();
        touch.SetViewport(pixels.width, pixels.height);
        editMouseDown = true;
        touch.FingerDown(*input, kTouchEditorMouseId, windowMetrics.X(b.x), windowMetrics.Y(b.y));
        return;
    }
    MouseTakesOver();
    if (input)
        input->NoteDevice(perlin::InputDevice::Mouse);
    pointerShown = false;
#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    SyncNativeCursorCapture();
#endif
    if (input && !cursorCaptured)
        SyncPointer(b.x, b.y, *input);
    if (!cursorCaptured && input && !input->TextMode() && !input->FreeCursor() &&
        !input->FocusPausePending()) {
#ifdef PERLIN_UWP
        const bool requested = uwpCaptureRequested.load(std::memory_order_acquire);
#else
        const bool requested = cursorRequested.load(std::memory_order_acquire);
#endif
        if (requested) {
            // Browsers may require a real click to enter pointer lock.
            SetCursorCaptured(true);
            return;
        }
    }
    if (input)
        if (int idx = ButtonIndex(b.button); idx >= 0)
            input->OnMouseDown(idx);
}

void AppPlatform_SDL::OnMouseButtonUp(const SDL_MouseButtonEvent& b, perlin::Input* input) {
    if (b.which == SDL_TOUCH_MOUSEID)
        return;
    if (editMouseDown && input) {
        editMouseDown = false;
        touch.FingerUp(*input, kTouchEditorMouseId, windowMetrics.X(b.x), windowMetrics.Y(b.y));
        return;
    }
    if (input && !cursorCaptured)
        SyncPointer(b.x, b.y, *input);
    if (input)
        if (int idx = ButtonIndex(b.button); idx >= 0)
            input->OnMouseUp(idx);
}

void AppPlatform_SDL::OnFinger(const SDL_Event& e, perlin::Input* input) {
#ifdef PERLIN_MOBILE
    if (!WindowFocused()) {
        if (input)
            touch.Cancel(*input);
        return;
    }
#endif
    if (e.tfinger.touchID == SDL_MOUSE_TOUCHID || e.tfinger.touchID == SDL_PEN_TOUCHID)
        return;
    if (input && !touchMode && e.type == SDL_EVENT_FINGER_DOWN)
        SetTouchMode(true);
    if (!input || !touchMode)
        return;
    if (e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_MOTION)
        input->NoteDevice(perlin::InputDevice::Touch);
    const auto pixels = FramebufferExtent();
    touch.SetViewport(pixels.width, pixels.height);
    const float w = static_cast<float>(pixels.width), h = static_cast<float>(pixels.height);
    const int64_t id = static_cast<int64_t>(e.tfinger.fingerID);
    using Phase = perlin::FingerEvent::Phase;
    const Phase phase = e.type == SDL_EVENT_FINGER_DOWN     ? Phase::Down
                        : e.type == SDL_EVENT_FINGER_MOTION ? Phase::Move
                        : e.type == SDL_EVENT_FINGER_UP     ? Phase::Up
                                                            : Phase::Cancel;
#ifdef SDL_PLATFORM_ANDROID
    if (phase == Phase::Down)
        gTouchTimes.Start(id, e.tfinger.x, e.tfinger.y);
    else if (phase != Phase::Move)
        gTouchTimes.End(id);
    else if (const auto samples = gTouchTimes.Take(id, e.tfinger.x, e.tfinger.y); !samples.empty()) {
        for (const auto& at : samples) {
            const perlin::FingerEvent moved{phase,     id,        at.x * w,           at.y * h,
                                            at.dx * w, at.dy * h, e.tfinger.pressure, at.time};
            devices.NoteFinger({static_cast<uint64_t>(id), moved.x, moved.y, moved.pressure}, true);
            if (!input->DeferFinger(moved))
                ApplyFinger(moved, *input);
        }
        return;
    }
#endif
    const std::chrono::nanoseconds age(static_cast<int64_t>(SDL_GetTicksNS() - e.tfinger.timestamp));
    const perlin::FingerEvent finger{
        phase,
        id,
        e.tfinger.x * w,
        e.tfinger.y * h,
        e.tfinger.dx * w,
        e.tfinger.dy * h,
        e.tfinger.pressure,
        std::chrono::steady_clock::now() -
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(age)};
    if (phase == Phase::Cancel)
        devices.ForgetFingers();
    else
        devices.NoteFinger({static_cast<uint64_t>(id), finger.x, finger.y, finger.pressure},
                           phase != Phase::Up);
    if (!input->DeferFinger(finger))
        ApplyFinger(finger, *input);
}

void AppPlatform_SDL::ApplyFinger(const perlin::FingerEvent& finger, perlin::Input& input) {
    using Phase = perlin::FingerEvent::Phase;
    switch (finger.phase) {
    case Phase::Down: {
#ifdef PERLIN_MOBILE
        pointerShown = false;
        if (input.Keyboard() && !keyboardShown)
            keyboardRequested = false;
#else
        constexpr int keyboardDelayFrames = 4;
        if (input.Keyboard())
            keyboardPending = keyboardDelayFrames;
#endif
        touch.FingerDown(input, finger.id, finger.x, finger.y);
        break;
    }
    case Phase::Move:
        touch.FingerMove(input, finger.id, finger.x, finger.y, finger.dx, finger.dy, finger.at);
        break;
    case Phase::Up:
        touch.FingerUp(input, finger.id, finger.x, finger.y);
        break;
    case Phase::Cancel:
        touch.Cancel(input);
    }
}

void AppPlatform_SDL::HandleEvent(const SDL_Event& e) {
    if (args.headless && e.type != SDL_EVENT_QUIT)
        return;
    if (exportWindow.Handle(e))
        return;
    perlin::Input* input = game ? &game->GetInput() : nullptr;
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) {
        if (!window || e.window.windowID != SDL_GetWindowID(window))
            return;
        SyncDesktopWindowState();
    }
#endif
    switch (e.type) {
    case SDL_EVENT_QUIT:
        perlin::Log("boot", "SDL quit event received");
        isRunning = false;
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (window && e.window.windowID == SDL_GetWindowID(window)) {
            perlin::Log("boot", "game window close requested");
            isRunning = false;
        }
        break;
    case SDL_EVENT_DROP_FILE:
        if (e.drop.data)
            PushDropped(e.drop.data);
        break;
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    case SDL_EVENT_DISPLAY_ADDED:
    case SDL_EVENT_DISPLAY_REMOVED:
    case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED:
        fullscreenModesDirty = true;
        break;
#endif
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
#ifdef PERLIN_MOBILE
    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
#endif
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
    case SDL_EVENT_WINDOW_SHOWN:
#ifndef __EMSCRIPTEN__
        SyncWindowMetrics(true);
#endif
        // The browser coalesces all resize events at PumpFrame's end; do
        // not feed SDL_SetWindowSize back into the current event drain.
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
#ifdef PERLIN_MOBILE
        mobileFocused = true;
#endif
#ifdef PERLIN_UWP
        uwpCaptureRetry = {};
        SyncUwpCursor();
#else
        ApplyNativeCursorRequest();
#ifdef SDL_PLATFORM_MACOS
        // macOS does not give the pointer back to an application in the background. It would stay at
        // one point, clicks included. Moving it to where it already is attaches it to the mouse again.
        if (!SDL_GetWindowRelativeMouseMode(window)) {
            float x = 0, y = 0;
            SDL_GetGlobalMouseState(&x, &y);
            SDL_WarpMouseGlobal(x, y);
        }
#endif
#endif
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
        OnFocusLost(e, input);
        break;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    case SDL_EVENT_SCREEN_KEYBOARD_SHOWN:
        keyboardShown = true;
        break;
#endif
    case SDL_EVENT_SCREEN_KEYBOARD_HIDDEN:
        keyboardShown = false;
        break;
#if defined(PERLIN_IOS) || defined(PERLIN_UWP)
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        backgrounded = true;
        OnFocusLost(e, input);
        if (game)
            game->OnBackground();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
#ifdef PERLIN_IOS
        mobileMinimized = true;
#endif
        backgrounded = false;
        surfaceChanged = true;
        SyncWindowMetrics(true);
#ifdef PERLIN_UWP
        uwpCaptureRetry = {};
        SyncUwpCursor();
#endif
        break;
#elif defined(SDL_PLATFORM_ANDROID)
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        perlin::Log("app", "Android background: suspending rendering");
        androidSurface.OnBackground();
        backgrounded = true;
        OnFocusLost(e, input);
        if (game)
            game->OnBackground();
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        perlin::Log("app", "Android foreground: waiting for a valid surface");
        androidSurface.OnForeground();
        backgrounded = false;
        break;
    case SDL_EVENT_LOW_MEMORY:
        perlin::Log("app", "warning: the system is low on memory");
        break;
    case SDL_EVENT_TERMINATING:
        perlin::Log("app", "the system is terminating the app");
        break;
#endif
    case SDL_EVENT_GAMEPAD_ADDED:
        OnGamepadAdded(e, input);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        OnGamepadRemoved(e, input);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (const int index = devices.PadIndex(e.gbutton.which);
            input && index >= 0 && input->PadsWatched()) {
            perlin::InputEvent report{perlin::InputEvent::PadButton, e.gbutton.button,
                                      e.gbutton.down ? 1.0f : 0.0f, 0};
            report.device = index;
            report.down = e.gbutton.down;
            input->OnPadReport(report);
            OnGamepadButton(e, input);
            input->OnPadReport({perlin::InputEvent::PadEnd, 0, 0, 0});
            break;
        }
        OnGamepadButton(e, input);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
#ifdef PERLIN_MOBILE
        if (!WindowFocused())
            break;
#endif
        if (input && gamepad && SDL_GetGamepadID(gamepad) == e.gaxis.which) {
            const float value = static_cast<float>(e.gaxis.value) / static_cast<float>(SDL_JOYSTICK_AXIS_MAX);
            const bool trigger = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                                 e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            if (trigger ? value > kTriggerThreshold : std::fabs(value) > input->PadPointerDeadzone()) {
                input->NoteDevice(perlin::InputDevice::Gamepad);
                if (touchMode)
                    SetTouchMode(false);
            }
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        OnKeyDown(e.key, input);
        break;
    case SDL_EVENT_KEY_UP:
        OnKeyUp(e.key, input);
        break;
    case SDL_EVENT_TEXT_EDITING:
        devices.NoteComposing(e.edit.text);
        break;
    case SDL_EVENT_TEXT_INPUT:
        devices.NoteComposing(nullptr);
        OnTextInput(e.text, input);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        OnMouseMotion(e.motion, input);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        OnMouseButtonDown(e.button, input);
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        OnMouseButtonUp(e.button, input);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
#ifdef PERLIN_UWP
        if (!WindowFocused())
            break;
        if (e.wheel.x != 0 || e.wheel.y != 0)
            pointerShown = false;
#endif
        if (input && e.wheel.which != SDL_TOUCH_MOUSEID) {
            if (e.wheel.x != 0 || e.wheel.y != 0) {
#ifdef __ANDROID__
                // A wheel event can be the first indication that an OTG mouse is connected.
                MouseTakesOver();
#endif
                input->NoteDevice(perlin::InputDevice::Mouse);
            }
            input->OnMouseWheel(e.wheel.y);
            input->OnMouseWheelSideways(e.wheel.x);
        }
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        OnFinger(e, input);
        break;
    default:
        break;
    }
}

void AppPlatform_SDL::PumpGamepad() {
    if (!game)
        return;
    perlin::Input& in = game->GetInput();
    // UI scrolling and pointer movement follow real input polling, independent of simulation ticks.
    constexpr float maxPollSeconds = 0.1f;
    constexpr float scrollStepsPerSecond = 9.0f;
    const auto now = std::chrono::steady_clock::now();
    const float elapsedSeconds =
        padLast.time_since_epoch().count() == 0
            ? 0.0f
            : std::min(maxPollSeconds, std::chrono::duration<float>(now - padLast).count());
    padLast = now;
    SyncPadCursor(in);
    if (!gamepad) {
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        return;
    }
    const auto axis = [&](SDL_GamepadAxis axisId) {
        if (in.PadAxisMuted(axisId))
            return 0.0f;
        return std::clamp(static_cast<float>(SDL_GetGamepadAxis(gamepad, axisId)) /
                              static_cast<float>(SDL_JOYSTICK_AXIS_MAX),
                          -1.0f, 1.0f);
    };
    const float leftX = axis(SDL_GAMEPAD_AXIS_LEFTX), leftY = axis(SDL_GAMEPAD_AXIS_LEFTY);
    const float rightX = axis(SDL_GAMEPAD_AXIS_RIGHTX), rightY = axis(SDL_GAMEPAD_AXIS_RIGHTY);
    const float leftTrigger = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                rightTrigger = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const auto applyDeadzone = [deadzone = in.PadPointerDeadzone()](float value) {
        return perlin::look::AxisPastDeadzone(value, deadzone);
    };

    if (in.TextMode() && !in.PadCapture()) {
        ReleasePadButtons(in);
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        const float stickX = applyDeadzone(leftX), stickY = applyDeadzone(leftY);
        if (in.HidesPadCursor()) {
            if (const auto step = padSteps.update(stickX, stickY, elapsedSeconds)) {
                using Step = perlin::input::MenuStep;
                StepPointer(in, *step == Step::Up     ? perlin::Pad::DpadUp
                                : *step == Step::Down ? perlin::Pad::DpadDown
                                : *step == Step::Left ? perlin::Pad::DpadLeft
                                                      : perlin::Pad::DpadRight);
            }
        } else {
            const auto travel = padPointer.move(stickX, stickY, in.PadCursorSensitivity(), elapsedSeconds);
            if (travel.x != 0.0f || travel.y != 0.0f)
                NudgePointer(travel.x * in.GuiUnit(), travel.y * in.GuiUnit());
        }
        padScroll += -applyDeadzone(rightY) * elapsedSeconds * scrollStepsPerSecond;
        if (std::fabs(padScroll) >= 1.0f) {
            in.OnMouseWheel(std::trunc(padScroll), false);
            padScroll -= std::trunc(padScroll);
        }
        return;
    }

    const float own = in.PadDeadzone();
    const float moveDeadzone = own > 0.0f ? own : perlin::look::kMoveDeadzone;
    in.SetPadMove(perlin::look::AxisPastDeadzone(leftX, moveDeadzone),
                  perlin::look::AxisPastDeadzone(leftY, moveDeadzone));
    const auto turn =
        perlin::look::StickPastDeadzone({rightX, rightY}, own > 0.0f ? own : perlin::look::kLookDeadzone);
    in.SetPadLook(turn.x, turn.y);
    struct VirtualButton {
        int code;
        bool pressed;
    };
    constexpr float stickThreshold = 0.5f;
    const VirtualButton buttons[] = {{perlin::Pad::LeftTrigger, leftTrigger > kTriggerThreshold},
                                     {perlin::Pad::RightTrigger, rightTrigger > kTriggerThreshold},
                                     {perlin::Pad::LeftStickUp, leftY < -stickThreshold},
                                     {perlin::Pad::LeftStickDown, leftY > stickThreshold},
                                     {perlin::Pad::LeftStickLeft, leftX < -stickThreshold},
                                     {perlin::Pad::LeftStickRight, leftX > stickThreshold},
                                     {perlin::Pad::RightStickUp, rightY < -stickThreshold},
                                     {perlin::Pad::RightStickDown, rightY > stickThreshold},
                                     {perlin::Pad::RightStickLeft, rightX < -stickThreshold},
                                     {perlin::Pad::RightStickRight, rightX > stickThreshold}};
    for (const auto& button : buttons)
        SetPadButton(in, button.code, button.pressed);
}
