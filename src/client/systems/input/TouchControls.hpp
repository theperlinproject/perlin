#pragma once
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/bindings/TouchState.hpp"
#include "client/systems/input/TouchLayout.hpp"
#include "client/systems/input/TouchAtlas.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace perlin::ui {
    class McFont;
}

namespace perlin {
    class Input;
    class RenderContext;
    struct UiVertex;

    class TouchControls {
    public:
        enum Button {
            Jump,
            Sneak,
            Attack,
            Use,
            Sprint,
            Pause,
            Chat,
            Perspective,
            Debug,
            Players,
            HideHud,
            Inventory,
            ButtonCount
        };

        void SetSafeInsets(float left, float top, float right, float bottom);
        void SetViewport(int width, int height);
        // Of the screen, for what has the size of a finger.
        void SetPixelsPerInch(float pixels);
        void SetState(const TouchState& state);
        void FingerDown(Input& input, int64_t id, float x, float y);
        void FingerMove(Input& input, int64_t id, float x, float y, float dx, float dy,
                        std::chrono::steady_clock::time_point at = std::chrono::steady_clock::now());
        void FingerUp(Input& input, int64_t id, float x, float y);
        void Cancel(Input& input);
        // Another device takes over. A tap that ended before still counts.
        void HandOver(Input& input);
        bool Touched() const;
        void Update(Input& input);
        void Draw(RenderContext& renderer, bool visible);
        bool Gameplay(const Input& input) const;
        bool TakeEditResult(std::map<std::string, TouchPlace>& out);
        bool Editing() const;
        bool TouchInteraction() const;

    private:
        static constexpr int kCrosshairInteraction = 1;
        static constexpr float kHotbarHeight = 22.0f;
        static constexpr float kInventoryRadius = 10.0f;

        enum StickKey { KeyForward, KeyBack, KeyLeft, KeyRight, KeySprint, StickKeyCount };
        enum DpadDirection { DpadForward = 1, DpadBack = 2, DpadLeft = 4, DpadRight = 8 };

        enum class Role { None, Stick, Button, Look, Pointer, Scroll, Drag, EditorButton };

        struct Finger {
            int64_t id = 0;
            Role role = Role::None;
            int button = -1;
            // Attack and use stay down for the whole touch, with the button that the finger slid to.
            bool keepsButton = false;
            int second = -1;
            float startX = 0, startY = 0, lastX = 0, lastY = 0;
            bool moved = false;
            bool scrolling = false;
            std::chrono::steady_clock::time_point restoreAt;
            bool pointerParked = false;
            bool pressPending = false;
            float grabX = 0, grabY = 0;
            bool aim = false;
            bool holding = false;
            float path = 0; // how far it turned the camera, see kTurnPath
            std::chrono::steady_clock::time_point downAt;
        };

        enum class Kind { Hold, Tap, SneakKey, SprintToggle };

        struct Layout {
            float cx = 0, cy = 0, r = 0;
            Action action = Action::Count;
            Kind kind = Kind::Hold;
            const char* label = "";
            bool system = false;
            bool hidden = false;
            bool visible = false;
        };

        struct Sprite {
            uint32_t id = 0;
            int w = 0, h = 0;
            touchlayout::TouchAtlas::Region region;
            int nextTry = 0;
            int tries = 0;
        };

