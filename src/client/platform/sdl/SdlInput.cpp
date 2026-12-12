#include "util/AndroidPerformance.hpp"
#include "util/BuildTitle.hpp"
#include <algorithm>
#include "client/platform/sdl/AppPlatform_SDL.hpp"
#include "client/platform/sdl/DesktopEntry.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#ifdef PERLIN_UWP
#include "client/platform/sdl/UwpInputPolicy.hpp"
#endif
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/bindings/KeyMapping.hpp"

#include <SDL3/SDL.h>
#if defined(__ANDROID__)
#include <jni.h>
#include <android/native_window.h>
#endif

#ifdef _WIN32
#include <windows.h>
#ifdef PERLIN_UWP
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.UI.Core.h>
#endif
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "util/Env.hpp"
#include "util/GamePerformance.hpp"
#include <filesystem>
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <memory>
#include <iostream>
#include <thread>
#include "util/Log.hpp"
#ifdef PERLIN_MOBILE
#include "client/platform/sdl/MobileImport.hpp"
#endif
#include "util/FileIo.hpp"
#ifdef PERLIN_IOS
#include "client/platform/ios/DocumentPicker.hpp"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <miniz.h>
#endif

namespace {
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
            return K::F1 + 12 + (sc - SDL_SCANCODE_F13);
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
        case SDL_SCANCODE_RSHIFT:
            return K::Shift;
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
            return 0;
        case SDL_BUTTON_RIGHT:
            return 1;
        case SDL_BUTTON_MIDDLE:
            return 2;
        case SDL_BUTTON_X1:
            return 3;
        case SDL_BUTTON_X2:
            return 4;
        default:
            return -1;
        }
    }

}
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
        touch.Cancel(game->GetInput());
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
        if (window && SDL_GetWindowRelativeMouseMode(window))
            SDL_SetWindowRelativeMouseMode(window, false);
        SyncNativeCursorCapture();
        if (game)
            game->GetInput().SetCaptured(true);
    } else {
        if (game)
            game->GetInput().SetCaptured(false);
#ifndef PERLIN_MOBILE
        keyboardShown = false;
        SDL_StopTextInput(window);
#endif
    }
#endif
}

void AppPlatform_SDL::MovePointer(float dx, float dy) {
    if (!game)
        return;
    const auto pixels = FramebufferExtent();
    const float w = static_cast<float>(pixels.width), h = static_cast<float>(pixels.height);
    if (!pointerShown) {
        perlin::Input& in = game->GetInput();
        pointerX = in.MouseX() > 0 ? in.MouseX() : w * 0.5f;
        pointerY = in.MouseY() > 0 ? in.MouseY() : h * 0.5f;
        pointerShown = true;
    }
    pointerX = std::clamp(pointerX.load() + dx, 0.0f, std::max(0.0f, w - 1.0f));
    pointerY = std::clamp(pointerY.load() + dy, 0.0f, std::max(0.0f, h - 1.0f));
    game->GetInput().OnMouseMove(pointerX, pointerY);
}

