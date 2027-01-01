#include "client/ui/WindowPaint.hpp"

#include <gtest/gtest.h>
#include <cstdint>

using namespace perlin;

namespace {
    Texture Filled(int width, int height, uint32_t rgba) {
        Texture t{.width = width, .height = height};
        for (int i = 0; i < width * height; ++i)
            for (const int shift : {24, 16, 8, 0})
                t.pixels.push_back(static_cast<unsigned char>(rgba >> shift));
        return t;
    }
    uint32_t At(const Texture& t, int x, int y) {
        const auto* p = &t.pixels[(static_cast<size_t>(y) * t.width + x) * 4];
        return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3];
    }
    void Set(Texture& t, int x, int y, uint32_t rgba) {
        for (int i = 0; i < 4; ++i)
            t.pixels[(static_cast<size_t>(y) * t.width + x) * 4 + i] =
                static_cast<unsigned char>(rgba >> (24 - 8 * i));
    }
    void AddSlot(Texture& t, int x, int y, int size) {
        for (int j = 0; j < size; ++j)
            for (int i = 0; i < size; ++i)
                Set(t, x + i, y + j,
                    i == size - 1 && j > 0   ? 0xFFFFFFFF
                    : j == size - 1 && i > 0 ? 0xFFFFFFFF
                    : i == 0 || j == 0       ? 0x373737FF
                                             : 0x8B8B8BFF);
    }

    TEST(WindowPaint, PutsThePanelAndTheSlotsOfAPackInPlace) {
        Texture window = Filled(176, 120, 0xC6C6C6FF);
        AddSlot(window, 20, 20, 18);
        AddSlot(window, 60, 20, 26);
        Set(window, 100, 50, 0xFF0000FF);
        const ui::SlicedPicture panel{.picture = Filled(16, 16, 0x10203040)};
        const ui::SlicedPicture slot{
            .picture = Filled(5, 5, 0xFFFFFF00), .width = 5, .height = 5, .margin = 1};
        Texture out;
        ASSERT_TRUE(ui::PaintWindow(window, panel, slot, out));
        EXPECT_EQ(At(out, 0, 0), 0x10203040u);
        EXPECT_EQ(At(out, 90, 80), 0x10203040u);
        EXPECT_EQ(At(out, 25, 25), 0x10203040u) << "a slot without colour shows the panel";
        EXPECT_EQ(At(out, 85, 45), 0x10203040u) << "also a big one";
        EXPECT_EQ(At(out, 100, 50), 0xFF0000FFu) << "other art stays";
    }

    TEST(WindowPaint, LeavesSmallPicturesAndPlainPacksAlone) {
        Texture out;
        const ui::SlicedPicture panel{.picture = Filled(16, 16, 0x10203040)};
        EXPECT_FALSE(ui::PaintWindow(Filled(20, 18, 0xC6C6C6FF), panel, {}, out));
        EXPECT_FALSE(ui::PaintWindow(Filled(176, 166, 0x202020FF), panel, {}, out));
        EXPECT_FALSE(ui::PaintWindow(Filled(176, 166, 0xC6C6C6FF), {}, {}, out));
    }
}
