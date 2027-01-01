#include "client/systems/input/InputManager.hpp"
#include "client/systems/config/LookSpeed.hpp"
#include "util/Utf8.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace perlin {
    bool InputManager::Matches(Action action, const Binding& binding) const {
        if (options.HasAlternate(action, binding))
            return true;
        if (binding.device == Binding::Device::Gamepad)
            return options.GetPadKey(action) == binding;
        return options.GetKey(action) == binding;
    }

    void InputManager::Dispatch(const Binding& binding, bool ctrl) {
        if (rebinding) {
            if (binding.device == Binding::Device::Keyboard && binding.code == Key::Escape) {
                rebinding.reset();
                return;
            }
            if (binding.device == Binding::Device::Gamepad)
                options.SetPadKey(*rebinding, binding);
            else
                options.SetKey(*rebinding, binding);
            rebinding.reset();
            options.Save();
            return;
        }
        for (size_t i = 0; i < kActionCount; i++)
            if (Matches(static_cast<Action>(i), binding)) {
                const auto action = static_cast<Action>(i);
                suppressed.set(i, hooks && hooks->action && !blocked &&
                                      hooks->action(action, binding, true, false));
                if (Kept(action))
                    continue;
                pressed.set(i);
                if (ctrl)
                    ctrlPressed.set(i);
                if (action == Action::CycleItemLeft)
                    itemSteps += 1.0f;
                else if (action == Action::CycleItemRight)
                    itemSteps -= 1.0f;
            }
    }

    void InputManager::RecordGrabEscape() {
        // Three Esc presses within this real-time window release a plugin's input grab.
        constexpr auto escapeWindow = std::chrono::milliseconds(1500);
        const auto now = std::chrono::steady_clock::now();
        escapes = {escapes[1], escapes[2], now};
        if (escapes[0].time_since_epoch().count() != 0 && now - escapes[0] < escapeWindow)
            failsafe = true;
    }

    void InputManager::SetPluginHooks(std::shared_ptr<const PluginHooks> wanted) {
        hooks = std::move(wanted);
        input.WatchPads(hooks && hooks->pad);
        input.WatchFingers(hooks && hooks->finger);
        if (!hooks || !hooks->pad)
            for (int axis = 0; axis < Input::kPadAxisCount; ++axis)
                input.MutePadAxis(axis, false);
    }

    void InputManager::PollFingers() {
        if (!input.fingersWaiting.load(std::memory_order_acquire))
            return;
        FingerEvent finger;
        while (input.fingersIn.try_dequeue(finger)) {
            using Phase = FingerEvent::Phase;
            bool taken = hooks && hooks->finger && finger.phase != Phase::Cancel && hooks->finger(finger);
            const auto known = std::ranges::find(takenFingers, finger.id);
            if (known != takenFingers.end()) {
                // The game never saw this finger go down.
                taken = true;
                if (finger.phase == Phase::Up || finger.phase == Phase::Cancel)
                    takenFingers.erase(known);
            } else if (finger.phase == Phase::Down && taken) {
                takenFingers.push_back(finger.id);
            } else if (finger.phase == Phase::Up || finger.phase == Phase::Cancel) {
                taken = false;
            }
            if (finger.phase == Phase::Cancel) {
                takenFingers.clear();
                taken = false;
            }
            if (!taken)
                input.fingersOut.enqueue(finger);
            input.fingersWaiting.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    void InputManager::Consume(const InputEvent& event, bool on) {
        switch (event.type) {
        case InputEvent::MouseDown:
        case InputEvent::MouseUp:
            input.ConsumeMouse(event.key, on);
            if (on)
                polledButtons.reset(event.key);
            break;
        case InputEvent::KeyDown:
        case InputEvent::KeyUp:
            input.ConsumeKey(event.key, on);
            break;
        case InputEvent::PadDown:
        case InputEvent::PadUp:
            input.ConsumePad(event.key, on);
            break;
        default:
            break;
        }
    }

    bool InputManager::TakenInScreen(const InputEvent& event, const Binding& binding, bool down) {
        // Key bindings are being changed, or the keys are none of the plugins' business.
        if (rebinding || input.PadCapture() || privateScreen)
            return false;
        const bool repeat = event.type == InputEvent::KeyRepeat;
        bool taken = event.type != InputEvent::PadDown && event.type != InputEvent::PadUp && hooks &&
                     hooks->screen && hooks->screen(event);
        // A key that writes text is no action.
        if (!input.Keyboard())
            for (size_t i = 0; i < kActionCount; ++i) {
                const auto action = static_cast<Action>(i);
                if (!Matches(action, binding))
                    continue;
                if (!repeat) {
                    const bool cancelled =
                        hooks && hooks->action && hooks->action(action, binding, down, true);
                    suppressed.set(i, down && cancelled);
                }
                taken |= down && Kept(action);
            }
        return taken && down && !(event.type != InputEvent::MouseDown && event.key == Key::Escape);
    }

    bool InputManager::TakenByPlugin(const InputEvent& event) {
        switch (event.type) {
        case InputEvent::PadButton:
            dropPad = hooks && hooks->pad && hooks->pad(event.device, event.key, -1, event.down, event.x) &&
                      event.down;
            return true;
        case InputEvent::PadAxis: {
            const bool taken = hooks && hooks->pad && hooks->pad(event.device, -1, event.key, false, event.x);
            if (event.y != 0.0f)
                input.MutePadAxis(event.key, taken);
        }
            return true;
        case InputEvent::PadEnd:
            dropPad = false;
            return true;
        default:
            break;
        }
        Binding binding;
        bool down = false;
        switch (event.type) {
        case InputEvent::KeyDown:
        case InputEvent::KeyRepeat:
            down = true;
            [[fallthrough]];
        case InputEvent::KeyUp:
            binding = Binding::KeyboardKey(event.key);
            break;
        case InputEvent::MouseDown:
            down = true;
            [[fallthrough]];
        case InputEvent::MouseUp:
            binding = Binding::MouseButton(event.key);
            break;
        case InputEvent::PadDown:
            down = true;
            [[fallthrough]];
        case InputEvent::PadUp:
            binding = Binding::PadButton(event.key);
            break;
        case InputEvent::Char:
            return dropText;
        default:
            return false;
        }
        const bool repeat = event.type == InputEvent::KeyRepeat;
        if (!repeat)
            Consume(event, false);
        dropText = false;
        if (dropPad && down) {
            Consume(event, true);
            return true;
        }
        if (!hooks && consumed.none() && suppressed.none())
            return false;
        if (input.TextMode()) {
            if (!TakenInScreen(event, binding, down))
                return false;
            if (!repeat)
                Consume(event, true);
            dropText = binding.device == Binding::Device::Keyboard;
            return true;
        }
        if (!down)
            for (size_t i = 0; i < kActionCount; ++i)
                if (Matches(static_cast<Action>(i), binding)) {
                    suppressed.reset(i);
                    if (hooks && hooks->action && !blocked && !rebinding)
                        hooks->action(static_cast<Action>(i), binding, false, false);
                }
        return false;
    }

    float InputManager::MouseStep() const {
        return javaLook ? options.mouseSensitivity
                        : perlin::look::MouseStep(options.MouseSlider(windowWidth), windowWidth);
    }

    void InputManager::PollLookAndScroll() {
        const float mouseX = input.MouseX();
        const float mouseY = input.MouseY();
        look = {};
        const auto wheel = input.TakeWheelSources();
        const float steps = std::exchange(itemSteps, 0.0f);
        scroll = wheel.Total() + steps;
        nonMouseScroll = wheel.other + steps;
        const float sideways = input.TakeWheelSideways();
        if (hooks && hooks->wheel && !grabMouse && (scroll != 0.0f || sideways != 0.0f) &&
            hooks->wheel(sideways, scroll))
            scroll = nonMouseScroll = 0.0f;
        if (grabMouse && scroll != 0.0f) {
            PluginInput wheelEvent;
            wheelEvent.type = PluginInput::Type::Wheel;
            wheelEvent.y = scroll;
            pluginEvents.push_back(wheelEvent);
            scroll = 0.0f;
        }
        if (grabMouse)
            nonMouseScroll = 0.0f;
        float deltaX = 0, deltaY = 0;
        input.TakeLook(deltaX, deltaY);
        if (blocked) {
            look = {};
            pressed.reset();
        } else if (grabMouse) {
            look = {};
        } else if (input.Captured()) {
            // Settings from before the slider was the one of Bedrock keep their speed in this window.
            if (!javaLook && options.mouseLookFor <= 0.0f) {
                options.mouseLook = options.MouseSlider(windowWidth);
                options.mouseLookFor = options.mouseSensitivity;
            }
            const float sensitivity = MouseStep();
            look.yaw = deltaX * sensitivity;
            look.pitch = deltaY * sensitivity * (options.invertMouse ? 1.0f : -1.0f);
            constexpr float maxPollSeconds = 0.1f;
            const auto now = std::chrono::steady_clock::now();
            const float elapsedSeconds =
                lastPoll.time_since_epoch().count() == 0
                    ? 0.0f
                    : std::min(maxPollSeconds, std::chrono::duration<float>(now - lastPoll).count());
            lastPoll = now;
            const float stickX = input.PadLookX(), stickY = input.PadLookY();
            if (elapsedSeconds > 0.0f && (stickX != 0.0f || stickY != 0.0f)) {
                const float turn = perlin::look::StickSpeed(options.PadSlider()) * elapsedSeconds;
                look.yaw += stickX * turn;
                look.pitch +=
                    stickY * turn * perlin::look::kGamepadPitch * (options.padInvertY ? 1.0f : -1.0f);
            }
        } else if (haveMouse && IsDown(Action::Look)) {
            const float sensitivity = MouseStep();
            look.yaw = (mouseX - lastMouseX) * sensitivity;
            look.pitch = (mouseY - lastMouseY) * sensitivity * (options.invertMouse ? 1.0f : -1.0f);
        }
        lastMouseX = mouseX;
        lastMouseY = mouseY;
        haveMouse = true;
    }

    void InputManager::Poll(const MouseButtonFilter& mouseFilter, const PrimaryFilter& primaryFilter) {
        bool menuPress = false;
        pressed.reset();
        ctrlPressed.reset();
        InputEvent event;
        typed.clear();
        guiButtons.clear();
        pluginEvents.clear();
        PollFingers();
        while (input.events.try_dequeue(event)) {
            if (event.type == InputEvent::MouseDown || event.type == InputEvent::MouseUp) {
                if (event.key < 0 || event.key >= Input::kMouseButtonCount)
                    continue;
                const bool down = event.type == InputEvent::MouseDown;
                if (!down)
                    polledButtons.reset(event.key);
                // A top-layer control owns the whole click, including held-state polling.
                if (event.key == Mouse::Left) {
                    if (!down && input.consumedPrimary.exchange(false))
                        continue;
                    if (down && primaryFilter && primaryFilter(event.x, event.y)) {
                        input.consumedPrimary = true;
                        polledButtons.reset(Mouse::Left);
                        continue;
                    }
                }
                // Observation/cancellation before gameplay dispatch. A rejected press cannot
                // become a held repeat, even across frames. Releases always clear state.
                const bool cancel = mouseFilter && event.physicalMouse && !grabMouse && !input.TextMode() &&
                                    !blocked && !rebinding && input.Captured() &&
                                    mouseFilter(event.key, down, event.x, event.y);
                if (down && cancel) {
                    polledButtons.reset(event.key);
                    continue;
                }
                if (down)
                    polledButtons.set(event.key);
            }
            if (grabMouse || grabKeyboard) {
                if (event.type == InputEvent::KeyDown && event.key == Key::Escape)
                    RecordGrabEscape();
                PluginInput pluginEvent;
                pluginEvent.ctrl = input.IsKeyDown(Key::Control);
                pluginEvent.shift = input.IsKeyDown(Key::Shift);
                pluginEvent.alt = input.IsKeyDown(Key::Alt);
                if (event.type == InputEvent::MouseMove && grabMouse) {
                    pluginEvent.type = PluginInput::Type::Move;
                    pluginEvent.x = event.x;
                    pluginEvent.y = event.y;
                    if (!pluginEvents.empty() && pluginEvents.back().type == PluginInput::Type::Move)
                        pluginEvents.back() = pluginEvent;
                    else
                        pluginEvents.push_back(pluginEvent);
                    continue;
                }
                if ((event.type == InputEvent::MouseDown || event.type == InputEvent::MouseUp) && grabMouse) {
                    pluginEvent.type = PluginInput::Type::Button;
                    pluginEvent.code = event.key;
                    pluginEvent.down = event.type == InputEvent::MouseDown;
                    pluginEvent.x = event.x;
                    pluginEvent.y = event.y;
                    pluginEvents.push_back(pluginEvent);
                    continue;
                }
                if (grabKeyboard && (event.type == InputEvent::KeyDown || event.type == InputEvent::KeyUp ||
                                     event.type == InputEvent::KeyRepeat)) {
                    pluginEvent.type = PluginInput::Type::Key;
                    pluginEvent.code = event.key;
                    pluginEvent.down = event.type != InputEvent::KeyUp;
                    pluginEvent.repeat = event.type == InputEvent::KeyRepeat;
                    pluginEvents.push_back(pluginEvent);
                    continue;
                }
                if (grabKeyboard && event.type == InputEvent::Char) {
                    pluginEvent.type = PluginInput::Type::Text;
                    pluginEvent.code = event.key;
                    const int codepoint = event.key;
                    if (codepoint > 0 && codepoint <= 0x10FFFF &&
                        !(codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                        AppendUtf8(pluginEvent.text, static_cast<char32_t>(codepoint));
                        pluginEvents.push_back(pluginEvent);
                    }
                    continue;
                }
            }
            if (TakenByPlugin(event))
                continue;
            if (event.type == InputEvent::MouseDown && event.key == Mouse::Left &&
                (input.TextMode() || input.FreeCursor() || !input.Captured()))
                menuPress = true;
            if (input.TextMode()) {
                if ((event.type == InputEvent::MouseDown || event.type == InputEvent::MouseUp) &&
                    (event.key == Mouse::Left || event.key == Mouse::Right))
                    guiButtons.push_back(event);
                else if (event.type == InputEvent::MouseMove &&
                         (polledButtons.test(Mouse::Left) || polledButtons.test(Mouse::Right))) {
                    // Preserve the path across distinct slots, but suppress
                    // duplicate pointer positions emitted by some backends.
                    if (guiButtons.empty() || guiButtons.back().type != InputEvent::MouseMove ||
                        guiButtons.back().x != event.x || guiButtons.back().y != event.y)
                        guiButtons.push_back(event);
                }
                if (event.type == InputEvent::Char)
                    typed.push_back({true, event.key, false});
                else if (event.type == InputEvent::KeyDown || event.type == InputEvent::KeyRepeat)
                    typed.push_back({false, event.key, event.ctrl || event.command, event.shift, -1,
                                     event.type == InputEvent::KeyRepeat});
                if (event.type == InputEvent::MouseDown && event.key >= Mouse::Middle) {
                    if (event.key != Mouse::Middle)
                        typed.push_back({false, 0, event.ctrl, event.shift, event.key});
                    if (Matches(Action::MenuBack, Binding::MouseButton(event.key)))
                        typed.push_back({false, Key::Escape, false, false, event.key});
                } else if (event.type == InputEvent::KeyDown && event.key != Key::Escape &&
                           Matches(Action::MenuBack, Binding::KeyboardKey(event.key))) {
                    typed.push_back({false, Key::Escape, false, false});
                }
                // Fullscreen toggles from menus too; text never types this key.
                if (event.type == InputEvent::KeyDown && !rebinding &&
                    Matches(Action::Fullscreen, Binding::KeyboardKey(event.key)))
                    pressed.set(static_cast<size_t>(Action::Fullscreen));
                continue;
            }
            if (event.type == InputEvent::KeyDown) {
                if (event.key != Key::F3 && input.IsKeyDown(Key::F3))
                    continue;
                Dispatch(Binding::KeyboardKey(event.key), event.ctrl);
            } else if (event.type == InputEvent::MouseDown)
                Dispatch(Binding::MouseButton(event.key), event.ctrl);
            else if (event.type == InputEvent::PadDown)
                Dispatch(Binding::PadButton(event.key));
        }

        input.menuTap.store(menuPress, std::memory_order_relaxed);
        for (int button = 0; button < Input::kMouseButtonCount; button++)
            if (!input.IsMouseDown(button))
                polledButtons.reset(button);

        PollLookAndScroll();
        if (!blocked && !input.TextMode())
            pressed |= controlPressed | heldPressed;
        controlPressed.reset();
        heldPressed.reset();
    }

    bool InputManager::InjectedDown(Action action) const {
        if (!ActionAllowed(action, true) || (modFreeze && Freezable(action)))
            return false;
        if (controlled)
            return controlTick < controlUntil && controlActions.test(static_cast<size_t>(action));
        return holds[static_cast<size_t>(action)] > std::chrono::steady_clock::now();
    }

    std::optional<bool> InputManager::Commanded(Action action) const {
        if (!move)
            return std::nullopt;
        switch (action) {
        case Action::Forward:
            return move->axes.forward > 0.0f;
        case Action::Back:
            return move->axes.forward < 0.0f;
        case Action::Right:
            return move->axes.strafe > 0.0f;
        case Action::Left:
            return move->axes.strafe < 0.0f;
        case Action::Jump:
            return move->jump;
        case Action::Sneak:
            return move->sneak;
        case Action::Sprint:
            return move->sprint;
        default:
            return std::nullopt;
        }
    }

    MoveCommand InputManager::DeviceMove() const {
        if (blocked || (input.TextMode() && !screenMovement))
            return {};
        MoveCommand out;
        if (Device() == InputDevice::Touch && (input.TouchMoveX() != 0.0f || input.TouchMoveY() != 0.0f))
            out.axes = {input.TouchMoveX(), -input.TouchMoveY()};
        else if (Device() == InputDevice::Gamepad)
            out.axes = {PadMovementValue(Action::Right) - PadMovementValue(Action::Left),
                        PadMovementValue(Action::Forward) - PadMovementValue(Action::Back)};
        if (out.axes.strafe == 0.0f && out.axes.forward == 0.0f) {
            const auto value = [&](Action action) {
                return DeviceDown(action, false) ? 1.0f : 0.0f;
            };
            out.axes = {value(Action::Right) - value(Action::Left),
                        value(Action::Forward) - value(Action::Back)};
        }
        out.jump = DeviceDown(Action::Jump, true);
        out.sneak = DeviceDown(Action::Sneak, true);
        out.sprint = DeviceDown(Action::Sprint, true);
        return out;
    }

    bool InputManager::IsDown(Action action) const {
        if (Commanded(action))
            return IsDownUnfrozen(action);
        if (modFreeze && Freezable(action))
            return false;
        return IsDownUnfrozen(action);
    }

    bool InputManager::IsDownUnfrozen(Action action) const {
        return IsDownImpl(action, true);
    }

    namespace {
        bool WalkingAction(Action action) {
            return action == Action::Forward || action == Action::Back || action == Action::Left ||
                   action == Action::Right || action == Action::Jump || action == Action::Sprint;
        }
    }

    bool InputManager::ActionAllowed(Action action, bool applyServerLocks) const {
        if (blocked && action != Action::DebugScreen)
            return false;
        if (input.TextMode() && !(screenMovement && WalkingAction(action)))
            return false;
        if (!applyServerLocks || !locks)
            return true;
        const bool movementLocked = (locks & LockMovement) != 0;
        switch (action) {
        case Action::Forward:
            return !movementLocked && !(locks & LockForward);
        case Action::Back:
            return !movementLocked && !(locks & LockBack);
        case Action::Left:
            return !movementLocked && !(locks & LockLeft) && !(locks & LockStrafe);
        case Action::Right:
            return !movementLocked && !(locks & LockRight) && !(locks & LockStrafe);
        case Action::Jump:
            return !movementLocked && !(locks & LockJump);
        case Action::Sneak:
            return !(locks & LockSneak);
        default:
            return true;
        }
    }

    namespace {
        bool MovementAction(Action action) {
            return action == Action::Forward || action == Action::Back || action == Action::Left ||
                   action == Action::Right;
        }

        bool AnalogBinding(const Binding& binding) {
            return binding.device == Binding::Device::Gamepad && binding.code >= Pad::LeftStickUp &&
                   binding.code <= Pad::RightStickRight;
        }
    }

    float InputManager::PadMovementValue(Action action) const {
        const auto value = [&](const Binding& binding) -> float {
            if (!AnalogBinding(binding))
                return 0.f;
            switch (binding.code) {
            case Pad::LeftStickUp:
                return std::max(0.0f, -input.PadMoveY());
            case Pad::LeftStickDown:
                return std::max(0.0f, input.PadMoveY());
            case Pad::LeftStickLeft:
                return std::max(0.0f, -input.PadMoveX());
            case Pad::LeftStickRight:
                return std::max(0.0f, input.PadMoveX());
            case Pad::RightStickUp:
                return std::max(0.0f, -input.PadLookY());
            case Pad::RightStickDown:
                return std::max(0.0f, input.PadLookY());
            case Pad::RightStickLeft:
                return std::max(0.0f, -input.PadLookX());
            case Pad::RightStickRight:
                return std::max(0.0f, input.PadLookX());
            default:
                return 0.f;
            }
        };
        float result = value(options.GetPadKey(action));
        for (const auto& b : options.alternateKeys[static_cast<size_t>(action)])
            result = std::max(result, value(b));
        return result;
    }

    bool InputManager::IsDownImpl(Action action, bool applyServerLocks, bool includeAnalog) const {
        if (!ActionAllowed(action, applyServerLocks))
            return false;
        if (const auto wanted = Commanded(action))
            return *wanted;
        if (controlled)
            return controlTick < controlUntil && controlActions.test(static_cast<size_t>(action));
        if (holds[static_cast<size_t>(action)] > std::chrono::steady_clock::now())
            return true;
        return !Kept(action) && DeviceDown(action, includeAnalog);
    }

    bool InputManager::DeviceDown(Action action, bool includeAnalog) const {
        if (MovementAction(action) && includeAnalog && Device() == InputDevice::Gamepad &&
            PadMovementValue(action) > 0)
            return true;
        const auto down = [&](const Binding& key) {
            switch (key.device) {
            case Binding::Device::Gamepad:
                return !(MovementAction(action) && AnalogBinding(key)) && input.IsPadDown(key.code);
            case Binding::Device::Keyboard:
                return !grabKeyboard && input.IsKeyDown(key.code);
            case Binding::Device::Mouse:
                return !grabMouse && input.IsMouseDown(key.code) &&
                       polledButtons.test(key.code & Input::kMouseButtonMask);
            default:
                return false;
            }
        };
        return down(options.GetKey(action)) || down(options.GetPadKey(action)) ||
               std::ranges::any_of(options.alternateKeys[static_cast<size_t>(action)], down);
    }

    float InputManager::Axis(Action positive, Action negative) const {
        if (positive == Action::Forward && negative == Action::Back)
            return Movement(true).forward;
        if (positive == Action::Right && negative == Action::Left)
            return Movement(true).strafe;
        return (IsDown(positive) ? 1.0f : 0.0f) - (IsDown(negative) ? 1.0f : 0.0f);
    }

    float InputManager::AxisBeforeServerLocks(Action positive, Action negative) const {
        if (positive == Action::Forward && negative == Action::Back)
            return Movement(false).forward;
        if (positive == Action::Right && negative == Action::Left)
            return Movement(false).strafe;
        const auto down = [this](Action action) {
            return !(modFreeze && Freezable(action)) && IsDownImpl(action, false);
        };
        return (down(positive) ? 1.0f : 0.0f) - (down(negative) ? 1.0f : 0.0f);
    }

    MoveAxes InputManager::AnalogMovement(bool applyServerLocks) const {
        // A keyboard has no stick to report.
        if (move)
            return Device() == InputDevice::Mouse ? MoveAxes{} : Movement(applyServerLocks);
        if (modFreeze || controlled)
            return {};
        MoveAxes result;
        if (Device() == InputDevice::Gamepad) {
            const auto value = [&](Action action) {
                return ActionAllowed(action, applyServerLocks) && !Kept(action) ? PadMovementValue(action)
                                                                                : 0.0f;
            };
            result = {value(Action::Right) - value(Action::Left),
                      value(Action::Forward) - value(Action::Back)};
        } else if (Device() == InputDevice::Touch) {
            result = {input.TouchMoveX(), -input.TouchMoveY()};
            const auto allowed = [&](Action action) {
                const Binding& binding = options.GetKey(action);
                return ActionAllowed(action, applyServerLocks) &&
                       !(grabKeyboard && binding.device == Binding::Device::Keyboard) &&
                       !(grabMouse && binding.device == Binding::Device::Mouse);
            };
            if (!allowed(result.strafe < 0 ? Action::Left : Action::Right))
                result.strafe = 0;
            if (!allowed(result.forward < 0 ? Action::Back : Action::Forward))
                result.forward = 0;
        }
        const float length = std::hypot(result.strafe, result.forward);
        if (!std::isfinite(length))
            return {};
        if (length > 1) {
            result.strafe /= length;
            result.forward /= length;
        }
        return result;
    }

    MoveAxes InputManager::Movement(bool applyServerLocks) const {
        if (move) {
            const auto axis = [&](float amount, Action positive, Action negative) {
                return ActionAllowed(amount < 0 ? negative : positive, applyServerLocks) ? amount : 0.0f;
            };
            return {axis(move->axes.strafe, Action::Right, Action::Left),
                    axis(move->axes.forward, Action::Forward, Action::Back)};
        }
        const MoveAxes analog = AnalogMovement(applyServerLocks);
        if (analog.strafe != 0 || analog.forward != 0)
            return analog;
        const auto value = [&](Action action) {
            return !modFreeze && IsDownImpl(action, applyServerLocks, false) ? 1.0f : 0.0f;
        };
        return {value(Action::Right) - value(Action::Left), value(Action::Forward) - value(Action::Back)};
    }
}
