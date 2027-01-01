#include "client/systems/replay/ClipOptions.hpp"
#include "client/ui/ReplayKit.hpp"
#include "client/ui/ReplayWatch.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {
    using namespace perlin;
    using replay::ClipOptions;

    constexpr double kSpeeds[] = {0.5, 1.0, 2.0};

    ui::WatchModel LongReplay() {
        ui::WatchModel m;
        m.durationMs = 3 * 3600'000.0;
        m.timeMs = 2 * 3600'000.0;
        m.endMs = m.durationMs;
        m.speedSteps = kSpeeds;
        m.title = "A replay with a name that is much longer than any window is wide, really";
        return m;
    }

    std::vector<const ui::SceneNode*> Buttons(const ui::SceneDoc& doc) {
        std::vector<const ui::SceneNode*> out;
        for (const auto& node : doc.scene.nodes)
            if (node.kind == ui::SceneNode::Button)
                out.push_back(&node);
        return out;
    }

    void ExpectApart(const ui::SceneDoc& doc, int guiW, int guiH) {
        const auto buttons = Buttons(doc);
        ASSERT_FALSE(buttons.empty());
        for (size_t i = 0; i < buttons.size(); ++i) {
            const auto& a = *buttons[i];
            EXPECT_GE(a.x, 0) << a.id;
            EXPECT_GE(a.y, 0) << a.id;
            EXPECT_LE(a.x + a.w, guiW) << a.id;
            EXPECT_LE(a.y + a.h, guiH) << a.id;
            for (size_t j = i + 1; j < buttons.size(); ++j) {
                const auto& b = *buttons[j];
                // Buttons of one choice share a border.
                const bool apart = a.x + a.w <= b.x + 1 || b.x + b.w <= a.x + 1 || a.y + a.h <= b.y + 1 ||
                                   b.y + b.h <= a.y + 1;
                EXPECT_TRUE(apart) << a.id << " covers " << b.id << " at " << guiW << "x" << guiH;
            }
        }
    }
}

TEST(ReplayWatch, ControlsFitEveryWindow) {
    for (const auto& [w, h] : {std::pair{320, 240}, {427, 240}, {480, 270}, {640, 360}, {960, 540}})
        for (const int kind : {0, 1, 2, 3, 4, 5, 6, 7}) {
            auto m = LongReplay();
            m.film = kind & 1;
            if (kind & 2)
                m.touch = {true, 24, 0, 24, 6};
            m.clip = kind & 4;
            m.speeds = kind & 1;
            m.views = !m.speeds;
            ui::SceneDoc doc;
            ui::BuildWatch(doc, m, w, h);
            ExpectApart(doc, w, h);
        }
}

TEST(ReplayWatch, OnlyAnAddedClipHasEndsAndButtons) {
    auto m = LongReplay();
    const auto has = [&](const char* id) {
        ui::SceneDoc doc;
        ui::BuildWatch(doc, m, 640, 360);
        return ui::SceneHasId(doc, id);
    };
    EXPECT_TRUE(has(ui::watch::kAdd));
    EXPECT_FALSE(has(ui::watch::kSave) || has(ui::watch::kStart) || has(ui::watch::kEnd));
    m.clip = true;
    EXPECT_FALSE(has(ui::watch::kAdd));
    EXPECT_TRUE(has(ui::watch::kSave) && has(ui::watch::kRemove) && has(ui::watch::kStart) &&
                has(ui::watch::kEnd));
}

TEST(ReplayWatch, HiddenControlsLeaveThePictureAlone) {
    auto m = LongReplay();
    m.shown = false;
    ui::SceneDoc doc;
    ui::BuildWatch(doc, m, 480, 270);
    EXPECT_TRUE(doc.scene.nodes.empty());
    m.status = "Video saved: clip.mp4";
    m.folder = true;
    ui::BuildWatch(doc, m, 480, 270);
    ASSERT_EQ(Buttons(doc).size(), size_t{1});
    EXPECT_EQ(Buttons(doc)[0]->id, ui::watch::kFolder);
}

