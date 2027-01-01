#include "client/ui/ReplayControls.hpp"
#include "client/systems/replay/EditorHistory.hpp"
#include <gtest/gtest.h>
#include <tuple>

using namespace perlin;
TEST(ReplayEditorWorkspace, ScaleLeavesRoomForTheEditor) {
    for (const auto& [w, h, scale] : {std::tuple{1920, 1080, 4},
                                      {1280, 720, 2},
                                      {2560, 1440, 5},
                                      {3840, 2160, 8},
                                      {854, 480, 2},
                                      {640, 480, 2},
                                      {320, 240, 1},
                                      {200, 100, 1}})
        EXPECT_EQ(ui::ReplayEditorScale(w, h), scale) << w << "x" << h;
    EXPECT_EQ(ui::ReplayEditorScale(1920, 1080, 2), 2) << "the setting of the player";
    EXPECT_EQ(ui::ReplayEditorScale(1920, 1080, 6), 4) << "larger has no room";
}

TEST(ReplayEditorWorkspace, HistoryUndoesAndRedoes) {
    replay::Timeline initial, modified, loaded;
    modified.inMs = 4000;
    modified.outMs = 12000;
    modified.scene.fog = 2;
    modified.SetCamera({.tMs = 5000, .x = 2});
    modified.texts.push_back({.text = "1v1 win", .startMs = 1000, .endMs = 3000, .color = 2});
    modified.media.push_back({.kind = replay::MediaKind::Image, .file = "image.png", .label = "Image"});
    replay::EditorHistory history;
    EXPECT_FALSE(history.Record(initial, initial));
    EXPECT_TRUE(history.Record(initial, modified));
    EXPECT_TRUE(history.CanUndo());
    EXPECT_FALSE(history.CanRedo());
    auto undone = history.Undo(modified);
    ASSERT_TRUE(undone);
    EXPECT_EQ(*undone, initial);
    auto redone = history.Redo(*undone);
    ASSERT_TRUE(redone);
    EXPECT_EQ(*redone, modified);
    undone = history.Undo(*redone);
    ASSERT_TRUE(undone);
    auto branch = initial;
    branch.inMs = 1000;
    EXPECT_TRUE(history.Record(*undone, branch));
    EXPECT_FALSE(history.CanRedo());
    EXPECT_TRUE(replay::Timeline::FromJson(modified.ToJson(), loaded));
    EXPECT_EQ(loaded, modified);
    EXPECT_TRUE(replay::Timeline::FromJson("{}", loaded));
    EXPECT_LT(loaded.inMs, 0);
    EXPECT_LT(loaded.outMs, 0);
    for (int i = 0; i < 64; i++) {
        auto next = branch;
        next.inMs += 1;
        EXPECT_TRUE(history.Record(branch, next));
        branch = next;
    }
    int n = 0;
    while (auto p = history.Undo(branch)) {
        branch = std::move(*p);
        ++n;
    }
    EXPECT_EQ(n, 32);
}
