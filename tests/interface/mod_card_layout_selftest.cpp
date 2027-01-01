#include "client/ui/ModCardLayout.hpp"
#include "client/screen/screens/pause/ModPanel.hpp"

#include <gtest/gtest.h>
#include <cstddef>
#include <cstdlib>

namespace {

    void CheckHeaderBounds() {
        constexpr float left = 7;
        for (int width = 0; width <= 1500; ++width) {
            for (int badgeWidth : {0, 1, 10, 30, 100, 300, 10000}) {
                const auto header = perlin::ui::PlaceModHeader(left, static_cast<float>(width),
                                                               static_cast<float>(badgeWidth));
                EXPECT_EQ(header.titleX, left);
                EXPECT_GE(header.titleW, 0);
                EXPECT_GE(header.badgeW, 0);
                EXPECT_LE(header.titleX + header.titleW, header.badgeX);
                EXPECT_LE(header.badgeX + header.badgeW, left + width);
            }
        }
    }

    TEST(ModCardLayout, DefaultIcon) {
        constexpr auto icon = perlin::ui::DefaultModIcon();
        constexpr int side = 16, channels = 4;
        static_assert(icon.size() == side * side * channels);
        int whitePixels = 0;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const int pixel = (y * side + x) * channels;
                const int opposite = (side * side - 1) * channels - pixel;
                for (int channel = 0; channel < channels; ++channel)
                    EXPECT_EQ(icon[pixel + channel], icon[opposite + channel]);
                const bool white = icon[pixel] == 255 && icon[pixel + 1] == 255;
                whitePixels += white;
                const bool barRow = (y >= 3 && y <= 4) || (y >= 7 && y <= 8) || (y >= 11 && y <= 12);
                EXPECT_EQ(white, (x >= 3 && x <= 12 && barRow));
                EXPECT_EQ(icon[pixel + 2], 255);
                EXPECT_EQ(icon[pixel + 3], 255);
            }
        }
        EXPECT_EQ(whitePixels, 60);
    }
}

TEST(ModCardLayout, CardsFitEveryWidth) {
    CheckHeaderBounds();
    using namespace perlin::screen::mod_panel;
    for (int w = 320; w <= 1500; w++) {
        Layout layout(w, w * 9 / 16);
        EXPECT_LT(layout.body + 27 + 18, layout.bottom);
        EXPECT_LT(layout.Filter(2).x + layout.Filter(2).w, layout.right);
        EXPECT_LE(layout.Category(2).x + layout.Category(2).w, layout.end);
        const auto orders = layout.Orders(20);
        EXPECT_LE(orders.y + orders.h, layout.bottom);
        EXPECT_GE(orders.y, layout.SortBox().y + 8);
        EXPECT_LE(layout.Category(0).y + 20, layout.body);
        EXPECT_LE(layout.SwitchBox().y + 20, layout.Category(0).y);
        for (int i = 1; i < 4; i++)
            EXPECT_LT(layout.Action(i - 1).x + layout.Action(i - 1).w, layout.Action(i).x);
        EXPECT_LT(layout.Action(0).x + layout.Action(0).w, layout.RemoveButton().x);
        EXPECT_LT(layout.RemoveButton().x + layout.RemoveButton().w, layout.Action(1).x);
    }
}

TEST(ModCardLayout, CardsAreSorted) {
    using namespace perlin::screen::mod_panel;
    EXPECT_TRUE(Before(0, true, false, false, true, "z", "a"));
    EXPECT_TRUE(Before(1, false, true, false, true, "z", "a"));
    EXPECT_TRUE(Before(2, false, true, true, false, "z", "a"));
    EXPECT_TRUE(Before(3, false, true, false, true, "a", "z"));
}

TEST(ModCardLayout, ButtonsNeedASecondClick) {
    using namespace perlin::screen::mod_panel;
    State state;
    const auto reload = Layout(640, 360).Action(2);
    EXPECT_FALSE(state.ButtonClick(reload, "a", true, true));
    EXPECT_FALSE(state.ButtonClick(reload, "b", false, false));
    EXPECT_FALSE(state.ButtonClick(reload, "a", true, true));
    EXPECT_TRUE(state.ButtonClick(reload, "a", false, false));
    EXPECT_FALSE(state.ButtonClick(reload, "a", false, false));
    state.popup = Approve;
    state.target = "old";
    state.dropdown = 2;
    state.drag = 1;
    state.Select(Details);
    EXPECT_EQ(state.popup, None);
    EXPECT_TRUE(state.target.empty());
    EXPECT_LT(state.dropdown, 0);
    EXPECT_LT(state.drag, 0);
}
