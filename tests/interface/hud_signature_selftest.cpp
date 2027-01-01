#include "client/ui/HudData.hpp"
#include "client/ui/HudRenderers.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <string>

using namespace perlin::ui;

namespace {
    class HudSignatureTest : public testing::Test {
    protected:
        HudSignatureTest() {
            RegisterHudRenderers(emitter, state, {});
        }

        std::string drawn(const char* renderer) {
            LNode node;
            node.type = "custom";
            node.p.Set("renderer", perlin::json::Value(renderer));
            node.w = 200;
            node.h = 24;
            return DumpScene(emitter.Emit(node, 320, 180));
        }

        // Runs the steps and returns how many of them asked for a new HUD.
        int passes(const char* renderer, int steps, const std::function<void(int)>& step) {
            int count = 0;
            uint64_t signature = 0;
            std::string shown;
            for (int i = 0; i < steps; ++i) {
                step(i);
                const std::string now = drawn(renderer);
                if (const uint64_t next = HudSignature(state); next != signature) {
                    signature = next;
                    shown = now;
                    ++count;
                }
                EXPECT_EQ(shown, now) << renderer << " step " << i;
            }
            return count;
        }

        HudState state;
        SceneEmitter emitter;
    };
}

TEST_F(HudSignatureTest, HungerAsksForANewHudOnlyWhenItShakes) {
    state.saturation = 0;
    state.food = 17;
    const int count = passes("hunger_renderer", 1040, [&](int i) {
        state.tick = static_cast<uint64_t>(i);
    });
    EXPECT_GT(count, 20);
    EXPECT_LE(count, 41);
}

TEST_F(HudSignatureTest, HeartsFollowRegenerationBlinkingAndLowHealth) {
    state.regeneration = true;
    EXPECT_LE(passes("heart_renderer", 250,
                     [&](int i) {
                         state.tick = static_cast<uint64_t>(i);
                     }),
              111);
    state.regeneration = false;
    state.healthBlinkUntil = 1020;
    state.displayHealth = 20;
    state.health = 12;
    EXPECT_LE(passes("heart_renderer", 60,
                     [&](int i) {
                         state.tick = 1000 + static_cast<uint64_t>(i);
                     }),
              8);
    state.health = 3.5f;
    passes("heart_renderer", 60, [&](int i) {
        state.tick = 2000 + static_cast<uint64_t>(i);
    });
}

TEST_F(HudSignatureTest, BubblesFollowTheAirThatIsLeft) {
    state.inWater = true;
    EXPECT_LE(passes("bubbles_renderer", 320,
                     [&](int i) {
                         state.air = 300 - i;
                     }),
              22);
}

TEST_F(HudSignatureTest, LocatorBarFollowsWholePixels) {
    state.locatorActive = true;
    state.locator.resize(1);
    const int count = passes("locator_bar", 4000, [&](int i) {
        state.locator[0].angle = static_cast<float>(i) * 0.005f;
        state.locator[0].distance = 100.0f + static_cast<float>(i) * 0.1f;
    });
    EXPECT_GT(count, 25);
    EXPECT_LE(count, 33);
}

TEST_F(HudSignatureTest, TheTimeOfAnEffectIsNotDrawn) {
    state.effects = {{1, 0, 9000, false}, {2, 1, 400, true}};
    EXPECT_EQ(passes("mob_effects_renderer", 200,
                     [&](int i) {
                         state.effects[0].ticks = 9000 - i;
                         state.effects[1].ticks = 400 - i;
                     }),
              1);
}

TEST_F(HudSignatureTest, NativeRedrawsKeepTheServerLayout) {
    state.rawChat = {{"second", 2}, {"first", 1}};
    state.chatLines.emplace_back().text = "second";
    state.armor = 10;
    auto previous = ComputeHudSignatures(state);
    const auto repaint = [&] {
        const auto next = ComputeHudSignatures(state);
        EXPECT_EQ(next.layout, previous.layout);
        EXPECT_NE(next.scene, previous.scene);
        previous = next;
    };
    const auto fullHealth = drawn("heart_renderer");
    state.health = 12;
    repaint();
    EXPECT_NE(drawn("heart_renderer"), fullHealth);
    state.armor = 9;
    repaint();
    state.chatLines.front().alpha = 0.5f;
    repaint();
    state.fpsCounter = 120;
    repaint();
    ++state.profileImages;
    repaint();
    state.hotbarCooldown[2] = 0.5f;
    repaint();
    state.debug = true;
    state.debugLeft = {"debug"};
    repaint();
}