void AppPlatform_SDL::DrawPointerOverlay(perlin::RenderContext& renderer) {
    if (!pointerShown || !game || !game->GetInput().TextMode())
        return;
    if (!pointerTexture) {

        static const char* const kArrow[19] = {"X...........", "XX..........", "XWX.........", "XWWX........",
                                               "XWWWX.......", "XWWWWX......", "XWWWWWX.....", "XWWWWWWX....",
                                               "XWWWWWWWX...", "XWWWWWWWWX..", "XWWWWWWWWWX.", "XWWWWWWXXXXX",
                                               "XWWWXWWX....", "XWWX.XWWX...", "XWX..XWWX...", "XX....XWWX..",
                                               "X.....XWWX..", ".......XWWX.", "........XX.."};
        std::vector<uint8_t> px(12 * 19 * 4, 0);
        for (int y = 0; y < 19; y++)
            for (int x = 0; x < 12; x++) {
                uint8_t* p = &px[static_cast<size_t>(y * 12 + x) * 4];
                const char c = kArrow[y][x];
                const uint8_t v = c == 'W' ? 255 : 0;
                p[0] = p[1] = p[2] = v;
                p[3] = c == '.' ? 0 : 255;
            }
        pointerTexture = renderer.UiCreateTexture(12, 19, px.data(), false);
    }
    const float s = std::max(1.0f, std::round(static_cast<float>(FramebufferExtent().height) / 360.0f));
    const float x0 = pointerX, y0 = pointerY, x1 = x0 + 12.0f * s, y1 = y0 + 19.0f * s;
    const perlin::UiVertex v[4] = {{x0, y0, 0.0f, 0xFFFFFFFFu, 0.0f, 0.0f},
                                   {x1, y0, 0.0f, 0xFFFFFFFFu, 1.0f, 0.0f},
                                   {x1, y1, 0.0f, 0xFFFFFFFFu, 1.0f, 1.0f},
                                   {x0, y1, 0.0f, 0xFFFFFFFFu, 0.0f, 1.0f}};
    const uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    if (const uint32_t mesh = renderer.UiCreateFrameMesh(v, 4, idx, 6)) {
        perlin::UiDraw draw;
        draw.mesh = mesh;
        draw.texture = pointerTexture;
        draw.premultiplied = true;
        renderer.UiSubmit(perlin::UiLayer::Top, draw);
        renderer.UiDestroyMesh(mesh);
    }
}

void AppPlatform_SDL::DrawTouchOverlay(perlin::RenderContext& renderer) {
    if ((!touchMode && !touch.Editing()) || !game)
        return;
    const auto pixels = FramebufferExtent();
    touch.SetViewport(pixels.width, pixels.height);
    touch.Draw(renderer, touch.Gameplay(game->GetInput()));
}

void AppPlatform_SDL::SyncPointer(float x, float y, perlin::Input& input) {
    input.OnMouseMove(windowMetrics.X(x), windowMetrics.Y(y));
}

float AppPlatform_SDL::PointerStep() const {
    const auto pixels = FramebufferExtent();
    return static_cast<float>(std::min(pixels.width, pixels.height)) / 18.0f;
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
        float dx, dy;
        input->TakeMouseDelta(dx, dy);
        input->TakeWheel();
        input->SetTouchHold(false);
        input->TakeTouchTaps();
        touch.Cancel(*input);
    }
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    padLast = {};
    padUiClick = false;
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
    if (window && SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, false);
    SyncNativeCursorCapture();
#endif
}

void AppPlatform_SDL::OnGamepadAdded(const SDL_Event& e, perlin::Input* input) {
    if (!gamepad && (gamepad = SDL_OpenGamepad(e.gdevice.which)) && input)
        input->SetPadConnected(true);
}

