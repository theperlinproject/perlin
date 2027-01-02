#pragma once
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/bindings/InputDevice.hpp"
#include "client/systems/input/TouchLook.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>
#include <concurrentqueue.h>

namespace perlin {
    struct InputEvent {
        enum Type {
            KeyDown,
            KeyUp,
            MouseMove,
            MouseDown,
            MouseUp,
            KeyRepeat,
            Char,
            PadDown,
            PadUp,
            // What a gamepad itself reports, only while a plugin watches. For an axis, y is set on the
            // gamepad that plays. The events between PadButton and PadEnd
            // are what the platform made of the same report.
            PadButton,
            PadAxis,
            PadEnd
        };
        Type type;
        int key;
        float x, y;
        bool physicalMouse = false;
        bool shift = false;
        bool ctrl = false;
        bool command = false;
        int device = 0;    // PadButton, PadAxis: which gamepad
        bool down = false; // PadButton
    };

    // A finger as the screen reports it, in framebuffer pixels.
    struct FingerEvent {
        enum class Phase { Down, Move, Up, Cancel } phase = Phase::Down;
        int64_t id = 0;
        float x = 0, y = 0, dx = 0, dy = 0, pressure = 0;
        std::chrono::steady_clock::time_point at{};
    };

    inline void AtomicAdd(std::atomic<float>& target, float value) {
        float expected = target.load(std::memory_order_relaxed);
        while (!target.compare_exchange_weak(expected, expected + value, std::memory_order_relaxed)) {}
    }

    class Input {
    public:
        void OnKeyDown(int key);
        void OnKeyUp(int key);
        void OnMouseMove(float x, float y);
        void OnMouseDown(int button, bool physical = true);
        void OnMouseUp(int button, bool physical = true);
        void OnMouseDelta(float dx, float dy) {
            std::lock_guard lock(lookMutex);
            lookX += dx;
            lookY += dy;
        }
        void OnTouchLook(float dx, float dy, std::chrono::steady_clock::time_point at) {
            std::lock_guard lock(lookMutex);
            touchLook.add({dx, dy}, at, std::chrono::steady_clock::now());
        }
        void TakeLook(float& dx, float& dy,
                      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
            std::lock_guard lock(lookMutex);
            const auto touch = touchLook.take(now);
            dx = static_cast<float>(std::exchange(lookX, 0.0) + touch.x);
            dy = static_cast<float>(std::exchange(lookY, 0.0) + touch.y);
        }
        void DropLook() {
            std::lock_guard lock(lookMutex);
            lookX = lookY = 0.0f;
            touchLook.clear();
        }
        void OnPadDown(int code);
        void OnPadUp(int code);
        // For the events that say what a gamepad itself reports.
        void OnPadReport(const InputEvent& event) {
            events.enqueue(event);
        }
        bool IsPadDown(int code) const {
            return code >= 0 && code < Pad::kCount && pad[code] && !padConsumed[code];
        }
        void NoteDevice(InputDevice device) {
            activeDevice.store(device, std::memory_order_relaxed);
        }
        InputDevice ActiveDevice() const {
            return activeDevice.load(std::memory_order_relaxed);
        }
        void SetPadMove(float x, float y) {
            padMoveX = x;
            padMoveY = y;
        }
        float PadMoveX() const {
            return padMoveX;
        }
        float PadMoveY() const {
            return padMoveY;
        }
        void SetPadLook(float x, float y) {
            padLookX = x;
            padLookY = y;
        }
        float PadLookX() const {
            return padLookX;
        }
        float PadLookY() const {
            return padLookY;
        }
        // A screen with item slots is open. A gamepad steps from slot to slot there; zero without one.
        void SetSlotPitch(float pixels) {
            slotPitch = pixels;
        }
        float SlotPitch() const {
            return slotPitch;
        }
        // The button that moves a stack at once. It counts as a click with Shift.
        void SetPadQuickMove(bool on) {
            padQuickMove = on;
        }
        bool QuickMoveHeld() const {
            return padQuickMove || IsKeyDown(Key::Shift);
        }
        void StepPadTab(int by) {
            padTabs += by;
        }
        int TakePadTabs() {
            return padTabs.exchange(0);
        }
        void SetHidePadCursor(bool on) {
            hidePadCursor = on;
        }
        bool HidesPadCursor() const {
            return hidePadCursor && ActiveDevice() == InputDevice::Gamepad;
        }
        void SetPadCursorSensitivity(float v) {
            padCursorSensitivity = v;
        }
        float PadCursorSensitivity() const {
            return padCursorSensitivity;
        }
        // Framebuffer pixels per GUI unit.
        void SetGuiUnit(float pixels) {
            guiUnit = pixels;
        }
        float GuiUnit() const {
            return guiUnit;
        }
        void SetPadCapture(bool on) {
            padCapture = on;
        }
        bool PadCapture() const {
            return padCapture;
        }
        void SetPadDeadzone(float v) {
            padDeadzone = v;
        }
        // Zero means the dead zones of the game.
        float PadDeadzone() const {
            return padDeadzone;
        }
        // For the pointer in menus, and to notice that the controller is in use.
        float PadPointerDeadzone() const {
            const float own = padDeadzone;
            return own > 0.0f ? own : 0.15f;
        }
        bool PadConnected() const {
            return padConnected;
        }
        void SetPadConnected(bool on) {
            padConnected = on;
        }
        void OnMouseWheel(float dy, bool physical = true) {
            AtomicAdd(physical ? mouseWheel : otherWheel, dy);
        }
        void OnMouseWheelSideways(float dx) {
            AtomicAdd(sideWheel, dx);
        }
        float TakeWheelSideways() {
            return sideWheel.exchange(0.0f, std::memory_order_relaxed);
        }
        struct WheelDelta {
            float mouse = 0.0f, other = 0.0f;
            constexpr float Total() const {
                return mouse + other;
            }
        };
        WheelDelta TakeWheelSources() {
            return {mouseWheel.exchange(0.0f, std::memory_order_relaxed),
                    otherWheel.exchange(0.0f, std::memory_order_relaxed)};
        }
        float TakeWheel() {
            return TakeWheelSources().Total();
        }
        void SetCaptured(bool c) {
            captured = c;
        }
        bool Captured() const {
            return captured;
        }
        std::atomic<bool> pauseOnLostFocus{true};
        void RequestFocusPause() {
            focusPause = true;
        }
        bool FocusPausePending() const {
            return focusPause.load();
        }
        bool TakeFocusPause() {
            return focusPause.exchange(false);
        }
        void OnKeyRepeat(int key);
        void OnChar(int codepoint);
        void SetTextMode(bool on) {
            textMode = on;
        }
        void SetFreeCursor(bool on) {
            freeCursor = on;
        }

