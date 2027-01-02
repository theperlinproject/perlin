#include "client/systems/text/McFont.hpp"

#include "../support/TempDirectory.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
    TEST(FontCache, GlyphUpdates) {
        perlin::ui::McFont font;
        const auto initialRevision = font.Revision();
        int x = -1, y = -1, width = -1, height = -1;
        EXPECT_TRUE(font.DirtySince(initialRevision, x, y, width, height));
        EXPECT_EQ(width, 0);
        EXPECT_EQ(height, 0);

        // A 16 x 16 page of 8-pixel glyphs fills a shelf from the bottom of the atlas.
        const std::vector<uint8_t> pixels(128 * 128 * 4, 255);
        font.AddGlyphPage(0xe0, pixels, 128, 128);
        font.Get(0xe000);
        font.Get(0xe001);
        font.Get(0xe000);
        EXPECT_EQ(font.Revision(), initialRevision + 2);
        EXPECT_TRUE(font.DirtySince(initialRevision, x, y, width, height));
        EXPECT_EQ(x, 0);
        EXPECT_EQ(y, font.AtlasHeight() - 8);
        EXPECT_EQ(width, 17);
        EXPECT_EQ(height, 8);

        for (uint32_t codePoint = 0xe002; codePoint <= 0xe0ff; ++codePoint)
            font.Get(codePoint);
        EXPECT_TRUE(font.DirtySince(initialRevision, x, y, width, height));

        // The next insertion evicts the oldest dirty rectangles. A stale texture needs a full upload.
        font.AddGlyphPage(0xe1, pixels, 128, 128);
        font.Get(0xe100);
        EXPECT_FALSE(font.DirtySince(initialRevision, x, y, width, height));
        EXPECT_TRUE(font.DirtySince(font.Revision() - 1, x, y, width, height));
        EXPECT_EQ(width, 8);
        EXPECT_EQ(height, 8);
    }

    TEST(FontCache, UpdatesLeaveOutTheSpaceBetweenCellsAndPages) {
        const perlin::test::TempDirectory sandbox;
        const auto file = sandbox.Path() / "glyphs.hex";
        std::ofstream(file) << "4E00:" << std::string(32, 'F') << "\n4E01:" << std::string(32, 'F') << '\n';
        perlin::ui::McFont font;
        ASSERT_TRUE(font.LoadUnihexFile(file.string()));
        font.AddGlyphPage(0xe0, std::vector<uint8_t>(128 * 128 * 4, 255), 128, 128);
        const auto synced = font.Revision();
        font.Get(0xe000);
        font.Get(0x4e00);
        font.Get(0x4e01);

        const auto areas = font.DirtyAreas(synced);
        ASSERT_TRUE(areas);
        const auto& [cells, page] = *areas;
        EXPECT_EQ(cells.y, 128);
        EXPECT_EQ(cells.w, 32);
        EXPECT_EQ(cells.h, 16);
        EXPECT_EQ(page.y, font.AtlasHeight() - 8);
        EXPECT_EQ(page.w, 8);
        EXPECT_EQ(page.h, 8);
        int x, y, width, height;
        EXPECT_TRUE(font.DirtySince(synced, x, y, width, height));
        EXPECT_EQ(y, 128);
        EXPECT_EQ(height, font.AtlasHeight() - 128);
        EXPECT_EQ(width, 32);
    }
}

class FontCacheTest : public testing::Test {
protected:
    FontCacheTest() {
        font.UseBuiltin();
    }
    perlin::ui::McFont& font = perlin::ui::McFont::Instance();
};

TEST_F(FontCacheTest, WidthsFollowInheritedStylesAndMetrics) {
    const std::string rich = "prefix\nName \xc2\xa7"
                             "rplain";
    const std::string_view row(rich.data() + 7, rich.size() - 7);
    EXPECT_EQ(font.Width(row, 1.0f, true), font.Width("\xc2\xa7"
                                                      "l" +
                                                      std::string(row)))
        << "inherited font width or zero-copy row differs";
    EXPECT_EQ(font.Width(row), font.Width(std::string(row)));
    const std::string label = "Player: \uE000";
    const float original = font.Width(label);
    EXPECT_EQ(font.Width(label, 2), original * 2);
    EXPECT_GT(font.Width(label, 1, true), original);
    perlin::ui::McFont::SetJavaMetrics(true);
    float javaWidth = 0;
    for (size_t i = 0; i < label.size();) {
        uint32_t cp;
        ASSERT_TRUE(perlin::ui::McFont::Next(label, i, cp));
        javaWidth += font.Advance(cp);
    }
    EXPECT_EQ(font.Width(label), javaWidth);
    perlin::ui::McFont::SetJavaMetrics(false);
    EXPECT_EQ(font.Width(label), original);
}

