#include "client/systems/input/TouchControls.hpp"
#include "client/systems/hud/HotbarScale.hpp"

#include "client/systems/input/Input.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/input/TouchLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ranges>
#include <span>
#include <string_view>

namespace perlin {
    using namespace touchlayout;
    namespace {
        using Clock = std::chrono::steady_clock;

        // Touch deadlines follow real input time, including in menus without simulation ticks.
        constexpr auto kActionTapDuration = std::chrono::milliseconds(120);
        constexpr auto kMenuTapDuration = std::chrono::milliseconds(90);
        constexpr auto kMenuPressDelay = std::chrono::milliseconds(160);
        constexpr auto kScrollPointerRestoreDelay = std::chrono::milliseconds(120);
        constexpr auto kHoldAimGrace = std::chrono::milliseconds(150);
        constexpr auto kTapAimGrace = std::chrono::milliseconds(250);
        constexpr float kHotbarWidth = 182.0f;
        constexpr float kStickRadius = 0.14f;
        constexpr float kDeadZone = 0.22f;
        constexpr float kDirectionThreshold = 0.38f;
        constexpr float kSprintZone = 0.85f;
        // The rules of the game for a finger on the world. Until it turned the camera for this part of the width
        // of the screen it can still tap or hold. Sideways counts twice as much as up and down, as in the turn.
        constexpr float kTurnPath = 0.05f;
        constexpr float kPathSideways = 4.0f, kPathUpright = 2.0f;
        constexpr float kLongestTap = 0.25f; // seconds
        constexpr float kLookScale = 0.55f;
        constexpr float kTapSlop = 18.0f;
        constexpr float kScrollStep = 36.0f;
        constexpr int64_t kAimForever = INT64_MAX / 2;

        int64_t SteadyNowMs() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
                .count();
        }

        void SetFingerAim(Input& input, float x, float y, int width, int height) {
            input.SetTouchAim(x / static_cast<float>(std::max(1, width)),
                              y / static_cast<float>(std::max(1, height)), kAimForever);
        }

        void ApplyLookDelta(Input& input, const TouchState& state, float dx, float dy, Clock::time_point at) {
            const float scale = kLookScale * state.sensitivity, y = state.invertY ? -dy : dy;
            input.OnTouchLook(dx * scale, y * scale, at);
        }

        void DropTap(Input& input) {
            input.EndTouchAim(0);
            input.TakeTouchTaps();
        }