        void RequestCursorCenter() {
            centerRequested = true;
        }
        bool TakeCursorCenter() {
            return centerRequested.exchange(false);
        }
        bool FreeCursor() const {
            return freeCursor;
        }
        bool TextMode() const {
            return textMode;
        }
        void SetKeyboard(bool on) {
            keyboard = on;
        }
        bool Keyboard() const {
            return keyboard;
        }
        // The text being typed stands at the bottom, where a screen keyboard would cover it.
        void SetTextAtBottom(bool on) {
            textAtBottom = on;
        }
        bool TextAtBottom() const {
            return textAtBottom;
        }
        void SetScreenKeyboardShown(bool on) {
            screenKeyboardShown = on;
        }
        bool ScreenKeyboardShown() const {
            return screenKeyboardShown;
        }
        void SetKeyboardInset(float fraction) {
            keyboardInset.store(fraction, std::memory_order_relaxed);
        }
        float KeyboardInset() const {
            return keyboardInset.load(std::memory_order_relaxed);
        }
        void ReleaseAll();

        // A plugin took this press: it reads as released until the next one.
        void ConsumeKey(int key, bool on) {
            keyConsumed[key & kKeyMask].store(on, std::memory_order_relaxed);
        }
        void ConsumeMouse(int button, bool on) {
            mouseConsumed[button & kMouseButtonMask].store(on, std::memory_order_relaxed);
        }
        void ConsumePad(int code, bool on) {
            if (code >= 0 && code < Pad::kCount)
                padConsumed[code].store(on, std::memory_order_relaxed);
        }

        void WatchPads(bool on) {
            padWatch.store(on, std::memory_order_release);
        }
        bool PadsWatched() const {
            return padWatch.load(std::memory_order_acquire);
        }
        // An axis a plugin keeps from the game.
        void MutePadAxis(int axis, bool on) {
            if (axis >= 0 && axis < kPadAxisCount)
                padAxisMuted[axis].store(on, std::memory_order_relaxed);
        }
        bool PadAxisMuted(int axis) const {
            return axis >= 0 && axis < kPadAxisCount && padAxisMuted[axis].load(std::memory_order_relaxed);
        }
        static constexpr int kPadAxisCount = 6;

