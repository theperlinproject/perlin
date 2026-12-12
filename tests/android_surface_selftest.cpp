#include "client/platform/sdl/AndroidSurfaceState.hpp"
#include <cstdio>

using perlin::platform::AndroidSurfaceState;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                                        \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

int main() {
    AndroidSurfaceState state;
    int firstWindow = 1, secondWindow = 2, prepared = 0;
    auto prepare = [&] {
        if (!state.Ready())
            ++prepared;
    };
    CHECK(!state.Ready());
    AndroidSurfaceState delayed;
    delayed.Initialize(nullptr);
    for (int i = 0; i < 250; ++i)
        CHECK(!delayed.Publish(nullptr, prepare) && !delayed.Ready());
    CHECK(delayed.Publish(&firstWindow, [] {}) && delayed.Ready());
    CHECK(delayed.Window() == &firstWindow && delayed.TakeChanged());
    state.Initialize(&firstWindow);
    CHECK(state.Ready() && state.Window() == &firstWindow && !state.TakeChanged());
    CHECK(!state.Publish(&firstWindow, prepare));
    state.OnBackground();
    CHECK(!state.Ready());
    CHECK(!state.Publish(&firstWindow, prepare));
    CHECK(!state.Publish(nullptr, prepare));
    CHECK(!state.Ready() && !state.TakeChanged());
    state.OnForeground();
    CHECK(!state.Ready() && !state.Publish(nullptr, prepare));
    CHECK(state.Publish(&firstWindow, prepare));
    CHECK(state.Ready() && state.Window() == &firstWindow && state.TakeChanged());
    CHECK(!state.TakeChanged() && prepared == 1);
    CHECK(state.Publish(&secondWindow, prepare));
    CHECK(state.Ready() && state.Window() == &secondWindow && state.TakeChanged());
    CHECK(prepared == 2);
    CHECK(!state.Publish(nullptr, prepare) && !state.Ready());
    CHECK(state.Publish(&secondWindow, prepare) && state.Ready() && state.TakeChanged());
    for (int i = 0; i < 10000; ++i) {
        state.OnBackground();
        CHECK(!state.Publish(&secondWindow, prepare) && !state.Ready());
        state.OnForeground();
        CHECK(!state.Publish(nullptr, prepare) && !state.Ready());
        CHECK(state.Publish(&secondWindow, prepare) && state.Ready());
        CHECK(state.TakeChanged() && !state.TakeChanged());
    }
    CHECK(prepared == 10003);
    std::puts("android_surface_selftest ok (10000 suspend/resume cycles)");
}