        constexpr const char* kButtonNames[] = {"jump", "sneak", "attack", "use", "sprint", "pause",
                                                "chat", "f5",    "f3",     "tab", "f1",     "inventory"};
    }

    bool TouchControls::Gameplay(const Input& input) const {
        return input.Captured() && !input.TextMode();
    }

    bool TouchControls::Editing() const {
        std::lock_guard lock(mutex);
        return editing;
    }

    bool TouchControls::TouchInteraction() const {
        std::lock_guard lock(mutex);
        return state.interaction != kCrosshairInteraction;
    }

    void TouchControls::SetSafeInsets(float left, float top, float right, float bottom) {
        std::lock_guard lock(mutex);
        if (left == insetLeft && top == insetTop && right == insetRight && bottom == insetBottom)
            return;
        insetLeft = left;
        insetTop = top;
        insetRight = right;
        insetBottom = bottom;
        if (width > 0 && height > 0)
            BuildLayout();
    }

    void TouchControls::SetViewport(int w, int h) {
        std::lock_guard lock(mutex);
        if (w == width && h == height)
            return;
        width = w;
        height = h;
        BuildLayout();
    }

    void TouchControls::SetPixelsPerInch(float pixels) {
        std::lock_guard lock(mutex);
        pixelsPerInch = pixels;
    }

    void TouchControls::SetState(const TouchState& s) {
        std::lock_guard lock(mutex);
        const bool relayout = s.hudScale != state.hudScale || s.hotbarScale != state.hotbarScale ||
                              s.scale != state.scale || s.dpad != state.dpad ||
                              s.interaction != state.interaction || s.dpadGap != state.dpadGap ||
                              s.debugButtons != state.debugButtons || s.cameraOnly != state.cameraOnly ||
                              s.leftHanded != state.leftHanded || s.area != state.area ||
                              s.keepsToArea != state.keepsToArea || (!editing && s.layout != state.layout);
        const bool startEditing = s.editing && !lastStateEditing && !editing;
        lastStateEditing = s.editing;
        const bool stopEditing = !s.editing && editing;
        if (startEditing || stopEditing)
            cancelPending = true;
        state = s;
        if (startEditing) {
            editing = true;
            editDone = false;
            editSelected = -1;
            editLayout = s.layout;
        } else if (!s.editing && editing) {
            editing = false;
        }
        if ((relayout || startEditing || stopEditing) && width > 0)
            BuildLayout();
    }

    bool TouchControls::TakeEditResult(std::map<std::string, TouchPlace>& out) {
        std::lock_guard lock(mutex);
        if (!editDone)
            return false;
        editDone = false;
        out = editLayout;
        return true;
    }

    TouchPlace TouchControls::Place(const char* name) const {
        const auto& source = editing ? editLayout : state.layout;
        const auto it = source.find(name);
        return it == source.end() ? TouchPlace{} : it->second;
    }

    void TouchControls::BuildLayout() {
        buttonsValid = false;
        const float shortAxis = static_cast<float>(std::min(width, height));
        const float screenWidth = static_cast<float>(width);
        const float screenHeight = static_cast<float>(height);
        const float controlScale = state.scale;
        const float areaX = state.area.x, areaY = state.area.y;
        const float areaW = state.area.w ? state.area.w : screenWidth;
        const float areaH = state.area.h ? state.area.h : screenHeight;
        const bool chosen = state.keepsToArea && state.area.w && state.area.h;
        const float edgeLeft = chosen ? areaX : insetLeft, edgeTop = chosen ? areaY : insetTop;
        const float edgeRight = chosen ? screenWidth - areaX - areaW : insetRight;
        const float edgeBottom = chosen ? screenHeight - areaY - areaH : insetBottom;
        // Shift default clusters together. Saved positions and the HUD hotbar
        // use full-frame coordinates, including in the touch layout editor.
        const auto defaultX = [&](float x) {
            const float mirrored = state.leftHanded ? screenWidth - x : x;
            return mirrored < screenWidth * 0.5f ? mirrored + edgeLeft : mirrored - edgeRight;
        };
        const float bottom = screenHeight - edgeBottom;
        layout = {};
        auto placeButton = [&](Button button, float cx, float cy, float r, Action action, Kind kind,
                               const char* label, bool system) {
            const TouchPlace saved = Place(kButtonNames[button]);
            Layout& bounds = layout[button];
            bounds.cx = saved.x >= 0.0f ? saved.x * screenWidth : cx;
            bounds.cy = saved.y >= 0.0f ? saved.y * screenHeight : cy;
            const float buttonScale = std::max(0.4f, saved.scale);
            bounds.r = r * controlScale * buttonScale;
            bounds.action = action;
            bounds.kind = kind;
            bounds.label = label;
            bounds.system = system;
            bounds.hidden = saved.hidden;
            bounds.visible = true;
            return buttonScale;
        };
        const TouchPlace stick = Place("stick");
        stickHidden = stick.hidden && !state.cameraOnly;
        if (state.dpad) {
            dpadCell = 0.105f * shortAxis * controlScale * std::max(0.4f, stick.scale);
            dpadPitch = dpadCell * (1.0f + std::clamp(state.dpadGap, 0.0f, 0.5f));
            stickR = dpadPitch * 1.5f;
            stickCX = stick.x >= 0.0f ? stick.x * screenWidth : defaultX(0.04f * shortAxis + stickR);
            stickCY = stick.y >= 0.0f ? stick.y * screenHeight : bottom - 0.04f * shortAxis - stickR;
        } else {
            stickR = kStickRadius * shortAxis * controlScale * std::max(0.4f, stick.scale);
            stickCX = stick.x >= 0.0f ? stick.x * screenWidth : defaultX(0.20f * shortAxis);
            stickCY = stick.y >= 0.0f ? stick.y * screenHeight : bottom - 0.20f * shortAxis;
        }

        const bool crosshair = state.interaction == kCrosshairInteraction;
        placeButton(Jump, defaultX(screenWidth - 0.14f * shortAxis),
                    crosshair ? bottom - 0.17f * shortAxis : bottom - 0.16f * shortAxis, 0.095f * shortAxis,
                    Action::Jump, Kind::Hold, "^", false);
        if (state.dpad) {
            placeButton(Sneak, stickCX, stickCY, 0.0f, Action::Sneak, Kind::SneakKey, "v", false);
            layout[Sneak].cx = stickCX;
            layout[Sneak].cy = stickCY;
            layout[Sneak].r = dpadCell * 0.5f;
            layout[Sneak].hidden = stickHidden;
        } else {
            placeButton(
                Sneak,
                defaultX(crosshair ? screenWidth - 0.36f * shortAxis : screenWidth - 0.14f * shortAxis),
                crosshair ? bottom - 0.13f * shortAxis : bottom - 0.40f * shortAxis, 0.07f * shortAxis,
                Action::Sneak, Kind::SneakKey, "v", false);
            placeButton(Sprint, defaultX(0.20f * shortAxis), bottom - 0.52f * shortAxis, 0.058f * shortAxis,
                        Action::Sprint, Kind::SprintToggle, ">>", false);
        }
        placeButton(Use, defaultX(screenWidth - 0.14f * shortAxis), bottom - 0.42f * shortAxis,
                    0.08f * shortAxis, Action::Use, Kind::Hold, "+", false);
        placeButton(Attack, defaultX(screenWidth - 0.36f * shortAxis), bottom - 0.36f * shortAxis,
                    0.085f * shortAxis, Action::Attack, Kind::Hold, "X", false);
        if (!crosshair) {
            layout[Use].visible = false;
            layout[Attack].visible = false;
            if (!state.dpad && Place(kButtonNames[Sneak]).x < 0.0f)
                layout[Sneak].cy = layout[Jump].cy - layout[Jump].r - layout[Sneak].r - 0.03f * shortAxis;
        }

        const float topScale = std::max(1.0f, std::floor(0.09f * shortAxis * controlScale / 18.0f));
        const float topRadius = 9.0f * topScale, pitch = 2.0f * topRadius + 2.0f * topScale;
        const float topY = edgeTop + topRadius + 0.02f * shortAxis;
        struct TopButton {
            Button button;
            Action action;
        };
        // Debug controls flank the three standard buttons.
        static constexpr TopButton topButtons[] = {
            {HideHud, Action::ToggleHud}, {Perspective, Action::CyclePerspective},
            {Chat, Action::Chat},         {Pause, Action::Pause},
            {Debug, Action::DebugScreen},
        };
        std::span<const TopButton> row = topButtons;
        if (!state.debugButtons)
            row = row.subspan(1, 3);
        const float midpoint = (static_cast<float>(row.size()) - 1.0f) * 0.5f;
        for (size_t index = 0; index < row.size(); ++index) {
            const auto [button, action] = row[index];
            const float centerX = screenWidth * 0.5f + (static_cast<float>(index) - midpoint) * pitch;
            const float scale = placeButton(button, centerX, topY, 0.0f, action, Kind::Tap, "", true);
            layout[button].r = topRadius * scale;
        }

        const float guiScale =
            state.hudScale > 0 ? state.hudScale : std::max(1.0f, std::floor(shortAxis / 240.0f));
        const float scale = guiScale * ui::HotbarScale(std::ceil(areaW / guiScale), state.hotbarScale);
        hotbarW = kHotbarWidth * scale;
        hotbarH = kHotbarHeight * scale;
        hotbarX = areaX + areaW * 0.5f - hotbarW * 0.5f;
        hotbarY = areaY + areaH - hotbarH;
        // A tenth hotbar slot. It overlaps the edge of the hotbar and grows away from it.
        const float slotScale = scale * std::max(0.4f, Place(kButtonNames[Inventory]).scale);
        const float slotRadius = kInventoryRadius * slotScale;
        placeButton(Inventory,
                    state.leftHanded ? hotbarX + scale - slotRadius : hotbarX + hotbarW - scale + slotRadius,
                    areaY + areaH - kHotbarHeight * 0.5f * slotScale, 0.0f, Action::Inventory, Kind::Tap,
                    "...", true);
        layout[Inventory].r = slotRadius;
        if (!editing)
            for (Layout& bounds : layout)
                if (bounds.hidden)
                    bounds.visible = false;
        if (state.cameraOnly && !editing) {
            for (int i = 0; i < ButtonCount; ++i)
                layout[i].visible =
                    i == Pause || ((i == Jump || i == Sneak || i == Sprint) && layout[i].r > 0);
            hotbarW = 0;
        }
    }

    EditorTool TouchControls::EditorHit(float x, float y) const {
        ToolBox boxes[kToolCount];
        ToolBoxes(width, height, boxes);
        for (int i = 0; i < kToolCount; i++)
            if (x >= boxes[i].x && x < boxes[i].x + boxes[i].w && y >= boxes[i].y &&
                y < boxes[i].y + boxes[i].h)
                return static_cast<EditorTool>(i);
        return EditorTool::None;
    }

    const char* TouchControls::SelectedName() const {
        if (editSelected == ButtonCount || (editSelected == Sneak && state.dpad))
            return "stick";
        return editSelected >= 0 && editSelected < ButtonCount ? kButtonNames[editSelected] : nullptr;
    }

    void TouchControls::EditorPress(EditorTool tool) {
        const char* name = SelectedName();
        if (tool == EditorTool::Shrink || tool == EditorTool::Enlarge) {
            if (!name)
                return;
            TouchPlace p = Place(name);
            constexpr float resizeStep = 1.12f;
            p.scale = std::clamp(p.scale * (tool == EditorTool::Enlarge ? resizeStep : 1.0f / resizeStep),
                                 0.4f, 2.5f);
            // The inventory button stays at the end of the hotbar until it is dragged.
            if (p.x < 0.0f && editSelected != Inventory) {
                const bool stick = std::string_view(name) == "stick";
                p.x = (stick ? stickCX : layout[editSelected].cx) / static_cast<float>(width);
                p.y = (stick ? stickCY : layout[editSelected].cy) / static_cast<float>(height);
            }
            editLayout[name] = p;
            BuildLayout();
        } else if (tool == EditorTool::ToggleVisibility) {
            if (!name)
                return;
            TouchPlace p = Place(name);
            p.hidden = !p.hidden;
            editLayout[name] = p;
            BuildLayout();
        } else if (tool == EditorTool::Reset) {
            editLayout.clear();
            editSelected = -1;
            BuildLayout();
        } else if (tool == EditorTool::Done) {
            editDone = true;
            editing = false;
            editSelected = -1;
            state.layout = editLayout;
            cancelPending = true;
            BuildLayout();
        }
    }

    bool TouchControls::InHotbar(float x, float y, int& slot) const {
        if (hotbarW <= 0)
            return false;
        const float margin = hotbarH * 0.3f;
        if (x < hotbarX || x >= hotbarX + hotbarW || y < hotbarY - margin)
            return false;
        constexpr float slotWidth = 20.0f;
        constexpr int lastSlot = static_cast<int>(Action::Hotbar9) - static_cast<int>(Action::Hotbar1);
        const float unit = hotbarW / kHotbarWidth * slotWidth;
        slot = std::clamp(static_cast<int>((x - hotbarX - hotbarW / kHotbarWidth) / unit), 0, lastSlot);
        return true;
    }

    bool TouchControls::OnSlotButton(float x, float y, int& slot) const {
        if (state.hudScale <= 0 || state.cameraOnly)
            return false;
        const float guiX = (x - state.area.x) / state.hudScale;
        const float guiY = (y - state.area.y) / state.hudScale;
        // The last one is drawn on top.
        for (const TouchSlotButton& button : state.slotButtons | std::views::reverse)
            if (guiX >= button.x && guiX < button.x + button.w && guiY >= button.y &&
                guiY < button.y + button.h) {
                slot = button.slot;
                return true;
            }
        return false;
    }

    bool TouchControls::OnButton(int index, float x, float y) const {
        const Layout& l = layout[index];
        const float dx = x - l.cx, dy = y - l.cy;
        const float r = l.r * 1.2f;
        return l.visible && dx * dx + dy * dy <= r * r;
    }

    int TouchControls::HitButton(float x, float y) const {
        int best = -1;
        float bestD = 1e30f;
        for (int i = 0; i < ButtonCount; i++) {
            const float dx = x - layout[i].cx, dy = y - layout[i].cy;
            const float d = dx * dx + dy * dy;
            if (OnButton(i, x, y) && d < bestD) {
                best = i;
                bestD = d;
            }
        }
        return best;
    }

    TouchControls::Finger* TouchControls::Find(int64_t id) {
        for (Finger& f : fingers)
            if (f.id == id)
                return &f;
        return nullptr;
    }

    // One finger turns the camera. Those that look around come before those that hold a button.
    const TouchControls::Finger* TouchControls::CameraFinger() const {
        const auto rank = [](const Finger& f) {
            if (f.role == Role::Look)
                return f.holding ? 3 : f.moved ? 5 : 4;
            if (f.role == Role::Button && (f.button == Attack || f.button == Use || f.button == Jump))
                return f.moved ? 2 : 1;
            return 0;
        };
        const auto best = std::ranges::max_element(fingers, {}, rank);
        return best != fingers.end() && rank(*best) > 0 ? &*best : nullptr;
    }

    void TouchControls::SlideButton(Input& input, Finger& finger, float x, float y) {
        if (finger.second >= 0 && HitButton(x, y) != finger.second) {
            ReleaseButton(input, finger.second);
            finger.second = -1;
        }
        if (layout[finger.button].system || OnButton(finger.button, x, y))
            return;
        if (state.dpad && finger.button == Sneak) {
            const float middle = dpadPitch * 0.5f;
            if (stickActive || !InPad(x, y) ||
                (std::fabs(x - stickCX) <= middle && std::fabs(y - stickCY) <= middle))
                return;
            ReleaseButton(input, finger.button);
            finger.role = Role::Stick;
            stickActive = true;
            UpdateDpad(input, x, y);
            return;
        }
        const int next = HitButton(x, y);
        if (next < 0 || layout[next].system || (state.dpad && next == Sneak) ||
            std::ranges::any_of(
                fingers,
                [&](const Finger& other) {
                    return other.role == Role::Button && (other.button == next || other.second == next);
                }))
            return;
        // Sneak only takes a press of its own.
        if (finger.keepsButton) {
            if (next == Sneak)
                return;
            finger.second = next;
        } else {
            ReleaseButton(input, finger.button);
            finger.button = next;
            if (next == Sneak) {
                finger.role = Role::None;
                return;
            }
        }
        PressButton(input, next);
    }

    void TouchControls::Erase(int64_t id) {
        fingers.erase(std::remove_if(fingers.begin(), fingers.end(),
                                     [&](const Finger& f) {
                                         return f.id == id;
                                     }),
                      fingers.end());
    }

    Binding TouchControls::PressAction(Input& input, Action action) {
        const Binding b = state.bindings[static_cast<size_t>(action)];
        if (b.device == Binding::Device::Keyboard)
            input.OnKeyDown(b.code);
        else if (b.device == Binding::Device::Mouse)
            input.OnMouseDown(b.code, false);
        return b;
    }

    void TouchControls::ReleaseBinding(Input& input, const Binding& b) {
        if (b.device == Binding::Device::Keyboard)
            input.OnKeyUp(b.code);
        else if (b.device == Binding::Device::Mouse)
            input.OnMouseUp(b.code, false);
    }

    void TouchControls::Tap(Input& input, Action action) {
        Binding b;
        if (action == Action::DebugScreen) {
            b = Binding::KeyboardKey(Key::F3);
            input.OnKeyDown(Key::F3);
        } else {
            b = PressAction(input, action);
        }
        if (b.device == Binding::Device::None)
            return;
        pendingReleases.push_back({b, Clock::now() + kActionTapDuration});
    }

    void TouchControls::FlushReleases(Input& input, bool all) {
        const auto now = Clock::now();
        for (size_t i = 0; i < pendingReleases.size();) {
            if (all || now >= pendingReleases[i].at) {
                ReleaseBinding(input, pendingReleases[i].binding);
                pendingReleases.erase(pendingReleases.begin() + static_cast<long>(i));
            } else {
                i++;
            }
        }
    }

    void TouchControls::PressButton(Input& input, int index) {
        const Layout& l = layout[index];
        switch (l.kind) {
        case Kind::SneakKey: {
            const bool momentary = state.flying || state.inWater || state.riding;
            if (momentary) {
                if (!sneakLatched)
                    pressedBinding[index] = PressAction(input, l.action);
                sneakMomentary = true;
                down[index] = true;
            } else {
                sneakLatched = !sneakLatched;
                if (sneakLatched)
                    pressedBinding[index] = PressAction(input, l.action);
                else
                    ReleaseBinding(input, pressedBinding[index]);
                down[index] = sneakLatched;
            }
            return;
        }
        case Kind::SprintToggle:
            sprintLatched = !sprintLatched;
            down[index] = sprintLatched;
            ApplyStick(input);
            return;
        case Kind::Tap:
            down[index] = true;
            Tap(input, l.action);
            return;
        case Kind::Hold:
            down[index] = true;
            pressedBinding[index] = PressAction(input, l.action);
            return;
        }
    }

    void TouchControls::ReleaseButton(Input& input, int index) {
        const Layout& l = layout[index];
        switch (l.kind) {
        case Kind::SneakKey:
            if (sneakMomentary) {
                sneakMomentary = false;
                if (!sneakLatched)
                    ReleaseBinding(input, pressedBinding[index]);
                down[index] = sneakLatched;
            }
            return;
        case Kind::SprintToggle:
            return;
        case Kind::Tap:
            down[index] = false;
            return;
        case Kind::Hold:
            down[index] = false;
            ReleaseBinding(input, pressedBinding[index]);
            return;
        }
    }

    void TouchControls::UpdateDpad(Input& input, float x, float y) {
        const float pitch = std::max(1.0f, dpadPitch);
        const int column = std::clamp(static_cast<int>(std::floor((x - stickCX) / pitch + 1.5f)), 0, 2);
        const int row = std::clamp(static_cast<int>(std::floor((y - stickCY) / pitch + 1.5f)), 0, 2);
        // Only the forward corners combine two directions. The bottom corners strafe.
        static constexpr int directions[3][3] = {
            {DpadForward | DpadLeft, DpadForward, DpadForward | DpadRight},
            {DpadLeft, 0, DpadRight},
            {DpadLeft, DpadBack, DpadRight},
        };
        const int direction = directions[row][column];
        const bool wasForward = (dpadDir & DpadForward) != 0;
        const bool forward = (direction & DpadForward) != 0;
        constexpr auto sprintTapWindow = std::chrono::milliseconds(450);
        if (forward && !wasForward)
            dpadSprint = Clock::now() - lastForwardTap < sprintTapWindow;
        if (!forward && wasForward) {
            lastForwardTap = Clock::now();
            dpadSprint = false;
            stickSprint = false;
        }
        dpadDir = direction;
        ApplyStick(input);
    }

    bool TouchControls::InPad(float x, float y) const {
        return std::fabs(x - stickCX) <= stickR && std::fabs(y - stickCY) <= stickR;
    }

    bool TouchControls::InStickArea(float x, float y) const {
        if (state.floatingStick) {
            const float middle = static_cast<float>(width) * 0.5f;
            return (x < middle) == (stickCX < middle);
        }
        const float dx = x - stickCX, dy = y - stickCY;
        return dx * dx + dy * dy <= stickR * stickR * 2.56f;
    }

    void TouchControls::MoveStick(Input& input, float x, float y) {
        knobX = x - stickX;
        knobY = y - stickY;
        const float radius = std::max(1.0f, stickR);
        const float length = std::sqrt(knobX * knobX + knobY * knobY);
        if (length > radius) {
            knobX *= radius / length;
            knobY *= radius / length;
        }
        ApplyStick(input);
    }

    void TouchControls::ApplyStick(Input& input) {
        bool want[StickKeyCount]{};
        input.SetTouchMove(0, 0);
        if (state.dpad) {
            want[KeyForward] = (dpadDir & DpadForward) != 0;
            want[KeyBack] = (dpadDir & DpadBack) != 0;
            want[KeyLeft] = (dpadDir & DpadLeft) != 0;
            want[KeyRight] = (dpadDir & DpadRight) != 0;
            want[KeySprint] = dpadSprint && want[KeyForward];
        } else if (stickActive) {
            const float radius = std::max(1.0f, stickR);
            const float nx = knobX / radius, ny = knobY / radius;
            const float len = std::sqrt(nx * nx + ny * ny);
            if (len > kDeadZone) {
                const float magnitude = (std::min(len, 1.0f) - kDeadZone) / (1.0f - kDeadZone);
                input.SetTouchMove(nx * magnitude / len, ny * magnitude / len);
                want[KeyForward] = ny < -kDirectionThreshold;
                want[KeyBack] = ny > kDirectionThreshold;
                want[KeyLeft] = nx < -kDirectionThreshold;
                want[KeyRight] = nx > kDirectionThreshold;
                if (state.autoSprint && len >= kSprintZone && ny < -0.5f)
                    stickSprint = true;
                want[KeySprint] = stickSprint && want[KeyForward];
            }
            if (!want[KeyForward])
                stickSprint = false;
        }
        want[KeySprint] = want[KeySprint] || sprintLatched;
        static constexpr Action kActions[StickKeyCount] = {Action::Forward, Action::Back, Action::Left,
                                                           Action::Right, Action::Sprint};
        for (int i = 0; i < StickKeyCount; i++) {
            if (want[i] == stickHeld[i])
                continue;
            stickHeld[i] = want[i];
            if (want[i])
                stickBinding[i] = PressAction(input, kActions[i]);
            else
                ReleaseBinding(input, stickBinding[i]);
        }
    }

    void TouchControls::EndAim(Input& input, bool tap) {
        Finger* f = aimFinger >= 0 ? Find(aimFinger) : nullptr;
        if (f) {
            if (f->holding) {
                input.SetTouchHold(false);
                input.EndTouchAim(SteadyNowMs() + kHoldAimGrace.count());
            } else if (tap) {
                input.AddTouchTap();
                input.EndTouchAim(SteadyNowMs() + kTapAimGrace.count());
            } else {
                input.EndTouchAim(0);
            }
            f->aim = false;
            f->holding = false;
        } else {
            input.SetTouchHold(false);
            input.EndTouchAim(0);
        }
        aimFinger = -1;
    }

    void TouchControls::SyncMode(Input& input) {
        // An event can arrive between changing capture and the next Update.
        // Release the old controls before assigning that event to the new mode.
        const bool gameplay = Gameplay(input);
        if (cancelPending || wasGameplay != gameplay) {
            DropTap(input);
            ReleaseAll(input);
            wasGameplay = gameplay;
            cancelPending = false;
        }
    }

    void TouchControls::ReleaseAll(Input& input) {
        aimFinger = -1;
        input.SetTouchHold(false);
        if (pendingPointerUp > 0) {
            pendingPointerUp = 0;
            input.OnMouseUp(Mouse::Left, false);
        }
        FlushReleases(input, true);
        stickActive = false;
        knobX = knobY = 0.0f;
        dpadDir = 0;
        dpadSprint = false;
        stickSprint = false;
        lastForwardTap = {};
        sprintLatched = false;
        down[Sprint] = false;
        ApplyStick(input);
        for (int i = 0; i < ButtonCount; i++)
            if (down[i] && layout[i].kind == Kind::Hold)
                ReleaseButton(input, i);
        for (Finger& f : fingers)
            if (f.role == Role::Pointer && !f.scrolling && !f.pressPending)
                input.OnMouseUp(Mouse::Left, false);
        if (sneakLatched || sneakMomentary) {
            ReleaseBinding(input, pressedBinding[Sneak]);
            sneakLatched = sneakMomentary = false;
            down[Sneak] = false;
        }
        down.fill(false);
        fingers.clear();
    }

    void TouchControls::Cancel(Input& input) {
        std::lock_guard lock(mutex);
        DropTap(input);
        ReleaseAll(input);
    }

    void TouchControls::HandOver(Input& input) {
        std::lock_guard lock(mutex);
        if (aimFinger >= 0 || !input.TouchTapped())
            input.EndTouchAim(0);
        ReleaseAll(input);
    }

    bool TouchControls::Touched() const {
        std::lock_guard lock(mutex);
        return !fingers.empty();
    }

    void TouchControls::FingerDown(Input& input, int64_t id, float x, float y) {
        std::lock_guard lock(mutex);
        SyncMode(input);
        Finger f;
        f.id = id;
        f.startX = f.lastX = x;
        f.startY = f.lastY = y;
        if (editing) {
            const EditorTool tool = EditorHit(x, y);
            if (tool != EditorTool::None) {
                f.role = Role::EditorButton;
                f.button = static_cast<int>(tool);
                EditorPress(tool);
            } else {
                int hit = HitButton(x, y);
                if (hit == Sneak && state.dpad)
                    hit = -1;
                const float dx = x - stickCX, dy = y - stickCY;
                if (hit >= 0) {
                    editSelected = hit;
                    f.role = Role::Drag;
                    f.grabX = layout[hit].cx - x;
                    f.grabY = layout[hit].cy - y;
                } else if (std::fabs(dx) <= stickR * 1.1f && std::fabs(dy) <= stickR * 1.1f) {
                    editSelected = ButtonCount;
                    f.role = Role::Drag;
                    f.grabX = stickCX - x;
                    f.grabY = stickCY - y;
                } else {
                    editSelected = -1;
                }
            }
            fingers.push_back(f);
            return;
        }
        if (!wasGameplay) {
            const bool havePointer = std::ranges::any_of(fingers, [](const Finger& o) {
                return o.role == Role::Pointer;
            });
            if (!havePointer) {
                // A quick tap keeps its press for one frame. A new gesture must
                // start released, or Input will discard its down as a duplicate.
                if (pendingPointerUp) {
                    pendingPointerUp = 0;
                    input.OnMouseUp(Mouse::Left, false);
                }
                f.role = Role::Pointer;
                f.pressPending = true;
                f.downAt = Clock::now();
                input.OnMouseMove(x, y);
            } else {
                f.role = Role::Scroll;
            }
            fingers.push_back(f);
            return;
        }
        int slot = 0;
        const int hit = HitButton(x, y);
        if (hit >= 0) {
            f.role = Role::Button;
            f.button = hit;
            f.keepsButton = hit == Attack || hit == Use;
            PressButton(input, hit);
        } else if (InHotbar(x, y, slot) || OnSlotButton(x, y, slot)) {
            Tap(input, static_cast<Action>(static_cast<int>(Action::Hotbar1) + slot));
            f.role = Role::None;
        } else if (stickHidden) {
            f.role = Role::Look;
        } else if (state.dpad && !stickActive && InPad(x, y)) {
            f.role = Role::Stick;
            stickActive = true;
            UpdateDpad(input, x, y);
        } else if (!state.dpad && !stickActive && InStickArea(x, y)) {
            f.role = Role::Stick;
            stickActive = true;
            stickX = state.floatingStick ? x : stickCX;
            stickY = state.floatingStick ? y : stickCY;
            MoveStick(input, x, y);
        } else {
            f.role = Role::Look;
        }
        if (f.role == Role::Look && state.interaction != kCrosshairInteraction && aimFinger < 0) {
            f.aim = true;
            f.downAt = Clock::now();
            aimFinger = id;
            SetFingerAim(input, x, y, width, height);
        }
        fingers.push_back(f);
    }

    void TouchControls::Scroll(Input& input, float dy) {
        scrollAccum += dy;
        while (scrollAccum >= kScrollStep) {
            input.OnMouseWheel(1.0f, false);
            scrollAccum -= kScrollStep;
        }
        while (scrollAccum <= -kScrollStep) {
            input.OnMouseWheel(-1.0f, false);
            scrollAccum += kScrollStep;
        }
    }

    void TouchControls::FingerMove(Input& input, int64_t id, float x, float y, float dx, float dy,
                                   Clock::time_point at) {
        std::lock_guard lock(mutex);
        SyncMode(input);
        Finger* f = Find(id);
        if (!f)
            return;
        const bool wasMoved = f->moved;
        const float fromStartX = x - f->startX, fromStartY = y - f->startY;
        if (f->aim) {
            f->path += std::hypot(kPathSideways * dx, kPathUpright * dy);
            f->moved = f->path >= kTurnPath * static_cast<float>(width);
        } else if (fromStartX * fromStartX + fromStartY * fromStartY > kTapSlop * kTapSlop) {
            f->moved = true;
        }
        f->lastX = x;
        f->lastY = y;
        switch (f->role) {
        case Role::Pointer:
            if (!f->scrolling && f->moved && f->pressPending &&
                std::fabs(fromStartY) > std::fabs(fromStartX) * 1.2f) {
                f->scrolling = true;
                f->pressPending = false;
                f->pointerParked = true;
                f->restoreAt = Clock::now() + kScrollPointerRestoreDelay;
                scrollAccum = 0.0f;
                constexpr float offscreen = -10000.0f;
                input.OnMouseMove(offscreen, offscreen);
            } else if (!f->scrolling && f->moved && f->pressPending) {
                f->pressPending = false;
                input.OnMouseMove(f->startX, f->startY);
                input.OnMouseDown(Mouse::Left, false);
            }
            if (f->scrolling) {
                Scroll(input, wasMoved ? dy : fromStartY);
                if (f->pointerParked && Clock::now() >= f->restoreAt) {
                    f->pointerParked = false;
                    input.OnMouseMove(x, y);
                }
            } else {
                input.OnMouseMove(x, y);
            }
            break;
        case Role::Scroll:
            Scroll(input, dy);
            break;
        case Role::Stick: {
            if (state.dpad) {
                UpdateDpad(input, x, y);
                break;
            }
            MoveStick(input, x, y);
            break;
        }
        case Role::Button:
            if (CameraFinger() == f)
                ApplyLookDelta(input, state, dx, dy, at);
            SlideButton(input, *f, x, y);
            break;
        case Role::Look:
            // The camera turns from the first movement, also while the finger breaks a block.
            if (f->aim)
                SetFingerAim(input, x, y, width, height);
            if (CameraFinger() == f)
                ApplyLookDelta(input, state, dx, dy, at);
            break;
        case Role::Drag: {
            if (editSelected < 0)
                break;
            const char* name = SelectedName();
            TouchPlace p = editLayout.contains(name) ? editLayout[name] : TouchPlace{};
            p.x = std::clamp((x + f->grabX) / static_cast<float>(width), 0.02f, 0.98f);
            p.y = std::clamp((y + f->grabY) / static_cast<float>(height), 0.03f, 0.97f);
            editLayout[name] = p;
            BuildLayout();
            break;
        }
        default:
            break;
        }
    }

    void TouchControls::FingerUp(Input& input, int64_t id, float x, float y) {
        std::lock_guard lock(mutex);
        SyncMode(input);
        Finger* f = Find(id);
        if (!f)
            return;
        switch (f->role) {
        case Role::Pointer:
            input.OnMouseMove(x, y);
            if (f->pressPending) {
                input.OnMouseDown(Mouse::Left, false);
                pendingPointerUp = 1;
                pointerUpAt = Clock::now() + kMenuTapDuration;
            } else if (!f->scrolling) {
                input.OnMouseUp(Mouse::Left, false);
            }
            break;
        case Role::Stick:
            stickActive = false;
            knobX = knobY = 0.0f;
            if (state.dpad && (dpadDir & DpadForward))
                lastForwardTap = Clock::now();
            dpadDir = 0;
            dpadSprint = false;
            stickSprint = false;
            sprintLatched = false;
            down[Sprint] = false;
            ApplyStick(input);
            break;
        case Role::Button:
            ReleaseButton(input, f->button);
            if (f->second >= 0)
                ReleaseButton(input, f->second);
            break;
        case Role::Look:
            if (f->aim && aimFinger == id)
                EndAim(input, !f->moved && std::chrono::duration<float>(Clock::now() - f->downAt).count() <
                                               std::min(kLongestTap, state.holdDelay));
            break;
        default:
            break;
        }
        Erase(id);
    }

    void TouchControls::Update(Input& input) {
        std::lock_guard lock(mutex);
        SyncMode(input);
        FlushReleases(input, false);
        if (editing)
            return;
        const bool gameplay = wasGameplay;
        if (gameplay && aimFinger >= 0) {
            if (Finger* f = Find(aimFinger);
                f && f->aim && !f->holding && !f->moved &&
                Clock::now() - f->downAt >=
                    std::chrono::milliseconds(static_cast<int>(state.holdDelay * 1000.0f))) {
                f->holding = true;
                input.SetTouchHold(true);
            }
        }
        if (pendingPointerUp > 0 && Clock::now() >= pointerUpAt) {
            pendingPointerUp = 0;
            if (!std::ranges::any_of(fingers, [](const Finger& o) {
                    return o.role == Role::Pointer && !o.pressPending;
                }))
                input.OnMouseUp(Mouse::Left, false);
        }
        if (!gameplay) {
            const auto now = Clock::now();
            for (Finger& f : fingers) {
                if (f.role == Role::Pointer && f.pressPending && !f.moved &&
                    now - f.downAt >= kMenuPressDelay) {
                    f.pressPending = false;
                    input.OnMouseDown(Mouse::Left, false);
                }
            }
            for (Finger& f : fingers)
                if (f.role == Role::Pointer && f.pointerParked && now >= f.restoreAt) {
                    f.pointerParked = false;
                    input.OnMouseMove(f.lastX, f.lastY);
                }
        }
    }

}