void AppPlatform_SDL::OnGamepadRemoved(const SDL_Event& e, perlin::Input* input) {
    if (!gamepad || SDL_GetGamepadID(gamepad) != e.gdevice.which)
        return;
    SDL_CloseGamepad(gamepad);
    gamepad = nullptr;
    if (!input)
        return;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (padUiClick) {
        input->OnMouseUp(0, false);
        padUiClick = false;
    }
#endif
    input->SetPadConnected(false);
    input->SetPadMove(0, 0);
    input->SetPadLook(0, 0);
    for (int c = 0; c < 64; c++)
        if (padState[c]) {
            padState[c] = false;
            input->OnPadUp(c);
        }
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
    if (code < 0 || code >= 15)
        return;
    if (pressed)
        input->NoteDevice(perlin::InputDevice::Gamepad);
    if (pressed && touchMode)
        SetTouchMode(false);
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (!pressed && code == perlin::Pad::A && padUiClick) {
        padUiClick = false;
        input->OnMouseUp(0, false);
        return;
    }
#endif
    if (input->TextMode() && !input->PadCapture()) {
        if (virtualPointer && pressed && code >= perlin::Pad::DpadUp && code <= perlin::Pad::DpadRight) {
            const float step = PointerStep();
            MovePointer(code == perlin::Pad::DpadLeft    ? -step
                        : code == perlin::Pad::DpadRight ? step
                                                         : 0.0f,
                        code == perlin::Pad::DpadUp     ? -step
                        : code == perlin::Pad::DpadDown ? step
                                                        : 0.0f);
            return;
        }
        if (code == perlin::Pad::A) {
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
            if (pressed && virtualPointer && !pointerShown)
                MovePointer(0, 0);
            if (pressed)
                padUiClick = true;
#endif
            if (pressed)
                input->OnMouseDown(0, false);
            else
                input->OnMouseUp(0, false);
        } else if ((code == perlin::Pad::B || code == perlin::Pad::Start) && pressed) {
            input->OnKeyDown(perlin::Key::Escape);
            input->OnKeyUp(perlin::Key::Escape);
        }
        return;
    }
    if (code == perlin::Pad::LeftShoulder && pressed)
        input->OnMouseWheel(1.0f, false);
    else if (code == perlin::Pad::RightShoulder && pressed)
        input->OnMouseWheel(-1.0f, false);
    if (padState[code] != pressed) {
        padState[code] = pressed;
        if (pressed)
            input->OnPadDown(code);
        else
            input->OnPadUp(code);
    }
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
                input->OnMouseDown(0, false);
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
        input->OnMouseUp(0, false);
        return;
    }
#else
    if (IsTvPointerKey(k, input) &&
        (k.scancode == SDL_SCANCODE_SELECT || k.scancode == SDL_SCANCODE_RETURN)) {
        input->OnMouseUp(0, false);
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
            touch.FingerMove(*input, 9999, windowMetrics.X(m.x), windowMetrics.Y(m.y),
                             windowMetrics.X(m.xrel), windowMetrics.Y(m.yrel));
        }
        return;
    }
    // SDL resets relative deltas for its generated cursor-warp events. Those
    // move the pointer, but do not change the physical device in use.
    if (m.xrel != 0 || m.yrel != 0) {
        SetTouchMode(false);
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
#ifdef PERLIN_UWP
        // Avoid enqueuing an absolute UI motion event for every raw mouse
        // sample in gameplay. Relative motion is accumulated atomically.
        if (cursorCaptured) {
            input->OnMouseDelta(m.xrel, m.yrel);
            return;
        }
        SyncPointer(m.x, m.y, *input);
#else
        if (cursorCaptured)
            input->OnMouseDelta(m.xrel, m.yrel);
        SyncPointer(m.x, m.y, *input);
#endif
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
        touch.FingerDown(*input, 9999, windowMetrics.X(b.x), windowMetrics.Y(b.y));
        return;
    }
    SetTouchMode(false);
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
        touch.FingerUp(*input, 9999, windowMetrics.X(b.x), windowMetrics.Y(b.y));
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
    const float x = e.tfinger.x * w, y = e.tfinger.y * h;
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN:
#ifdef PERLIN_MOBILE
        pointerShown = false;
        if (input->Keyboard() && !keyboardShown)
            keyboardRequested = false;
#else
        if (input->Keyboard())
            keyboardPending = 4;
#endif
        touch.FingerDown(*input, id, x, y);
        break;
    case SDL_EVENT_FINGER_MOTION:
        touch.FingerMove(*input, id, x, y, e.tfinger.dx * w, e.tfinger.dy * h);
        break;
    case SDL_EVENT_FINGER_UP:
        touch.FingerUp(*input, id, x, y);
        break;
    default:
        touch.Cancel(*input);
    }
}

