#pragma once

namespace perlin::replay {
    // A mouse gesture belongs to the surface on which it began, not the surface
    // under the pointer later. Relative mouse mode may be acknowledged asynchronously.
    struct EditorCameraInput {
        struct Result {
            bool capture, look;
        };
        bool previousRight = false, held = false, requested = false;
        void Cancel() {
            held = requested = false;
        }
        Result Update(bool right, bool left, bool inViewport, bool blocked, bool latched, bool captured) {
            const bool pressed = right && !previousRight;
            previousRight = right;
            if (blocked || left || !right)
                held = false;
            else if (pressed)
                held = inViewport;
            const bool want = !blocked && !left && (held || latched);
            const bool look = want && requested && captured;
            requested = want;
            return {want, look};
        }
    };
}