TEST_F(HudSignatureTest, NewBindingsInvalidateTheLayoutEvenDuringNativeRedraws) {
    auto previous = ComputeHudSignatures(state);
    const auto relayout = [&] {
        ++state.fpsCounter;
        const auto next = ComputeHudSignatures(state);
        EXPECT_NE(next.layout, previous.layout);
        EXPECT_NE(next.scene, previous.scene);
        previous = next;
    };
    state.rawChat = {{"same text", 1}};
    relayout();
    ++state.rawChat.front().id;
    relayout();
    state.rawChat.front().text = "edited";
    relayout();
    state.sidebar.push_back({"level", 2});
    relayout();
    state.armor = 1;
    relayout();
    state.selectedSlot = 2;
    relayout();
    state.hotbar[2].count = 3;
    relayout();
    state.actionBar = "action";
    state.actionBarAlpha = 0.5f;
    relayout();
    const auto scene = HudSignature(state);
    state.actionBarAlpha = 0.501f;
    EXPECT_EQ(HudSignature(state), scene) << "an isolated fade keeps its redraw cadence";
    relayout();
    state.rawChat.clear();
    relayout();
}

TEST_F(HudSignatureTest, TellsWhichPartChanged) {
    const auto before = ComputeHudSignatures(state);
    EXPECT_EQ(before.FirstChange(before), HudPart::Count);
    state.title = "score";
    EXPECT_EQ(ComputeHudSignatures(state).FirstChange(before), HudPart::Title);
    state.hotbar[1].count = 7;
    EXPECT_EQ(ComputeHudSignatures(state).FirstChange(before), HudPart::Hotbar);
    EXPECT_EQ(HudPartName(HudPart::Title), "title");
    EXPECT_EQ(HudPartName(HudPart::Count), "animation");
}

TEST_F(HudSignatureTest, IconChangesKeepLayoutUntilAHotbarBindingChanges) {
    auto& item = state.hotbar[0];
    item.name = "minecraft:compass";
    item.count = 1;
    const auto previous = ComputeHudSignatures(state);
    const auto icon = item.Key();
    const int frame = DialFrame(item.name);
    DialFrames::compass.store((frame + 1) % 32);
    const auto turned = ComputeHudSignatures(state);
    const auto turnedIcon = item.Key();
    DialFrames::compass.store(frame);
    EXPECT_NE(icon, turnedIcon);
    EXPECT_NE(previous.scene, turned.scene);
    EXPECT_EQ(previous.layout, turned.layout);

    item.name = "minecraft:diamond_sword";
    item.enchanted = true;
    const auto sword = ComputeHudSignatures(state);
    EXPECT_NE(sword.scene, previous.scene);
    EXPECT_EQ(sword.layout, previous.layout);
    item.maxDamage = 100;
    const auto durable = ComputeHudSignatures(state);
    EXPECT_NE(durable.layout, sword.layout);
    ++item.aux;
    const auto damaged = ComputeHudSignatures(state);
    EXPECT_NE(damaged.layout, durable.layout);
    item.name.clear();
    EXPECT_NE(ComputeHudSignatures(state).layout, damaged.layout);
}

