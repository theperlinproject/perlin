#include "client/systems/config/FullscreenResolution.hpp"
#include "client/systems/config/Options.hpp"
#include <cstdio>
#include <limits>
#include <random>

int main() {
    using namespace perlin::display;
    int checks = 0, failures = 0;
#define CHECK(...)                                                                                           \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(__VA_ARGS__)) {                                                                                \
            ++failures;                                                                                      \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #__VA_ARGS__);                                   \
        }                                                                                                    \
    } while (false)
    const perlin::Options defaults;
    CHECK(!defaults.jumpTilt);
    CHECK(defaults.fullscreenMode == FullscreenMode{});
    CHECK(defaults.renderResolution == 100);
    CHECK(CanSelectNativeMode("windows") && CanSelectNativeMode("x11") && CanSelectNativeMode("cocoa"));
    CHECK(!CanSelectNativeMode("wayland") && !CanSelectNativeMode("dummy") &&
          !CanSelectNativeMode("offscreen") && !CanSelectNativeMode(""));
    CHECK(FromDisplayMode(1920, 1080, 1.0, 144.0) == FullscreenMode{1920, 1080, 144000});
    CHECK(FromDisplayMode(1920, 1080, 2.0, 60.0) == FullscreenMode{3840, 2160, 60000});
    CHECK(FromDisplayMode(1920, 1080, 1.0, 60000.0 / 1001) == FullscreenMode{1920, 1080, 59940});
    CHECK(FromDisplayMode(1920, 1080, 1.0, 0.0) == FullscreenMode{1920, 1080, 0});
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (double d : {0., -1., nan, std::numeric_limits<double>::infinity()})
        CHECK(!FromDisplayMode(1920, 1080, d, 60.).Valid());
    CHECK(!FromDisplayMode(-1, 1080, 1., 60.).Valid());
    CHECK(!FromDisplayMode(1920, 0, 1., 60.).Valid());
    CHECK(!FromDisplayMode(1920, 1080, 100., 60.).Valid());
    CHECK(!FromDisplayMode(1920, 1080, 1., nan).Valid());
    CHECK(!FromDisplayMode(1920, 1080, 1., -1.).Valid());
    CHECK(Normalize({1920, 1080, -1}) == FullscreenMode{});
    CHECK(Normalize({1920, 1080, 1000001}) == FullscreenMode{});
    CHECK(ModeLabel({1920, 1080, 144000}) == "1920x1080 @ 144 Hz");
    CHECK(ModeLabel({1920, 1080, 59940}) == "1920x1080 @ 59.94 Hz");
    CHECK(ModeLabel({1920, 1080, 0}) == "1920x1080");
    CHECK(ModeLabel({}) == "Current");
    FullscreenModes unsupported;
    CHECK(unsupported.modes.empty() && unsupported.FromSlider(1) == FullscreenMode{});
    CHECK(SelectionLabel(unsupported, {}) == "Current");
    FullscreenModes modes{{1920, 1080, 144000},
                          {{1920, 1080, 144000},
                           {800, 600, 60000},
                           {1920, 1080, 60000},
                           {800, 600, 60000},
                           {},
                           {0, 1080, 60000}}};
    modes.Canonicalize();
    CHECK(modes.modes.size() == 3);
    CHECK(modes.At(1) == FullscreenMode{800, 600, 60000});
    CHECK(modes.At(2) == FullscreenMode{1920, 1080, 60000});
    CHECK(modes.At(3) == FullscreenMode{1920, 1080, 144000});
    CHECK(modes.FromSlider(0) == FullscreenMode{});
    CHECK(modes.FromSlider(-1) == FullscreenMode{});
    CHECK(modes.FromSlider(2) == modes.At(3));
    CHECK(modes.FromSlider(static_cast<float>(nan)) == FullscreenMode{});
    CHECK(modes.Index({3840, 2160, 120000}) == 0);
    CHECK(modes.Index({1920, 1080, 60000}) == 2);
    CHECK(modes.Index({1920, 1080, 144000}) == 3);
    CHECK(modes.Index({1920, 1080, 120000}) == 0);
    CHECK(modes.Index({1920, 1200, 60000}) == 0);
    CHECK(modes.Index({2560, 1080, 60000}) == 0);
    CHECK(modes.Index({1920, 1080, -1}) == 0);
    CHECK(modes.Index({}) == 0);
    CHECK(unsupported.Index({1920, 1080, 60000}) == 0);
    // Lookup is exact and does not depend on sorting or unique entries.
    FullscreenModes unordered{{}, {{1920, 1080, 144000}, {800, 600, 60000}, {1920, 1080, 144000}}};
    CHECK(unordered.Index({1920, 1080, 144000}) == 1);
    CHECK(unordered.Index({800, 600, 60000}) == 2);
    CHECK(SelectionLabel(modes, {}) == "Current (1920x1080 @ 144 Hz)");
    CHECK(SelectionLabel(modes, {3840, 2160, 120000}) == SelectionLabel(modes, {}));
    // Reordered enumeration and duplicate formats must preserve the saved mode.
    std::mt19937 rng(2259);
    for (int run = 0; run < 1000; ++run) {
        FullscreenModes trial;
        const int count = 1 + static_cast<int>(rng() % 128);
        for (int i = 0; i < count; ++i) {
            trial.modes.push_back({640 + 16 * static_cast<int>(rng() % 300),
                                   480 + 16 * static_cast<int>(rng() % 180),
                                   60000 + 1000 * static_cast<int>(rng() % 180)});
            if ((rng() & 1) != 0)
                trial.modes.push_back(trial.modes.back());
        }
        trial.Canonicalize();
        CHECK(std::is_sorted(trial.modes.begin(), trial.modes.end()));
        CHECK(std::adjacent_find(trial.modes.begin(), trial.modes.end()) == trial.modes.end());
        const auto saved = trial.modes[rng() % trial.modes.size()];
        const auto index = trial.Index(saved);
        std::shuffle(trial.modes.begin(), trial.modes.end(), rng);
        trial.Canonicalize();
        CHECK(trial.Index(saved) == index);
        CHECK(trial.FromSlider(trial.Fraction(saved)) == saved);
        for (size_t i = 0; i <= trial.modes.size(); ++i)
            CHECK(trial.FromSlider(trial.Fraction(trial.At(i))) == trial.At(i));
    }
    std::printf("fullscreen_resolution_selftest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
