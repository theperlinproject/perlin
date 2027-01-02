#include "client/systems/config/FullscreenResolution.hpp"
#include "client/systems/config/Options.hpp"
#include <gtest/gtest.h>
#include <limits>
#include <random>

TEST(FullscreenResolution, Defaults) {
    using namespace perlin::display;
    const perlin::Options defaults;
    EXPECT_FALSE(defaults.jumpTilt);
    EXPECT_EQ(defaults.fullscreenMode, FullscreenMode{});
    EXPECT_EQ(defaults.renderResolution, 100);
    EXPECT_TRUE(CanSelectMode("windows"));
    EXPECT_TRUE(CanSelectMode("x11"));
    EXPECT_TRUE(CanSelectMode("cocoa"));
    EXPECT_TRUE(CanSelectMode("wayland"));
    EXPECT_FALSE(CanSelectMode("dummy"));
    EXPECT_FALSE(CanSelectMode("offscreen"));
    EXPECT_FALSE(CanSelectMode(""));
}

TEST(FullscreenResolution, ConvertsDisplayModes) {
    using namespace perlin::display;
    EXPECT_EQ(FromDisplayMode(1920, 1080, 1.0, 144.0), (FullscreenMode{1920, 1080, 144000}));
    EXPECT_EQ(FromDisplayMode(1920, 1080, 2.0, 60.0), (FullscreenMode{3840, 2160, 60000}));
    EXPECT_EQ(FromDisplayMode(1920, 1080, 1.0, 60000.0 / 1001), (FullscreenMode{1920, 1080, 59940}));
    EXPECT_EQ(FromDisplayMode(1920, 1080, 1.0, 0.0), (FullscreenMode{1920, 1080, 0}));
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (double d : {0., -1., nan, std::numeric_limits<double>::infinity()})
        EXPECT_FALSE(FromDisplayMode(1920, 1080, d, 60.).Valid());
    EXPECT_FALSE(FromDisplayMode(-1, 1080, 1., 60.).Valid());
    EXPECT_FALSE(FromDisplayMode(1920, 0, 1., 60.).Valid());
    EXPECT_FALSE(FromDisplayMode(1920, 1080, 100., 60.).Valid());
    EXPECT_FALSE(FromDisplayMode(1920, 1080, 1., nan).Valid());
    EXPECT_FALSE(FromDisplayMode(1920, 1080, 1., -1.).Valid());
    EXPECT_EQ(Normalize({1920, 1080, -1}), FullscreenMode{});
    EXPECT_EQ(Normalize({1920, 1080, 1000001}), FullscreenMode{});
    EXPECT_EQ(ModeLabel({1920, 1080, 144000}), "1920x1080 @ 144 Hz");
    EXPECT_EQ(ModeLabel({1920, 1080, 59940}), "1920x1080 @ 59.94 Hz");
    EXPECT_EQ(ModeLabel({1920, 1080, 0}), "1920x1080");
    EXPECT_EQ(ModeLabel({}), "Current");
}

TEST(FullscreenResolution, SelectsModes) {
    using namespace perlin::display;
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    FullscreenModes unsupported;
    EXPECT_TRUE(unsupported.modes.empty());
    EXPECT_EQ(unsupported.FromSlider(1), FullscreenMode{});
    EXPECT_EQ(SelectionLabel(unsupported, {}), "Current");
    FullscreenModes modes{{1920, 1080, 144000},
                          {{1920, 1080, 144000},
                           {800, 600, 60000},
                           {1920, 1080, 60000},
                           {800, 600, 60000},
                           {},
                           {0, 1080, 60000}}};
    modes.Canonicalize();
    EXPECT_EQ(modes.modes.size(), 3);
    EXPECT_EQ(modes.At(1), (FullscreenMode{800, 600, 60000}));
    EXPECT_EQ(modes.At(2), (FullscreenMode{1920, 1080, 60000}));
    EXPECT_EQ(modes.At(3), (FullscreenMode{1920, 1080, 144000}));
    EXPECT_EQ(modes.FromSlider(0), FullscreenMode{});
    EXPECT_EQ(modes.FromSlider(-1), FullscreenMode{});
    EXPECT_EQ(modes.FromSlider(2), modes.At(3));
    EXPECT_EQ(modes.FromSlider(static_cast<float>(nan)), FullscreenMode{});
    EXPECT_EQ(modes.Index({3840, 2160, 120000}), 0);
    EXPECT_EQ(modes.Index({1920, 1080, 60000}), 2);
    EXPECT_EQ(modes.Index({1920, 1080, 144000}), 3);
    EXPECT_EQ(modes.Index({1920, 1080, 120000}), 0);
    EXPECT_EQ(modes.Index({1920, 1200, 60000}), 0);
    EXPECT_EQ(modes.Index({2560, 1080, 60000}), 0);
    EXPECT_EQ(modes.Index({1920, 1080, -1}), 0);
    EXPECT_EQ(modes.Index({}), 0);
    EXPECT_EQ(unsupported.Index({1920, 1080, 60000}), 0);
    // Lookup is exact and does not depend on sorting or unique entries.
    FullscreenModes unordered{{}, {{1920, 1080, 144000}, {800, 600, 60000}, {1920, 1080, 144000}}};
    EXPECT_EQ(unordered.Index({1920, 1080, 144000}), 1);
    EXPECT_EQ(unordered.Index({800, 600, 60000}), 2);
    EXPECT_EQ(SelectionLabel(modes, {}), "Current (1920x1080 @ 144 Hz)");
    EXPECT_EQ(SelectionLabel(modes, {3840, 2160, 120000}), SelectionLabel(modes, {}));
}

TEST(FullscreenResolution, OrderDoesNotMatter) {
    using namespace perlin::display;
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
        EXPECT_TRUE(std::is_sorted(trial.modes.begin(), trial.modes.end()));
        EXPECT_EQ(std::adjacent_find(trial.modes.begin(), trial.modes.end()), trial.modes.end());
        const auto saved = trial.modes[rng() % trial.modes.size()];
        const auto index = trial.Index(saved);
        std::shuffle(trial.modes.begin(), trial.modes.end(), rng);
        trial.Canonicalize();
        EXPECT_EQ(trial.Index(saved), index);
        EXPECT_EQ(trial.FromSlider(trial.Fraction(saved)), saved);
        for (size_t i = 0; i <= trial.modes.size(); ++i)
            EXPECT_EQ(trial.FromSlider(trial.Fraction(trial.At(i))), trial.At(i));
    }
}