        void BuildLayout();
        void LoadSprites(RenderContext& renderer);
        void ReleaseSprites(RenderContext& renderer);
        void SyncLabels(RenderContext& renderer, const ui::McFont& font, std::vector<UiVertex>& text);
        TouchPlace Place(const char* name) const;
        touchlayout::EditorTool EditorHit(float x, float y) const;
        void EditorPress(touchlayout::EditorTool tool);
        const char* SelectedName() const;
        void FlushReleases(Input& input, bool all);
        bool OnButton(int index, float x, float y) const;
        int HitButton(float x, float y) const;
        void PressButton(Input& input, int index);
        void ReleaseButton(Input& input, int index);
        Binding PressAction(Input& input, Action action);
        static void ReleaseBinding(Input& input, const Binding& binding);
        void Tap(Input& input, Action action);
        bool InPad(float x, float y) const;
        bool InStickArea(float x, float y) const;
        void MoveStick(Input& input, float x, float y);
        void ApplyStick(Input& input);
        void SyncMode(Input& input);
        void ReleaseAll(Input& input);
        bool InHotbar(float x, float y, int& slot) const;
        bool OnSlotButton(float x, float y, int& slot) const;
        Finger* Find(int64_t id);
        const Finger* CameraFinger() const;
        void SlideButton(Input& input, Finger& finger, float x, float y);
        void Erase(int64_t id);
        void Scroll(Input& input, float dy);

        mutable std::mutex mutex;
        float insetLeft = 0, insetTop = 0, insetRight = 0, insetBottom = 0;
        int width = 0, height = 0;
        float pixelsPerInch = 326;
        // The ring around the finger. It fades in and out.
        struct Ring {
            float x = 0, y = 0, shown = 0;
            std::chrono::steady_clock::time_point drawn{};
        } ring;
        TouchState state;
        std::array<Layout, ButtonCount> layout{};
        std::array<bool, ButtonCount> down{};
        std::vector<Finger> fingers;
        float hotbarX = 0, hotbarY = 0, hotbarW = 0, hotbarH = 0;

        bool stickActive = false;
        float stickX = 0, stickY = 0, knobX = 0, knobY = 0;
        bool stickHeld[StickKeyCount]{};
        Binding stickBinding[StickKeyCount];
        bool sneakLatched = false, sneakMomentary = false;
        bool sprintLatched = false;
        bool wasGameplay = false;
        bool editing = false;
        bool editDone = false;
        bool cancelPending = false;
        int editSelected = -1;
        std::map<std::string, TouchPlace> editLayout;
        float stickCX = 0, stickCY = 0, stickR = 0;
        struct PendingRelease {
            Binding binding;
            std::chrono::steady_clock::time_point at;
        };
        std::vector<PendingRelease> pendingReleases;
        float scrollAccum = 0.0f;

        std::array<Binding, ButtonCount> pressedBinding{};

        std::vector<Sprite> sprites;
        uint64_t spriteGeneration = 0;
        uint32_t discTexture = 0, topTexture = 0, guiTexture = 0, guiSheetFull = 0;
        int guiSheetW = 256, guiSheetH = 256;
        int topW = 18, topH = 18;
        float dpadCell = 0, dpadPitch = 0;
        bool stickHidden = false;
        bool lastStateEditing = false;
        int64_t aimFinger = -1;
        int pendingPointerUp = 0;
        std::chrono::steady_clock::time_point pointerUpAt;
        void EndAim(Input& input, bool tap);
        int dpadDir = 0;
        std::chrono::steady_clock::time_point lastForwardTap{};
        bool dpadSprint = false;
        bool stickSprint = false;
        void UpdateDpad(Input& input, float x, float y);
        // The corner of the font atlas that holds the labels.
        struct LabelTexture {
            uint32_t handle = 0, version = 0, revision = 0;
            int width = 0, height = 0;
        };
        LabelTexture labels;

        struct ButtonVisuals {
            std::array<bool, ButtonCount> pressed;
            int direction;
            bool stick, flying, inWater, riding, themed, javaFont;
            float opacity;
            uint32_t disc, fontVersion, fontRevision;
            bool buttonsHidden;
            bool operator==(const ButtonVisuals&) const = default;
        };
        struct ButtonDraw {
            uint32_t mesh, texture;
        };
        ButtonVisuals renderedButtons{};
        bool buttonsValid = false;
        RenderContext* buttonOwner = nullptr;
        std::vector<ButtonDraw> buttonDraws;
        size_t drawsBelowStick = 0;
    };
}