TEST_F(FontCacheTest, IconsKeepTheirPixels) {
    const std::string label = "Player: \uE000";
    font.Width(label);
    std::vector<uint8_t> detailed(1024 * 1024 * 4, 0);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            const size_t offset = (static_cast<size_t>(y) * 1024 + x) * 4;
            detailed[offset] = static_cast<uint8_t>(x * 3);
            detailed[offset + 1] = static_cast<uint8_t>(y * 3);
            detailed[offset + 2] = 173;
            detailed[offset + 3] = (x % 4 == 1 && y % 4 == 1) ? 255 : 0;
        }
    font.AddGlyphPage(0xe0, detailed, 1024, 1024);
    EXPECT_EQ(font.Width(label), font.Width("Player: ") + 62)
        << "stale width after resource pack glyph change";
    const auto icon = font.Get(0xe000);
    // Drawn like the whole 64-pixel cell at left 0 and top -29, without its blank border.
    EXPECT_EQ(icon.width, 61) << "private-use icon metrics differ from native scan and build rules";
    EXPECT_EQ(icon.height, 61);
    EXPECT_EQ(icon.top, -28);
    EXPECT_EQ(icon.left, 1);
    EXPECT_EQ(icon.advance, 62);
    EXPECT_TRUE(icon.colored);
    const int ax = std::lround(icon.u0 * font.AtlasWidth());
    const int ay = std::lround(icon.v0 * font.AtlasHeight());
    EXPECT_EQ(std::lround((icon.u1 - icon.u0) * font.AtlasWidth()), 61);
    EXPECT_EQ(std::lround((icon.v1 - icon.v0) * font.AtlasHeight()), 61);
    for (int y = 0; y < 61; y++)
        for (int x = 0; x < 61; x++)
            for (int c = 0; c < 4; c++)
                ASSERT_EQ(font.Atlas()[((static_cast<size_t>(ay + y) * font.AtlasWidth()) + ax + x) * 4 + c],
                          detailed[(static_cast<size_t>(y + 1) * 1024 + x + 1) * 4 + c])
                    << "icon pixel " << x << "," << y;
    EXPECT_EQ(font.Width("§m§0§0"), 0) << "color-code metadata was decoded as an icon";
    font.AddGlyphPage(0xf9, detailed, 1024, 1024);
    const auto outsidePrivateIcons = font.Get(0xf900);
    EXPECT_EQ(outsidePrivateIcons.width, 8) << "ordinary unicode glyph incorrectly used private-use sizing";
    EXPECT_EQ(outsidePrivateIcons.height, 8);
    EXPECT_FALSE(outsidePrivateIcons.colored);
    EXPECT_EQ(outsidePrivateIcons.advance, 8.625f);
}

TEST_F(FontCacheTest, UnihexFilesAndUnload) {
    const int fallbackWidth = font.Get('?').width;
    std::vector<uint8_t> page(256 * 256 * 4, 255);
    font.AddGlyphPage(0xe0, page, 256, 256);
    EXPECT_EQ(font.Get(0xe000).width, 16);
    const perlin::test::TempDirectory sandbox;
    const auto file = sandbox.Path() / "glyphs.hex";
    std::ofstream(file) << "4E00:" << std::string(32, 'F') << '\n';
    const auto invalid = sandbox.Path() / "invalid.hex";
    std::ofstream(invalid) << "invalid:" << std::string(32, 'f') << '\n'
                           << "4E01:" << std::string(31, 'F') << '\n'
                           << "4E02:" << std::string(63, 'F') << "Z\n";
    EXPECT_FALSE(font.LoadUnihexFile(invalid.string()));
    EXPECT_TRUE(font.LoadUnihexFile(file.string()));
    EXPECT_TRUE(font.HasUnihex());
    EXPECT_EQ(font.Get(0x4e00).width, 4);
    EXPECT_FALSE(font.LoadUnihexFile(invalid.string()));
    EXPECT_TRUE(font.HasUnihex());
    EXPECT_EQ(font.Get(0x4e00).width, 4);
    const auto mixed = sandbox.Path() / "mixed.hex";
    std::ofstream(mixed, std::ios::binary) << "4E01:" << std::string(32, '0') << '\n'
                                           << "4e01:" << std::string(64, 'f') << "  \r\n"
                                           << "4e00:" << std::string(32, 'f') << '\n';
    EXPECT_TRUE(font.LoadUnihexFile(mixed.string()));
    EXPECT_EQ(font.Get(0x4e01).width, 8);
    EXPECT_EQ(font.Get(0x4e00).width, 4);
    font.UnloadLevelResources();
    font.UnloadLevelResources();
    EXPECT_TRUE(font.Builtin());
    EXPECT_FALSE(font.HasUnihex());
    EXPECT_FALSE(font.HasVanillaSheets());
    EXPECT_EQ(font.TtfCount(), 0);
    EXPECT_EQ(font.Get(0xe000).width, fallbackWidth);
    EXPECT_TRUE(font.LoadUnihexFile(file.string()));
    EXPECT_TRUE(font.HasUnihex());
}