        void WatchFingers(bool on) {
            fingerWatch.store(on, std::memory_order_release);
        }
        // True when the frame decides first. The finger comes back through TakeFinger then.
        bool DeferFinger(const FingerEvent& finger) {
            // Fingers that still wait keep the later ones behind them.
            if (!fingerWatch.load(std::memory_order_acquire) &&
                !fingersWaiting.load(std::memory_order_acquire))
                return false;
            fingersWaiting.fetch_add(1, std::memory_order_acq_rel);
            fingersIn.enqueue(finger);
            return true;
        }
        bool TakeFinger(FingerEvent& finger) {
            return fingersOut.try_dequeue(finger);
        }

        bool IsKeyDown(int key) const;
        bool IsMouseDown(int button) const;
        // Preserve a complete tap between two renders for menu widgets only.
        bool MenuPrimaryDown() const {
            return IsMouseDown(Mouse::Left) || menuTap.load(std::memory_order_relaxed);
        }
        // Framebuffer pixels from the corner of the interface, which keeps away from the edges of some screens.
        float MouseX() const {
            return mouseX.load(std::memory_order_relaxed) - areaX.load(std::memory_order_relaxed);
        }
        float MouseY() const {
            return mouseY.load(std::memory_order_relaxed) - areaY.load(std::memory_order_relaxed);
        }
        // From the corner of the window, as OnMouseMove takes them.
        float WindowMouseX() const {
            return mouseX.load(std::memory_order_relaxed);
        }
        float WindowMouseY() const {
            return mouseY.load(std::memory_order_relaxed);
        }
        void SetAreaCorner(float x, float y) {
            areaX.store(x, std::memory_order_relaxed);
            areaY.store(y, std::memory_order_relaxed);
        }
        // Moves the pointer to a place that MouseX and MouseY would return.
        void MoveMouseInArea(float x, float y) {
            OnMouseMove(x + areaX.load(std::memory_order_relaxed), y + areaY.load(std::memory_order_relaxed));
        }

        // What rounded corners, the camera and system bars take from the edges, in framebuffer pixels.
        struct Insets {
            float left = 0, top = 0, right = 0, bottom = 0;
        };
        void SetSafeInsets(const Insets& insets) {
            std::lock_guard lock(insetsMutex);
            safeInsets = insets;
        }
        Insets DeviceInsets() const {
            std::lock_guard lock(insetsMutex);
            return safeInsets;
        }
        // The player's own choice replaces what the device says.
        void SetChosenInsets(const std::optional<Insets>& insets) {
            std::lock_guard lock(insetsMutex);
            chosenInsets = insets;
        }
        Insets SafeInsets() const {
            std::lock_guard lock(insetsMutex);
            return chosenInsets.value_or(safeInsets);
        }

        // The pointer as the open screen sees it. It differs while a plugin moves or scales that screen.
        struct ScreenMap {
            float scale = 1, x = 0, y = 0;
        };
        void SetScreenMap(const ScreenMap& map) {
            screenMap = map;
        }
        float OnScreenX(float x) const {
            return (x - screenMap.x) / screenMap.scale;
        }
        float OnScreenY(float y) const {
            return (y - screenMap.y) / screenMap.scale;
        }
        float ScreenX() const {
            return OnScreenX(MouseX());
        }
        float ScreenY() const {
            return OnScreenY(MouseY());
        }