TEST_F(HudSignatureTest, PackColumnsInvalidateOnlyAfterTheFirstRead) {
    state.sidebar = {{"Store", 1}};
    state.bossBars = {{"Lobby", 0.5f}};
    state.rawChat = {{"first", 1}};
    HudData data(state);
    const auto keys = [&] {
        return ComputeHudSignatures(state, &data.Reads());
    };
    const auto change = [&](auto& field, const auto& replacement, bool needsLayout) {
        const auto before = keys();
        field = replacement;
        const auto after = keys();
        if (needsLayout) {
            EXPECT_NE(before.layout, after.layout);
        } else {
            EXPECT_EQ(before.layout, after.layout);
        }
        EXPECT_NE(before.scene, after.scene);
        EXPECT_EQ(after.scene, HudSignature(state));
    };
    perlin::json::Value value;
    ASSERT_TRUE(data.Global("#scoreboard_sidebar_size", value));
    change(state.sidebar[0].name, "New name", false);
    change(state.sidebar[0].score, 2, false);
    ASSERT_TRUE(data.CollectionValue("scoreboard_players", 0, "#player_name_sidebar", value));
    EXPECT_EQ(value.StringOrEmpty(), "New name");
    change(state.sidebar[0].name, "Hub", true);
    change(state.sidebar[0].score, 3, false);
    ASSERT_TRUE(data.CollectionValue("scoreboard_scores", 0, "#player_score", value));
    EXPECT_EQ(value.StringOrEmpty(), "3");
    change(state.sidebar[0].score, 4, true);
    ASSERT_TRUE(data.Global("#objective_sidebar_name", value));
    change(state.sidebarTitle, "Scoreboard", true);

    ASSERT_TRUE(data.CollectionValue("boss_bars", 0, "#bossName", value));
    change(state.bossBars[0].title, "Game", true);
    change(state.bossBars[0].progress, 0.25f, false);
    ASSERT_TRUE(data.CollectionValue("boss_bars", 0, "#progress_percentage", value));
    EXPECT_DOUBLE_EQ(value.NumberOr(), 0.25);
    change(state.bossBars[0].progress, 0.75f, true);
    change(state.bossBars[0].overlay, 1, false);
    const auto before = keys();
    state.bossBars[0].progress = 0.751f;
    EXPECT_EQ(before.scene, keys().scene);
    ++state.fpsCounter;
    EXPECT_NE(before.layout, keys().layout);

    change(state.rawChat[0].text, "second", false);
    ASSERT_EQ(data.Factory("chat_item_factory").size(), 1u);
    change(state.rawChat[0].id, 2u, true);
    change(state.aimsAtEntity, true, false);
    ASSERT_TRUE(data.Global("#helper_description", value));
    change(state.aimsAtEntity, false, true);

    data.ResetReads();
    change(state.sidebar[0].name, "Unused", false);
    const HudState empty;
    change(state.sidebar, empty.sidebar, true);
    change(state.rawChat, empty.rawChat, true);
    change(state.bossBars, empty.bossBars, true);
}

TEST(HudChat, FactoryRowsFollowTheirMessageThroughGapsAndWraparound) {
    HudState state;
    constexpr uint64_t wrap = (1u << 30) - 1;
    state.rawChat = {{"latest", wrap + 1}, {"middle", wrap}, {"oldest", wrap - 1}};
    const HudData data(state);
    const auto rows = data.Factory("chat_item_factory");
    ASSERT_EQ(rows.size(), 3u);
    const auto read = [&](int index) {
        perlin::json::Value text;
        return data.CollectionValue("chat_text_grid", index, "#chat_text", text)
                   ? std::string(text.StringOrEmpty())
                   : std::string{};
    };
    EXPECT_EQ(read(rows[0].index), "oldest");
    EXPECT_EQ(read(rows[1].index), "middle");
    EXPECT_EQ(read(rows[2].index), "latest");
    state.rawChat.erase(state.rawChat.begin() + 1);
    state.rawChat.insert(state.rawChat.begin(), HudState::RawChatMessage{"new", wrap + 4});
    EXPECT_EQ(read(0), "new");
    EXPECT_EQ(read(rows[2].index), "latest");
    EXPECT_TRUE(read(rows[1].index).empty());
    EXPECT_EQ(read(rows[0].index), "oldest");
    state.rawChat.clear();
    EXPECT_TRUE(read(rows[0].index).empty());
    EXPECT_TRUE(read(-1).empty());
}