void AppPlatform_SDL::HandleEvent(const SDL_Event& e) {
    if (args.headless && e.type != SDL_EVENT_QUIT)
        return;
    perlin::Input* input = game ? &game->GetInput() : nullptr;
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        isRunning = false;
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
        OnGamepadButton(e, input);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
#ifdef PERLIN_MOBILE
        if (!WindowFocused())
            break;
#endif
        if (input && gamepad && SDL_GetGamepadID(gamepad) == e.gaxis.which) {
            const float value = static_cast<float>(e.gaxis.value) / 32767.0f;
            const bool trigger = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ||
                                 e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
            if (trigger ? value > 0.4f : std::fabs(value) > input->PadDeadzone()) {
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
    case SDL_EVENT_TEXT_INPUT:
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
            if (e.wheel.x != 0 || e.wheel.y != 0)
                input->NoteDevice(perlin::InputDevice::Mouse);
            input->OnMouseWheel(e.wheel.y);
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
    const auto now = std::chrono::steady_clock::now();
    const float dt = padLast.time_since_epoch().count() == 0
                         ? 0.0f
                         : std::min(0.1f, std::chrono::duration<float>(now - padLast).count());
    padLast = now;
    if (!gamepad) {
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        return;
    }
    const auto axis = [&](SDL_GamepadAxis a) {
        return std::clamp(static_cast<float>(SDL_GetGamepadAxis(gamepad, a)) / 32767.0f, -1.0f, 1.0f);
    };
    const float lx = axis(SDL_GAMEPAD_AXIS_LEFTX), ly = axis(SDL_GAMEPAD_AXIS_LEFTY);
    const float rx = axis(SDL_GAMEPAD_AXIS_RIGHTX), ry = axis(SDL_GAMEPAD_AXIS_RIGHTY);
    const float lt = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const float dz = std::clamp(in.PadDeadzone(), 0.0f, 0.99f);
    const auto shape = [&](float v) {
        const float m = std::fabs(v);
        return m <= dz ? 0.0f : std::copysign(std::min(1.0f, (m - dz) / (1.0f - dz)), v);
    };

    if (in.TextMode() && !in.PadCapture()) {
        for (int c = 0; c < 64; c++)
            if (padState[c]) {
                padState[c] = false;
                in.OnPadUp(c);
            }
        in.SetPadMove(0, 0);
        in.SetPadLook(0, 0);
        const float sx = shape(lx), sy = shape(ly);
        if (sx != 0.0f || sy != 0.0f) {
            if (virtualPointer || tvMode) {
                const float speed = perlin::display::PointerSpeed(dt, FramebufferExtent().height);
                MovePointer(sx * std::fabs(sx) * speed, sy * std::fabs(sy) * speed);
            } else {
                float x = 0, y = 0;
                SDL_GetMouseState(&x, &y);
                const float speed = perlin::display::PointerSpeed(dt, FramebufferExtent().height);
                SDL_WarpMouseInWindow(window, x + sx * std::fabs(sx) * speed / windowMetrics.X(1.0f),
                                      y + sy * std::fabs(sy) * speed / windowMetrics.Y(1.0f));
            }
        }
        padScroll += -shape(ry) * dt * 9.0f;
        if (std::fabs(padScroll) >= 1.0f) {
            in.OnMouseWheel(std::trunc(padScroll), false);
            padScroll -= std::trunc(padScroll);
        }
        return;
    }

    in.SetPadMove(shape(lx), shape(ly));
    in.SetPadLook(shape(rx), shape(ry));
    struct Virtual {
        int code;
        bool on;
    };
    const float hi = 0.5f;
    const Virtual virtuals[] = {
        {perlin::Pad::LeftTrigger, lt > 0.4f},   {perlin::Pad::RightTrigger, rt > 0.4f},
        {perlin::Pad::LeftStickUp, ly < -hi},    {perlin::Pad::LeftStickDown, ly > hi},
        {perlin::Pad::LeftStickLeft, lx < -hi},  {perlin::Pad::LeftStickRight, lx > hi},
        {perlin::Pad::RightStickUp, ry < -hi},   {perlin::Pad::RightStickDown, ry > hi},
        {perlin::Pad::RightStickLeft, rx < -hi}, {perlin::Pad::RightStickRight, rx > hi}};
    for (const Virtual& v : virtuals) {
        if (padState[v.code] == v.on)
            continue;
        padState[v.code] = v.on;
        if (v.on)
            in.OnPadDown(v.code);
        else
            in.OnPadUp(v.code);
    }
}
