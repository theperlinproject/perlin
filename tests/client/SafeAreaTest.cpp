#include "client/screen/screens/pause/SafeAreaPage.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/input/Input.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>

namespace perlin {
    using screen::safe_area::Page;
    using screen::safe_area::Set;
    using screen::safe_area::Value;
    namespace rows = screen::safe_area;

    TEST(SafeArea, LeavesTheSameRoomOnBothSides) {
        SafeArea area;
        EXPECT_EQ(area.In(2000, 1000), (UiArea{0, 0, 2000, 1000}));
        area.width = 0.9f;
        area.height = 0.8f;
        EXPECT_EQ(area.In(2000, 1000), (UiArea{100, 100, 1800, 800}));
        // The position moves it by at most the room there is.
        area.right = 0.1f;
        area.down = -0.2f;
        EXPECT_EQ(area.In(2000, 1000), (UiArea{200, 0, 1800, 800}));
    }

    TEST(SafeArea, TakesTheEdgesOfTheDevice) {
        const auto phone = SafeArea::FromEdges(141, 0, 141, 63, 2556, 1179);
        const UiArea area = phone.In(2556, 1179);
        EXPECT_NEAR(area.x, 141, 1);
        EXPECT_NEAR(area.w, 2556 - 2 * 141, 2);
        EXPECT_NEAR(area.h, 1179 - 2 * 63, 2);
        EXPECT_EQ(SafeArea::FromEdges(0, 0, 0, 0, 1280, 720), SafeArea{});
    }

    TEST(SafeArea, RepairsValuesFromAFile) {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto checked = SafeArea{nan, -4, 7, nan, true}.Checked();
        EXPECT_EQ(checked.width, 1);
        EXPECT_EQ(checked.height, SafeArea::kLeast);
        EXPECT_EQ(checked.right, 0);
        EXPECT_EQ(checked.down, 0);
        EXPECT_TRUE(checked.chosen);
    }

    TEST(SafeArea, SlidersGoThereAndBack) {
        SafeArea area;
        Set(area, rows::Both, 0.5f);
        EXPECT_NEAR(area.width, 0.9f, 1e-5f);
        EXPECT_EQ(area.width, area.height);
        EXPECT_NEAR(Value(area, rows::Right), 0.5f, 1e-5f) << "the middle is no shift";
        Set(area, rows::Right, 1);
        EXPECT_NEAR(area.right, 0.1f, 1e-5f);
        EXPECT_NEAR(Value(area, rows::Right), 1, 1e-4f);
        Set(area, rows::Width, 0.75f);
        EXPECT_EQ(area.right, 0) << "a new size starts from the middle again";
        EXPECT_NEAR(Value(area, rows::Width), 0.75f, 1e-5f);
        EXPECT_NEAR(Value(area, rows::Height), 0.5f, 1e-5f);
    }

    TEST(SafeArea, ThePageMarksTheCornersAndFitsSmallWindows) {
        SafeArea area;
        area.width = 0.9f;
        for (const auto& [w, h] : {std::pair{640, 295}, {427, 240}, {320, 180}}) {
            const Page page(w, h);
            const auto doc = page.Draw(area);
            const auto find = [&](std::string_view src) {
                return std::ranges::find(doc.scene.nodes, src, &ui::SceneNode::src);
            };
            const auto corner = find("textures/ui/photo_corner_tl");
            ASSERT_NE(corner, doc.scene.nodes.end());
            EXPECT_NEAR(corner->x, 0.05f * static_cast<float>(w), 1);
            const auto ok = std::ranges::find(doc.scene.nodes, Page::kConfirm, &ui::SceneNode::id);
            ASSERT_NE(ok, doc.scene.nodes.end());
            EXPECT_LE(ok->y + ok->h, static_cast<float>(h)) << w << "x" << h;
            const auto slider = std::ranges::find(doc.scene.nodes, "safe_area_1", &ui::SceneNode::id);
            ASSERT_NE(slider, doc.scene.nodes.end());
            EXPECT_EQ(page.RowAt(slider->x + 5, slider->y + 5), rows::Width);
            EXPECT_NEAR(page.ValueAt(slider->x + slider->knob + 4), 0.5f, 0.01f);
        }
    }

    TEST(SafeArea, ThePointerCountsFromTheInterface) {
        Input input;
        input.SetAreaCorner(100, 50);
        input.OnMouseMove(130, 60);
        EXPECT_EQ(input.MouseX(), 30);
        EXPECT_EQ(input.MouseY(), 10);
        EXPECT_EQ(input.WindowMouseX(), 130);
        input.MoveMouseInArea(5, 6);
        EXPECT_EQ(input.WindowMouseX(), 105);
        EXPECT_EQ(input.MouseY(), 6);
    }

    TEST(SafeArea, TheChoiceReplacesTheEdgesOfTheDevice) {
        Input input;
        input.SetSafeInsets({10, 20, 30, 40});
        input.SetChosenInsets(Input::Insets{1, 2, 3, 4});
        EXPECT_EQ(input.SafeInsets().left, 1);
        EXPECT_EQ(input.DeviceInsets().left, 10);
        input.SetChosenInsets(std::nullopt);
        EXPECT_EQ(input.SafeInsets().bottom, 40);
    }
}
