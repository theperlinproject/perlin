#include "client/systems/multiplayer/TitleTextState.hpp"
#include <gtest/gtest.h>
#include <chrono>
using perlin::TitleTextState;
using namespace std::chrono_literals;

TEST(TitleTextState, TimesTitlesActionsAndTips) {
    TitleTextState s;
    const auto t = TitleTextState::Time{} + 10s;
    s.SetSubtitle("queued", t);
    EXPECT_EQ(s.TitleRemaining(t), 0);
    EXPECT_EQ(s.subtitle, "queued");
    s.SetTitle("main", t + 1s);
    EXPECT_EQ(s.TitleRemaining(t + 1s), 100);
    EXPECT_EQ(s.subtitle, "queued");
    s.SetSubtitle("changed", t + 2s);
    EXPECT_EQ(s.TitleRemaining(t + 2s), 80);
    EXPECT_EQ(s.subtitle, "changed");
    s.SetAction("bar", t + 2s);
    EXPECT_EQ(s.ActionRemaining(t + 2s), 60);
    EXPECT_EQ(s.TitleRemaining(t + 2s), 80);
    EXPECT_TRUE(s.Snapshot(t + 5s).actionBar.empty());
    EXPECT_EQ(s.Snapshot(t + 5s).title, "main");
    EXPECT_TRUE(s.Snapshot(t + 6s).title.empty());
    EXPECT_TRUE(s.Snapshot(t + 6s).subtitle.empty());
    s.SetTitle("next", t + 7s);
    EXPECT_TRUE(s.subtitle.empty());
    s.Durations(0, 20, 0, t + 7s);
    EXPECT_EQ(s.TitleRemaining(t + 7500ms), 10);
    s.SetAction("independent", t + 7s);
    s.Clear(t + 7500ms);
    EXPECT_EQ(s.TitleRemaining(t + 7500ms), 0);
    EXPECT_EQ(s.ActionRemaining(t + 7500ms), 50);
    s.SetSubtitle("pending", t + 8s);
    s.Reset(t + 8s);
    EXPECT_TRUE(s.subtitle.empty());
    EXPECT_EQ(s.Total(), 100);
    s.Durations(-1, 0, 0, t + 9s);
    EXPECT_EQ(s.fadeIn, 10);
    EXPECT_EQ(s.stay, 0);
    EXPECT_EQ(s.fadeOut, 0);
    const auto first = s.Snapshot(t + 9s);
    for (int i = 0; i < 40; ++i)
        s.SetTitle(std::to_string(i), t + 9s);
    EXPECT_FALSE(first.recentTitles);
    ASSERT_TRUE(s.recentTitles);
    EXPECT_EQ(s.recentTitles->size(), 32);
    EXPECT_EQ(s.recentTitles->front(), "8");
    EXPECT_EQ(s.recentTitles->back(), "39");
    const auto burst = s.Snapshot(t + 9s);
    s.Clear(t + 9s);
    EXPECT_FALSE(s.recentTitles);
    ASSERT_TRUE(burst.recentTitles);
    EXPECT_EQ(burst.recentTitles->size(), 32);
    s.SetTip("geyseropt:cooldown:crs:8", t + 10s);
    EXPECT_EQ(s.TipRemaining(t + 10s), 40);
    EXPECT_TRUE(s.actionBar.empty());
    EXPECT_TRUE(s.title.empty());
    EXPECT_EQ(s.Snapshot(t + 12s).TipRemaining(t + 12s), 0);
    EXPECT_EQ(s.Snapshot(t + 12s).tip, "geyseropt:cooldown:crs:8");
}

TEST(TitleTextState, TitlesThatCarryDataLeaveASubtitleItsOwnTime) {
    constexpr auto own = TitleTextState::SubtitleTime::Own;
    TitleTextState s;
    const auto t = TitleTextState::Time{} + 10s;
    s.SetSubtitle("Teleporting to arena...", t, own);
    s.SetTitle("Match found", t, own);
    const auto shown = s.ShownPhase();
    for (int i = 1; i <= 49; ++i) {
        const auto now = t + i * 100ms;
        s.SetTitle("!data." + std::to_string(i), now, own);
        EXPECT_EQ(s.subtitle, "Teleporting to arena...");
        EXPECT_EQ(s.ShownPhase().serial, shown.serial) << "the same control stays up";
        EXPECT_EQ(s.ShownPhase().at, shown.at) << "its fade does not restart";
    }
    s.SetTitle("!data.50", t + 5s, own);
    EXPECT_TRUE(s.subtitle.empty());
    EXPECT_EQ(s.title, "!data.50");
    EXPECT_EQ(s.ShownPhase().serial, s.titleSerial);
    EXPECT_EQ(s.ShownPhase().at, t + 5s);

    s.SetSubtitle("late", t + 6s, own);
    s.SetTitle("!data.51", t + 7s, own);
    EXPECT_EQ(s.Snapshot(t + 9900ms).subtitle, "late");
    EXPECT_TRUE(s.Snapshot(t + 10s).subtitle.empty());
    EXPECT_EQ(s.Snapshot(t + 10s).title, "!data.51");

    TitleTextState java;
    java.SetSubtitle("kept", t);
    for (int i = 0; i < 20; ++i)
        java.SetTitle("frame", t + i * 1s);
    EXPECT_EQ(java.subtitle, "kept") << "an animated Java title keeps its subtitle";
}

TEST(TitleTextState, AnActionBarSentAgainKeepsItsEntrance) {
    TitleTextState s;
    const auto t = TitleTextState::Time{} + 10s;
    s.SetAction("hello", t);
    const auto first = s.actionEntrance;
    for (int i = 1; i <= 100; ++i)
        s.SetAction("hello", t + i * 50ms);
    EXPECT_EQ(s.actionEntrance, first) << "the same text again only stays longer";
    EXPECT_EQ(s.ActionRemaining(t + 5s), 60);
    s.SetAction("other", t + 5s);
    EXPECT_EQ(s.actionEntrance, first + 1) << "another message enters";
    s.SetAction("other", t + 9s);
    EXPECT_EQ(s.actionEntrance, first + 2) << "so does one that had gone";

    s.SetAction("PvP\nKills: 1\nPing: 20", t + 20s);
    const auto panel = s.actionEntrance;
    s.SetAction("PvP\nKills: 2\nPing: 25", t + 21s);
    EXPECT_EQ(s.actionEntrance, panel) << "new numbers in a panel are not a new panel";
    s.SetAction("!data", t + 21s);
    const auto data = s.actionEntrance;
    for (int i = 1; i <= 20; ++i) {
        s.SetAction("PvP\nKills: 2\nPing: 25", t + 21s + i * 50ms);
        s.SetAction("!data", t + 21s + i * 50ms);
    }
    EXPECT_EQ(s.actionEntrance, data) << "neither are texts that take turns";
    s.SetAction("", t + 23s);
    s.SetAction("PvP\nKills: 2\nPing: 25", t + 23s);
    EXPECT_EQ(s.actionEntrance, data + 1);
}

TEST(TitleTextState, JukeboxPopupsLeaveTheActionBarAlone) {
    TitleTextState s;
    const auto t = TitleTextState::Time{} + 10s;
    s.SetAction("coins", t);
    s.SetJukebox("icon\ttitle", t);
    EXPECT_EQ(s.actionBar, "coins");
    EXPECT_GT(s.JukeboxRemaining(t + 1s), 0);
    const auto later = s.Snapshot(t + 5s);
    EXPECT_FALSE(later.jukeboxActive);
    EXPECT_EQ(later.jukebox, "icon\ttitle") << "packs still read it";
}
