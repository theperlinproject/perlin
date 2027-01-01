#include "client/ui/HudData.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/WorldVolume.hpp"
#include "client/ui/draw/SceneView.hpp"

#include <glm/geometric.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace perlin;
using namespace perlin::ui;

namespace {
    json::Value Parse(const std::string& text) {
        json::Value value;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(text, value, error)) << error;
        return value;
    }

    std::optional<WorldVolume> Read(const std::string& from, const std::string& to,
                                    const std::string& more = "") {
        return WorldVolume::Read(
            Parse(R"({"#bottom_left_block":)" + from + R"(,"#top_right_block":)" + to + more + "}"));
    }

    glm::vec3 Shown(const WorldVolume& volume, glm::vec3 at, float x, float y, float w, float h) {
        return glm::vec3(volume.ToControl(x, y, w, h) * glm::vec4(at, 1.0f));
    }

    struct Nothing : UiData {
        bool Global(const std::string&, json::Value&) const override {
            return false;
        }
        int CollectionSize(const std::string&) const override {
            return 0;
        }
    };

    struct OneTexture final : draw::TextureSource {
        draw::TexInfo Get(const std::string&) override {
            return {1, 16, 16};
        }
        int Device() const override {
            return 2;
        }
    };

    const SceneNode* VolumeIn(const std::vector<SceneNode>& nodes) {
        for (const auto& node : nodes) {
            if (node.kind == SceneNode::Volume)
                return &node;
            if (const auto* found = VolumeIn(node.children))
                return found;
        }
        return nullptr;
    }

    constexpr auto kKey = "-24 252 24 -21 255 27 3";
}

TEST(WorldVolume, ReadsThePlaceAndWhatItShows) {
    const auto volume = Read("[-24,252,24]", "[-21,255,27]",
                             R"(,"#include_entities":true,"#include_players":false,"#remove_blocks":false)");
    ASSERT_TRUE(volume);
    EXPECT_EQ(volume->lo, glm::ivec3(-24, 252, 24));
    EXPECT_EQ(volume->hi, glm::ivec3(-21, 255, 27));
    EXPECT_TRUE(volume->blocks);
    EXPECT_TRUE(volume->entities);
    EXPECT_FALSE(volume->players);
}

TEST(WorldVolume, CornersCanBeGivenInAnyOrder) {
    const auto volume = Read("[4,9,-2]", "[1,3,5]", R"(,"#remove_blocks":true,"#include_players":true)");
    ASSERT_TRUE(volume);
    EXPECT_EQ(volume->lo, glm::ivec3(1, 3, -2));
    EXPECT_EQ(volume->hi, glm::ivec3(4, 9, 5));
    EXPECT_FALSE(volume->blocks);
    EXPECT_FALSE(volume->entities);
    EXPECT_TRUE(volume->players);
}

TEST(WorldVolume, BrokenPropertiesShowNothing) {
    EXPECT_FALSE(WorldVolume::Read(Parse("{}")));
    EXPECT_FALSE(WorldVolume::Read(json::Value()));
    EXPECT_FALSE(WorldVolume::Read(Parse(R"({"#bottom_left_block":[0,0,0]})")));
    EXPECT_FALSE(Read("[0,0]", "[1,1,1]"));
    EXPECT_FALSE(Read("[0,0,0,0]", "[1,1,1]"));
    EXPECT_FALSE(Read(R"("0 0 0")", "[1,1,1]"));
    EXPECT_FALSE(Read(R"(["a",0,0])", "[1,1,1]"));
    EXPECT_FALSE(Read("[1e300,0,0]", "[1,1,1]"));
    EXPECT_FALSE(Read("[-9223372036854775807,0,0]", "[9223372036854775807,1,1]"));
}

TEST(WorldVolume, EmptyAndHugeVolumesShowNothing) {
    EXPECT_FALSE(Read("[0,0,0]", "[0,0,0]"));
    EXPECT_FALSE(Read("[0,0,0]", "[5,0,5]"));
    EXPECT_TRUE(Read("[0,0,0]", "[64,64,64]"));
    EXPECT_FALSE(Read("[0,0,0]", "[65,1,1]"));
    EXPECT_FALSE(Read("[-30000000,0,0]", "[30000000,1,1]"));
}

TEST(WorldVolume, TheKeyKeepsEverything) {
    for (const bool blocks : {false, true})
        for (const bool entities : {false, true})
            for (const bool players : {false, true}) {
                const WorldVolume volume{{-24, 246, -12}, {-15, 255, -3}, blocks, entities, players};
                EXPECT_EQ(WorldVolume::FromKey(volume.Key()), volume) << volume.Key();
            }
    EXPECT_EQ((WorldVolume{{-24, 252, 24}, {-21, 255, 27}, true, true, false}).Key(), kKey);
}

TEST(WorldVolume, BrokenKeysShowNothing) {
    for (const char* key : {"", " ", "1 2 3", "0 0 0 1 1 1", "0 0 0 1 1 1 7 ", "0 0 0 1 1 1 7 1",
                            "0  0 0 1 1 1 7", "a 0 0 1 1 1 7", "0 0 0 0 1 1 7", "0 0 0 65 1 1 7",
                            "0 0 0 99999999999 1 1 7", "-2147483648 0 0 2147483647 1 1 7"})
        EXPECT_FALSE(WorldVolume::FromKey(key)) << key;
}

TEST(WorldVolume, StandsInTheMiddleOfItsControl) {
    const auto volume = Read("[-24,246,-12]", "[-15,255,-3]");
    ASSERT_TRUE(volume);
    // Packs make the control thousands of units wide, only the smaller side counts.
    const auto middle = Shown(*volume, volume->Size() * 0.5f, 10, 20, 6000, 80);
    EXPECT_NEAR(middle.x, 3010.0f, 0.01f);
    EXPECT_NEAR(middle.y, 60.0f, 0.01f);
    EXPECT_NEAR(middle.z, 0.0f, 0.01f);
    EXPECT_FLOAT_EQ(volume->Scale(6000, 80), volume->Scale(80, 80));
    // The diagonal takes 95 percent of it.
    const auto from = Shown(*volume, {0, 0, 0}, 10, 20, 6000, 80);
    const auto to = Shown(*volume, volume->Size(), 10, 20, 6000, 80);
    EXPECT_NEAR(glm::distance(from, to), 76.0f, 0.01f);
}

TEST(WorldVolume, EveryCornerStaysInsideItsControl) {
    for (const auto* to : {"[1,1,1]", "[3,3,3]", "[9,9,9]", "[64,1,1]", "[1,64,2]", "[2,5,40]"}) {
        const auto volume = Read("[0,0,0]", to);
        ASSERT_TRUE(volume);
        for (int corner = 0; corner < 8; ++corner) {
            const auto at = volume->Size() * glm::vec3(corner & 1, corner >> 1 & 1, corner >> 2 & 1);
            const auto seen = Shown(*volume, at, 0, 0, 200, 100);
            EXPECT_GE(seen.y, 0.0f) << to;
            EXPECT_LE(seen.y, 100.0f) << to;
            EXPECT_GE(seen.x, 50.0f) << to;
            EXPECT_LE(seen.x, 150.0f) << to;
        }
    }
}

TEST(WorldVolume, IsSeenFromTheWestAndFromAbove) {
    const auto volume = Read("[0,0,0]", "[2,2,2]");
    ASSERT_TRUE(volume);
    const auto shown = [&](glm::vec3 at) {
        return Shown(*volume, at, 0, 0, 100, 100);
    };
    const auto middle = shown({1, 1, 1});
    EXPECT_LT(shown({1, 2, 1}).y, middle.y) << "up is up on a screen that counts downwards";
    EXPECT_GT(shown({1, 1, 2}).x, middle.x) << "south is on the right";
    EXPECT_GT(shown({0, 1, 1}).z, middle.z) << "west is in front";
    EXPECT_GT(shown({1, 2, 1}).z, middle.z) << "the top leans to the viewer";
    const auto towards = WorldVolume::TowardsViewer();
    EXPECT_NEAR(glm::length(towards), 1.0f, 1e-5f);
    EXPECT_LT(towards.x, -0.9f);
    EXPECT_NEAR(towards.y, 0.17365f, 1e-4f);
    // The direction is the one along which the matrix adds depth.
    const auto step = shown(glm::vec3(1) + towards) - middle;
    EXPECT_NEAR(step.x, 0.0f, 1e-3f);
    EXPECT_NEAR(step.y, 0.0f, 1e-3f);
    EXPECT_GT(step.z, 0.0f);
}

TEST(WorldVolume, APackPlacesItWithVariables) {
    auto library = UiLibrary::WithDocument(nullptr, Parse(R"json({
        "namespace":"test",
        "stage":{"type":"panel","$from|default":[0,0,0],"$to|default":[0,0,0],"controls":[
            {"renderer":{"type":"custom","renderer":"3d_structure_renderer","size":[3750.0,"100%"],"layer":8,
                "anchor_from":"center","anchor_to":"center",
                "property_bag":{"#has_focus":false,"#block_position":"$from","#bottom_left_block":"$from",
                    "#top_right_block":"$to","#include_entities":true,"#remove_blocks":false}}}]},
        "screen":{"type":"panel","controls":[
            {"cell":{"type":"panel","size":[40,30],"clips_children":true,"controls":[
                {"stage@test.stage":{"$from":[-24,252,24],"$to":[-21,255,27]}}]}},
            {"empty@test.stage":{}}]}
    })json"));
    BuildReport report;
    const auto tree = BuildTree(*library, "test.screen", EngineRootVariables(), report);
    ASSERT_TRUE(tree);
    EvaluationCache cache;
    Nothing data;
    UiServices services;
    auto* layout = EvaluateTree(*tree, data, services, cache, 200, 100);
    ASSERT_TRUE(layout);
    SceneEmitter emitter;
    RegisterPlayerPreviews(emitter);
    const auto doc = emitter.Emit(*layout, 200, 100, EmitLayout::Chest);
    EXPECT_TRUE(emitter.UnknownRenderers().empty());
    const auto* node = VolumeIn(doc.scene.nodes);
    ASSERT_NE(node, nullptr);
    EXPECT_EQ(node->key, kKey);
    EXPECT_FLOAT_EQ(node->w, 3750.0f);
    EXPECT_FLOAT_EQ(node->h, 30.0f);
    const auto dump = DumpScene(doc);
    EXPECT_EQ(dump.find(kKey), dump.rfind(kKey)) << "the stage without a place draws nothing";
}

TEST(WorldVolume, IsDrawnBetweenTheControlsAroundIt) {
    SceneDoc doc;
    doc.scene.theme = Theme::Chest;
    SceneBuilder builder(doc.scene.nodes);
    const auto rect = [&](const char* z) {
        auto& node = builder.Add();
        node.kind = SceneNode::Rect;
        node.w = node.h = 20;
        node.z = z;
    };
    rect("1");
    auto& box = builder.Begin();
    box.cls = "clip";
    box.x = 5;
    box.w = 10;
    box.h = 20;
    box.z = "4";
    auto& volume = builder.Add();
    volume.kind = SceneNode::Volume;
    volume.key = kKey;
    volume.x = -500;
    volume.w = 1000;
    volume.h = 15;
    volume.alpha = "0.5";
    builder.End();
    rect("9");

    OneTexture textures;
    draw::Rendered out;
    draw::RenderScene(doc.scene, {}, textures, 40, 40, out);
    ASSERT_EQ(out.batches.size(), 3u);
    EXPECT_FALSE(out.batches[0].volume);
    EXPECT_FALSE(out.batches[2].volume);
    ASSERT_TRUE(out.batches[1].volume);
    const auto& mark = *out.batches[1].volume;
    EXPECT_EQ(mark.key, kKey);
    EXPECT_FLOAT_EQ(mark.x, -495.0f);
    EXPECT_FLOAT_EQ(mark.w, 1000.0f);
    EXPECT_FLOAT_EQ(mark.alpha, 0.5f);
    // The clip of the panel and the control together, in pixels at a scale of two.
    ASSERT_TRUE(out.batches[1].scissor);
    EXPECT_EQ(std::vector<int>(out.batches[1].rect, out.batches[1].rect + 4),
              (std::vector<int>{10, 0, 20, 30}));
    EXPECT_TRUE(std::ranges::none_of(out.hits, [](const draw::Hit& hit) {
        return hit.node->kind == SceneNode::Volume;
    })) << "it must not take the pointer from a button below";
}
