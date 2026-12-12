#include "client/platform/sdl/UwpInputPolicy.hpp"
#include <cstdio>
int main() {
    using namespace perlin::uwp;
    int failures = 0;
    auto check = [&](bool pass, const char* message) {
        if (!pass) {
            std::fprintf(stderr, "%s\n", message);
            ++failures;
        }
    };
    for (int r = 0; r < 2; ++r)
        for (int a = 0; a < 2; ++a)
            for (int t = 0; t < 2; ++t)
                for (int u = 0; u < 2; ++u)
                    check(WantsRelative(r, a, t, u) == (r && a && !t && !u), "relative policy mismatch");
    check(!LogicalCaptured(true, false, false, false, true), "failed mouse capture must stay uncaptured");
    check(LogicalCaptured(true, false, true, false, true), "gamepad independent of physical capture");
    check(LogicalCaptured(true, true, false, false, true), "mouse capture succeeds");
    check(!LogicalCaptured(true, true, true, true, false), "inactive app must release input");
    check(LogicalCaptured(false, false, false, true, true), "active touch mode remains captured");
    check(!LogicalCaptured(false, true, false, false, true), "explicit release clears capture");
    check(PixelCoordinate(640, 1280, 3840) == 1920, "4K horizontal mapping");
    check(PixelCoordinate(360, 720, 1440) == 720, "1440p vertical mapping");
    check(PixelCoordinate(10, 0, 2160) == 10, "invalid logical size");
    check(PointerSpeed(1, 2160) == 3 * PointerSpeed(1, 720), "controller speed scales by display extent");
    if (!failures)
        std::puts("UWP capture, focus, coordinate and controller policy: passed");
    return failures != 0;
}