        // Deadlines use steady-clock milliseconds, including the grace period after release.
        void SetTouchAim(float nx, float ny, int64_t untilMs) {
            touchAimX.store(nx, std::memory_order_relaxed);
            touchAimY.store(ny, std::memory_order_relaxed);
            touchAimUntil.store(untilMs, std::memory_order_relaxed);
        }
        void EndTouchAim(int64_t untilMs) {
            touchAimUntil.store(untilMs, std::memory_order_relaxed);
        }
        bool TouchAim(int64_t nowMs, float& nx, float& ny) const {
            if (nowMs >= touchAimUntil.load(std::memory_order_relaxed))
                return false;
            nx = touchAimX.load(std::memory_order_relaxed);
            ny = touchAimY.load(std::memory_order_relaxed);
            return true;
        }
        void SetTouchHold(bool on) {
            touchHold.store(on, std::memory_order_relaxed);
        }
        bool TouchHold() const {
            return touchHold.load(std::memory_order_relaxed);
        }
        void AddTouchTap() {
            touchTaps.fetch_add(1, std::memory_order_relaxed);
        }
        bool TouchTapped() const {
            return touchTaps.load(std::memory_order_relaxed) > 0;
        }
        int TakeTouchTaps() {
            return touchTaps.exchange(0, std::memory_order_relaxed);
        }
        void SetTouchInteract(bool on) {
            touchInteract.store(on, std::memory_order_relaxed);
        }
        bool TouchInteract() const {
            return touchInteract.load(std::memory_order_relaxed);
        }
        void SetTouchMove(float x, float y) {
            touchMoveX = x;
            touchMoveY = y;
        }
        float TouchMoveX() const {
            return touchMoveX;
        }
        float TouchMoveY() const {
            return touchMoveY;
        }

        moodycamel::ConcurrentQueue<InputEvent> events;

    private:
        ScreenMap screenMap; // of the render thread
        mutable std::mutex insetsMutex;
        Insets safeInsets;
        std::optional<Insets> chosenInsets;
        std::atomic<float> areaX{0}, areaY{0};
        void QueueKey(InputEvent::Type type, int key);
        friend class InputManager;
        std::atomic<bool> consumedPrimary{false};
        std::atomic<bool> menuTap{false};
        std::atomic<bool> padWatch{false}, fingerWatch{false};
        std::atomic<bool> padAxisMuted[kPadAxisCount]{};
        std::atomic<float> slotPitch{0.0f};
        std::atomic<bool> padQuickMove{false}, hidePadCursor{false};
        std::atomic<int> padTabs{0};
        std::atomic<int> fingersWaiting{0};
        moodycamel::ConcurrentQueue<FingerEvent> fingersIn, fingersOut;
        // Polling wraps to the low bits. Mouse events reject out-of-range codes instead.
        static constexpr int kKeyCount = 256;
        static constexpr int kMouseButtonCount = 8;
        static constexpr int kKeyMask = kKeyCount - 1;
        static constexpr int kMouseButtonMask = kMouseButtonCount - 1;
        static_assert((kKeyCount & kKeyMask) == 0 && (kMouseButtonCount & kMouseButtonMask) == 0);
        std::atomic<bool> keys[kKeyCount]{};
        std::atomic<bool> buttons[kMouseButtonCount]{};
        std::atomic<bool> pad[Pad::kCount]{};
        std::atomic<bool> keyConsumed[kKeyCount]{}, mouseConsumed[kMouseButtonCount]{},
            padConsumed[Pad::kCount]{};
        std::atomic<InputDevice> activeDevice{InputDevice::Mouse};
        std::atomic<float> padMoveX{0}, padMoveY{0};
        std::atomic<float> padLookX{0}, padLookY{0};
        std::atomic<bool> padConnected{false};
        std::atomic<bool> padCapture{false};
        std::atomic<float> padDeadzone{0.0f}, padCursorSensitivity{1.0f}, guiUnit{1.0f};
        std::atomic<float> mouseX{0}, mouseY{0};
        // One mouse event moves both axes; the mutex keeps them in the same frame.
        std::mutex lookMutex;
        double lookX = 0, lookY = 0;
        TouchLook touchLook;
        std::atomic<float> mouseWheel{0}, otherWheel{0}, sideWheel{0};
        std::atomic<bool> captured{false};
        std::atomic<bool> focusPause{false};
        std::atomic<bool> freeCursor{false};
        std::atomic<bool> centerRequested{false};
        std::atomic<bool> textMode{false};
        std::atomic<bool> keyboard{false}, screenKeyboardShown{false}, textAtBottom{false};
        std::atomic<float> keyboardInset{0.0f};
        std::atomic<float> touchAimX{0.5f}, touchAimY{0.5f};
        std::atomic<int64_t> touchAimUntil{0};
        std::atomic<bool> touchHold{false};
        std::atomic<int> touchTaps{0};
        std::atomic<bool> touchInteract{false};
        std::atomic<float> touchMoveX{0}, touchMoveY{0};
    };
}