TEST_F(FontCacheTest, SmallIconsInLargePagesDoNotFillTheAtlas) {
    // 40 x 20 pixels in cells of 128, as on the pages that servers send.
    constexpr int side = 2048, cell = side / 16;
    std::vector<uint8_t> page(static_cast<size_t>(side) * side * 4, 0);
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++)
            if (x % cell < 40 && y % cell >= 50 && y % cell < 70)
                std::fill_n(&page[(static_cast<size_t>(y) * side + x) * 4], 4, uint8_t{255});
    for (uint32_t number = 0xe0; number < 0xe4; number++)
        font.AddGlyphPage(number, page, side, side);
    for (uint32_t cp = 0xe000; cp < 0xe400; cp++) {
        const auto& icon = font.Get(cp);
        ASSERT_TRUE(icon.colored) << "icon " << cp - 0xe000 << " is drawn as a question mark";
        ASSERT_EQ(icon.top, -11);
        ASSERT_EQ(icon.height, 20);
    }
}

TEST_F(FontCacheTest, APictureStartsAgainOnlyAfterNewLetters) {
    const perlin::test::TempDirectory sandbox;
    const auto file = sandbox.Path() / "glyphs.hex";
    std::ofstream(file) << "4E00:" << std::string(32, 'F') << '\n';
    ASSERT_TRUE(font.LoadUnihexFile(file.string()));
    font.SetOrigin("here");
    EXPECT_TRUE(font.Holds("here"));
    EXPECT_FALSE(font.Holds("elsewhere"));
    EXPECT_FALSE(font.Holds(""));
    const auto serial = font.AtlasSerial();
    ASSERT_TRUE(font.LoadUnihexFile(file.string()));
    EXPECT_EQ(font.AtlasSerial(), serial);
    EXPECT_FALSE(font.Holds("here")) << "another load is another font";
    font.Get(0x4e00);
    ASSERT_TRUE(font.LoadUnihexFile(file.string()));
    EXPECT_NE(font.AtlasSerial(), serial);

    font.SetOrigin("here");
    std::vector<uint8_t> page(256 * 256 * 4, 255);
    font.AddGlyphPage(0xe0, page, 256, 256);
    EXPECT_TRUE(font.Holds("here"));
    font.Get(0xe000);
    EXPECT_FALSE(font.Holds("here")) << "the icon of a server stays in the picture";
}

TEST_F(FontCacheTest, AFullPictureStillTakesNewGlyphs) {
    // 81 x 128 pixels in every cell of 128, as on the pages of a server with more icons than fit at once.
    constexpr int side = 2048, cell = side / 16;
    std::vector<uint8_t> page(static_cast<size_t>(side) * side * 4, 0);
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++)
            if (x % cell <= 80) {
                uint8_t* pixel = &page[(static_cast<size_t>(y) * side + x) * 4];
                pixel[0] = static_cast<uint8_t>(x / cell * 16 + y / cell);
                pixel[3] = 255;
            }
    for (uint32_t number = 0xe8; number < 0xee; number++)
        font.AddGlyphPage(number, page, side, side);
    const perlin::test::TempDirectory sandbox;
    const auto file = sandbox.Path() / "glyphs.hex";
    std::ofstream(file) << "4E00:" << std::string(32, 'F') << '\n';
    ASSERT_TRUE(font.LoadUnihexFile(file.string()));

    const auto shade = [&](const perlin::ui::McFont::Glyph& glyph) {
        const auto x = std::lround(glyph.u0 * font.AtlasWidth());
        const auto y = std::lround(glyph.v0 * font.AtlasHeight());
        return font.Atlas()[(static_cast<size_t>(y) * font.AtlasWidth() + x) * 4];
    };
    const auto letter = [&](uint32_t codePoint) {
        const auto& glyph = font.Get(codePoint);
        const auto x0 = std::lround(glyph.u0 * font.AtlasWidth());
        const auto x1 = std::lround(glyph.u1 * font.AtlasWidth());
        const auto y0 = std::lround(glyph.v0 * font.AtlasHeight());
        const auto y1 = std::lround(glyph.v1 * font.AtlasHeight());
        std::vector<uint8_t> pixels;
        for (auto y = y0; y < y1; y++)
            for (auto x = x0; x < x1; x++)
                pixels.push_back(font.Atlas()[(static_cast<size_t>(y) * font.AtlasWidth() + x) * 4 + 3]);
        return pixels;
    };
    const auto plain = letter('A'), rare = letter(0x4e00);
    font.Get(0xe812);
    const auto version = font.Version();
    bool grew = false;
    for (uint32_t cp = 0xe800; cp < 0xee00; cp++) {
        const auto& icon = font.Get(cp);
        ASSERT_TRUE(icon.colored) << "icon " << cp - 0xe800 << " is drawn as a question mark";
        ASSERT_EQ(shade(icon), (cp & 15) * 16 + (cp >> 4 & 15));
        if (!grew && font.Version() != version) {
            grew = true;
            ASSERT_EQ(shade(font.Get(0xe812)), 2 * 16 + 1)
                << "an icon keeps its pixels when the picture grows";
        }
    }
    EXPECT_TRUE(grew);
    EXPECT_LE(font.AtlasHeight(), 4096);
    EXPECT_EQ(letter('A'), plain);
    EXPECT_EQ(letter(0x4e00), rare);
}