TEST(ReplayWatch, ControlsKeepOutOfRoundedCorners) {
    auto m = LongReplay();
    m.touch = {true, 30, 0, 20, 6};
    const auto layout = ui::LayoutWatch(m, 600, 270);
    EXPECT_GE(layout.x, 30);
    EXPECT_LE(layout.x + layout.w, 580);
    ui::SceneDoc doc;
    ui::BuildWatch(doc, m, 600, 270);
    for (const auto* button : Buttons(doc)) {
        EXPECT_GE(button->x, 30) << button->id;
        EXPECT_LE(button->x + button->w, 580) << button->id;
        EXPECT_GE(button->h, 26) << button->id << " is large enough for a finger";
    }
}

TEST(ReplayWatch, TheTrackKnowsItsTimes) {
    const auto m = LongReplay();
    const auto layout = ui::LayoutWatch(m, 480, 270);
    for (const double part : {0.0, 0.25, 0.5, 1.0}) {
        const double time = m.durationMs * part;
        EXPECT_NEAR(layout.TimeAt(layout.XAt(time, m.durationMs), m.durationMs), time, m.durationMs / 1e4);
    }
    EXPECT_EQ(layout.TimeAt(-50, m.durationMs), 0);
    EXPECT_EQ(layout.TimeAt(9999, m.durationMs), m.durationMs);
}

TEST(ReplayWatch, ChoicesNameTheirButtons) {
    EXPECT_EQ(ui::studio::ChosenOf("w_view:2", "w_view"), 2);
    EXPECT_EQ(ui::studio::ChosenOf("w_views:2", "w_view"), -1);
    EXPECT_EQ(ui::studio::ChosenOf("w_view", "w_view"), -1);
    EXPECT_EQ(ui::studio::ChosenOf("", "w_view"), -1);
}

TEST(ReplayWatch, TheSaveWindowFitsTheSmallestScreen) {
    ui::ClipModel m;
    m.lengthMs = 22000;
    ui::SceneDoc doc;
    ui::BuildClip(doc, m, 320, 240);
    ExpectApart(doc, 320, 240);
    m.touch = true;
    doc = {};
    ui::BuildClip(doc, m, 320, 240);
    ExpectApart(doc, 320, 240);
}

TEST(ClipOptions, ShapesTurnThePicture) {
    ClipOptions options;
    EXPECT_EQ(options.Width(), 1920);
    EXPECT_EQ(options.Height(), 1080);
    options.shape = ClipOptions::Shape::Tall;
    EXPECT_EQ(options.Width(), 1080);
    EXPECT_EQ(options.Height(), 1920);
    options.shape = ClipOptions::Shape::Square;
    options.quality = ClipOptions::Quality::Large;
    EXPECT_EQ(options.Width(), 2160);
    EXPECT_EQ(options.Height(), 2160);
}

TEST(ClipOptions, TheShownSizeIsTheSizeAskedFor) {
    ClipOptions options;
    options.sound = false;
    const auto config = options.Export({});
    EXPECT_EQ(config.bitrateKbps, options.BitrateKbps());
    EXPECT_NEAR(options.Megabytes(10), config.bitrateKbps * 10 / 8000.0, 0.01);
    auto faster = options;
    faster.rate = 2;
    EXPECT_GT(faster.Megabytes(10), options.Megabytes(10));
}

TEST(ClipOptions, SurviveTheirFile) {
    ClipOptions options;
    options.shape = ClipOptions::Shape::Square;
    options.quality = ClipOptions::Quality::Small;
    options.rate = 2;
    options.sound = options.hud = false;
    const auto read = ClipOptions::FromJson(options.ToJson());
    EXPECT_EQ(read.shape, options.shape);
    EXPECT_EQ(read.quality, options.quality);
    EXPECT_EQ(read.rate, 2);
    EXPECT_FALSE(read.sound);
    EXPECT_FALSE(read.hud);
    EXPECT_EQ(ClipOptions::FromJson("{\"rate\": 9, \"shape\": -4}").Fps(), 60);
    EXPECT_EQ(ClipOptions::FromJson("nothing").Width(), 1920);
}
