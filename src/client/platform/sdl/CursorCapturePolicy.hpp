#pragma once

namespace perlin::platform {
    constexpr bool WantsNativeCapture(bool requested, bool focused, bool minimized, bool text, bool touch,
                                      bool freeCursor, bool focusPause) {
        return requested && focused && !minimized && !text && !touch && !freeCursor && !focusPause;
    }

    constexpr bool RestoreAfterText(bool requested, bool focused, bool touch, bool freeCursor) {
        return requested && focused && !touch && !freeCursor;
    }
}
