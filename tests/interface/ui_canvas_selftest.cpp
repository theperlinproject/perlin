#include "client/systems/hud/ButtonPalette.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/ui/Scrollbar.hpp"
#include "client/ui/GuiScale.hpp"

#include <gtest/gtest.h>
#include <cstdlib>

using namespace perlin;
using namespace perlin::ui;
using namespace perlin::ui::draw;

namespace {
    struct Source final : TextureSource {
        int reads = 0;
        TexInfo Get(const std::string&) override {
            ++reads;
            return {1, 16, 16};
        }
        int Device() const override {
            return 2;
        }
    };
    int measurements = 0;

}

// Deterministic text metrics keep the scene test independent of installed resource packs.
namespace perlin::ui::draw {
    Face FaceFromFamily(std::string_view, float, bool, bool) {
        return {};
    }
    FontMetrics MetricsFor(const Face&) {
        return {};
    }
    float ExactStringWidth(const Face&, std::string_view text) {
        ++measurements;
        return 6.f * static_cast<float>(text.size());
    }
    float EmitText(const Face&, std::string_view, float, float, Color, TextSink&) {
        return 0;
    }
    uint32_t FontStamp() {
        return 1;
    }
}

TEST(UiCanvas, PopupsScale) {
    for (int scale : {1, 2, 3, 4, 6}) {
        const auto doll = PlacePaperDoll(320, 180, scale, 1.f);
        const float baseline = 16.5f * .9f * scale;
        EXPECT_NEAR(doll.pixelsPerBlock, baseline, .0001f) << "100% equals previous 90%";
        EXPECT_NEAR(doll.centerX, .6f * baseline + 3.f * scale, .0001f);
        EXPECT_NEAR(doll.feetY, 2.05f * baseline + 3.f * scale, .0001f);
    }
}

TEST(UiCanvas, PaperDollTravel) {
    for (int scale : {1, 2, 4, 6}) {
        for (float size : {.5f, 1.f, 2.5f}) {
            const auto start = PlacePaperDoll(320, 180, scale, size, 0, 0);
            const auto end = PlacePaperDoll(320, 180, scale, size, 1, 1);
            const auto mid = PlacePaperDoll(320, 180, scale, size, .5f, .5f);
            EXPECT_NEAR(mid.centerX, 160.f * scale, .001f);
            EXPECT_NEAR(mid.feetY, (start.feetY + end.feetY) / 2, .001f);
            EXPECT_NEAR(end.centerX, 320.f * scale - start.centerX, .001f);
            EXPECT_NEAR(end.feetY, 177.f * scale, .001f);
            const auto corner = PlacePaperDoll(320, 180, scale, size, -1, 2);
            EXPECT_FLOAT_EQ(corner.centerX, start.centerX);
            EXPECT_FLOAT_EQ(corner.feetY, end.feetY);
        }
    }
}

TEST(UiCanvas, TopChatOnlyMakesRoomForADollInItsCorner) {
    const auto meets = [](float x, float y) {
        return PaperDollMeetsTopChat(640, 360, 1, x, y, 328, 90);
    };
    EXPECT_TRUE(meets(0, 0));
    EXPECT_TRUE(meets(.2f, .1f));
    EXPECT_FALSE(meets(1, 0));
    EXPECT_FALSE(meets(0, 1));
}

TEST(UiCanvas, ScrollbarsDrag) {
    for (bool horizontal : {false, true}) {
        JsonScrollDrag drag;
        float offset = 40;
        const auto update = [&](float pos, bool press, bool down) {
            const Scrollbar bar{90, 0, 10, 100, offset * .4f, 20, 200};
            return drag.Update(bar, horizontal, 100, horizontal ? pos : 95, horizontal ? 95 : pos, press,
                               down, offset);
        };
        EXPECT_TRUE(update(80, true, true)) << "rail pages one viewport";
        EXPECT_EQ(offset, 140);
        EXPECT_TRUE(update(88, false, false)) << "rail release consumed";
        EXPECT_EQ(offset, 140);
        EXPECT_TRUE(update(60, true, true)) << "preserve grab";
        EXPECT_EQ(offset, 140);
        EXPECT_TRUE(update(44, false, true)) << "drag uses thumb travel";
        EXPECT_EQ(offset, 100);
        EXPECT_TRUE(update(-100, false, true)) << "start clamp";
        EXPECT_EQ(offset, 0);
        EXPECT_TRUE(update(60, false, true)) << "return after overshoot";
        EXPECT_EQ(offset, 140);
        EXPECT_TRUE(update(145, false, false)) << "release outside";
        EXPECT_EQ(offset, 200);
        EXPECT_FALSE(update(90, false, false)) << "no second release";
    }
}

TEST(UiCanvas, RecycledBatchesKeepNoState) {
    Source source;
    std::vector<Batch> batches;
    {
        std::vector<Batch> pool(1);
        pool.front().vertices.resize(40);
        pool.front().indices.resize(60);
        pool.front().texture = 91;
        pool.front().glint = true;
        const auto* v = pool.front().vertices.data();
        const auto* i = pool.front().indices.data();
        Canvas reused(source, batches, &pool);
        reused.Quad(2, 0, 0, 10, 10, 0, 0, 1, 1, 0xffffffff);
        const auto& batch = batches.at(0);
        EXPECT_EQ(batch.vertices.data(), v) << "Recycled CPU storage without stale geometry or draw state";
        EXPECT_EQ(batch.indices.data(), i);
        EXPECT_EQ(batch.vertices.size(), 4);
        EXPECT_EQ(batch.indices.size(), 6);
        EXPECT_FALSE(batch.glint);
        EXPECT_EQ(batch.texture, 2);
        batches.clear();
    }
}

TEST(UiCanvas, ClipsAndBatches) {
    Source source;
    std::vector<Batch> batches;
    Canvas c(source, batches);
    c.PushClip(0, 0, 220, 240);
    c.Item("hidden", 5, -100, 16, 16, 1, false);
    EXPECT_EQ(source.reads, 0) << "Clipped icon fetched a texture";
    EXPECT_TRUE(batches.empty());
    c.Item("overlap", 5, -18, 16, 16, 1, false);
    EXPECT_EQ(source.reads, 1) << "Potentially visible oversized icon was skipped";
    EXPECT_TRUE(batches.empty());
    source.reads = 0;
    for (int i = 0; i < 150; ++i) {
        const float y = static_cast<float>(i * 20 - 600);
        c.Solid(0, y, 200, 18, {30, 60, 50, 230});
        for (int k = 0; k < 16; ++k)
            c.Quad(2, static_cast<float>(k * 7 + 8), y + 4, 6, 8, 0, 0, 1, 1, 0xffffffff);
    }
    ASSERT_EQ(batches.size(), 2) << "Clipped list emitted hidden rows";
    EXPECT_EQ(batches[0].vertices.size(), 48);
    EXPECT_EQ(batches[1].vertices.size(), 768);
    EXPECT_EQ(source.reads, 1);
    c.PushClip(400, 400, 420, 420);
    c.Quad(1, 0, 0, 500, 500, 0, 0, 1, 1, 0xffffffff);
    EXPECT_TRUE(c.ClipEmpty()) << "Empty nested clip";
    ASSERT_EQ(batches.size(), 2);
    c.PopClip();
    batches.clear();
    auto quad = [&](uint32_t texture, float x) {
        c.Quad(texture, x, 12, 10, 12, 0, 0, 1, 1, 0x80808080);
    };
    quad(1, 0);
    quad(2, 9);
    quad(1, 18);
    ASSERT_EQ(batches.size(), 3) << "Overlapping alpha layers reordered";
    EXPECT_EQ(batches[1].texture, 2);
    quad(1, 220);
    quad(1, -10);
    c.Quad(2, 1, 1, 2, 2, 0, 0, 1, 1, 0);
    EXPECT_EQ(batches.back().vertices.size(), 4) << "Invisible quad";
    ASSERT_EQ(batches.size(), 3);
    quad(1, 219.75f);
    EXPECT_EQ(batches.back().vertices.size(), 8) << "Partially visible geometry culled";
    c.SetShift(0);
    quad(1, 500);
    ASSERT_EQ(batches.size(), 4) << "Movable geometry culled";
    EXPECT_EQ(batches.back().shift, 0);
    c.SetShift(-1);
    c.SetLayer(UiLayer::Top);
    quad(1, 25);
    c.PopClip();
    quad(1, 50);
    ASSERT_EQ(batches.size(), 6) << "Layer or clip barrier lost";
    EXPECT_FALSE(batches.back().scissor);
    c.SetLayer(UiLayer::Gui);
    quad(1, 70);
    EXPECT_EQ(batches.size(), 7) << "Layer boundary lost";
}

TEST(UiCanvas, BackdropsAndBarsReachTheRealEdges) {
    Source source;
    Scene scene;
    const auto box = [&](float x, float y, float w, float h) {
        auto& node = scene.nodes.emplace_back();
        node.kind = SceneNode::Rect;
        node.x = x;
        node.y = y;
        node.w = w;
        node.h = h;
        node.color = "#ffffff";
    };
    Rendered out;
    const Edges edges{10, 4, 12, 6};
    const auto bounds = [&] {
        RenderScene(scene, {}, source, 320, 240, out, edges);
        const auto b = out.batches.at(0).bounds;
        scene.nodes.clear();
        return std::array{b.left, b.top, b.right, b.bottom};
    };
    box(0, 0, 320, 240);
    EXPECT_EQ(bounds(), (std::array{-10.f, -4.f, 332.f, 246.f})) << "backdrop";
    box(0, 50, 320, 20);
    EXPECT_EQ(bounds(), (std::array{-10.f, 50.f, 332.f, 70.f})) << "bar";
    box(0, 0, 80, 240);
    EXPECT_EQ(bounds(), (std::array{-10.f, -4.f, 80.f, 246.f})) << "side panel";
    box(0, 0, 80, 20);
    EXPECT_EQ(bounds(), (std::array{0.f, 0.f, 80.f, 20.f})) << "an element in the corner moved";
}

TEST(UiCanvas, LabelsAreMeasuredOnce) {
    Source source;

    Scene scene;
    auto& label = scene.nodes.emplace_back();
    label.kind = SceneNode::Label;
    label.w = 120;
    label.runs.emplace_back().text = "Sample";
    Rendered out;
    RenderScene(scene, {}, source, 320, 240, out);
    EXPECT_EQ(measurements, 1) << "Label measured twice or lost its hit box";
    EXPECT_EQ(HitTest(out, 1, 1), 0);
    label.x = 50;
    RenderScene(scene, {}, source, 320, 240, out);
    EXPECT_EQ(measurements, 2) << "Stale label geometry after a scene change";
    EXPECT_LT(HitTest(out, 1, 1), 0);
    EXPECT_EQ(HitTest(out, 51, 1), 0);

    scene.theme = Theme::Title;
    label.cls = "txt footer";
    RenderScene(scene, {}, source, 320, 240, out);
    EXPECT_TRUE(out.batches.empty()) << "Footer should draw only text";
}

TEST(UiCanvas, ChatLinksAcceptClicksInsideAPassThroughHud) {
    Source source;
    Scene scene;
    scene.theme = Theme::Hud;
    auto& line = scene.nodes.emplace_back();
    line.w = 160;
    line.h = 9;
    auto& link = line.children.emplace_back();
    link.kind = SceneNode::Link;
    link.cls = "link";
    link.id = "link:java:run:/spawn";
    link.x = 20;
    link.w = 32;
    link.h = 9;
    Rendered out;
    RenderScene(scene, {}, source, 320, 240, out);
    const int hit = HitTest(out, 24, 4);
    ASSERT_GE(hit, 0);
    EXPECT_EQ(out.hits[static_cast<size_t>(hit)].node->id, link.id);
    EXPECT_LT(HitTest(out, 12, 4), 0);
    EXPECT_LT(HitTest(out, 55, 4), 0);
}

TEST(UiCanvas, HitsStayInsideTheButton) {
    Source source;
    Rendered out;
    // Hover artwork drawn beyond a JSON UI button must not extend the area that reacts.
    Scene form;
    form.theme = Theme::Hud;
    const auto add = [&](const char* id, float x) {
        auto& button = form.nodes.emplace_back();
        button.cls = "bt";
        button.id = id;
        button.x = x;
        button.w = button.h = 20;
        auto& art = button.children.emplace_back();
        art.kind = SceneNode::Image;
        art.src = "textures/frame";
        art.z = "5";
        art.x = art.y = -3;
        art.w = art.h = 80;
    };
    form.nodes.reserve(2);
    add("left", 10);
    add("right", 40);
    RenderScene(form, {}, source, 320, 240, out);
    const auto hit = [&](float x, float y, int below = INT_MAX) {
        for (int i = HitTest(out, x, y, below); i >= 0; i = out.hits[static_cast<size_t>(i)].parent)
            if (!out.hits[static_cast<size_t>(i)].node->id.empty())
                return out.hits[static_cast<size_t>(i)].node->id;
        return std::string();
    };
    EXPECT_EQ(hit(15, 5), "left") << "Buttons react inside their rectangle";
    EXPECT_EQ(hit(45, 5), "right");
    EXPECT_TRUE(hit(8, 5).empty()) << "Overflowing hover artwork must not hold the pointer";
    EXPECT_TRUE(hit(35, 5).empty());
    EXPECT_TRUE(hit(45, 30).empty());
    EXPECT_EQ(HitTest(out, 15, 5, 0), -1) << "Nothing is painted below the first hit";
}

TEST(UiCanvas, BeveledButtons) {
    Source source;
    Rendered out;
    for (auto theme : {Theme::Title, Theme::Options, Theme::Inventory, Theme::Chest}) {
        Scene buttons;
        buttons.theme = theme;
        auto& button = buttons.nodes.emplace_back();
        button.cls = "btn";
        button.w = 200;
        button.h = 20;
        if (theme == Theme::Options)
            button.kind = SceneNode::Button;
        else {
            auto& art = button.children.emplace_back();
            if (theme == Theme::Title) {
                art.kind = SceneNode::Image;
                art.src = "mcres:ui_menu_btn.png";
            } else if (theme == Theme::Inventory) {
                button.cls = "rbtn bevel";
                button.h = 18;
            } else {
                button.cls = "bt";
                art.kind = SceneNode::Image;
                art.src = "textures/ui/button_default";
                art.w = 200;
                art.h = 20;
            }
        }
        for (int state = 0; state < 3; ++state) {
            HoverSet hover;
            if (state)
                hover.insert(&button);
            out.primaryDown = state == 2;
            RenderScene(buttons, hover, source, 320, 240, out);
            ASSERT_EQ(out.batches.size(), 1) << "Button must batch and respond to hover";
            EXPECT_TRUE(out.usesHover);
            const auto& v = out.batches.front().vertices;
            ASSERT_EQ(v.size(), (state == 2 ? 12 : 16)) << "Incorrect bevel layer count";
            EXPECT_EQ(v.front().y, (state == 2 ? 2 : 0)) << "Pressed edge offset";
            EXPECT_EQ(v.front().abgr, PackPremultiplied(Rgb(0x08090b))) << "Button outline";
            if (state != 2)
                EXPECT_EQ(v[4].abgr, PackPremultiplied(Rgb(state == 1 ? 0x202226 : 0x121316)))
                    << "Button bottom shadow";
            EXPECT_EQ(v[v.size() - 8].abgr, PackPremultiplied(Rgb(state == 0   ? button::rim
                                                                  : state == 1 ? button::hoverRim
                                                                               : button::pressedRim)));
            EXPECT_EQ(v.back().abgr, PackPremultiplied(Rgb(state == 0   ? button::face
                                                           : state == 1 ? button::hoverFace
                                                                        : button::pressedFace)))
                << "Button face colour";
        }
    }
}

TEST(UiCanvas, ServerFormUsesThePackTextureForEachButtonState) {
    struct Pack : TextureSource {
        TexInfo Get(const std::string& key) override {
            if (key == "textures/ui/button_default")
                return {11, 16, 16};
            if (key == "textures/ui/button_hover")
                return {12, 16, 16};
            if (key == "textures/ui/button_pressed")
                return {13, 16, 16};
            return {};
        }
        int Device() const override {
            return 2;
        }
    } pack;
    Scene scene;
    scene.theme = Theme::Hud;
    auto& button = scene.nodes.emplace_back();
    button.cls = "bt";
    button.w = 120;
    button.h = 20;
    for (auto [state, texture] : {std::pair{"df", "default"}, {"hv up", "hover"}, {"pr", "pressed"}}) {
        auto& layer = button.children.emplace_back();
        layer.cls = state;
        layer.w = button.w;
        layer.h = button.h;
        auto& art = layer.children.emplace_back();
        art.kind = SceneNode::Image;
        art.src = std::string("textures/ui/button_") + texture;
        art.w = button.w;
        art.h = button.h;
    }
    Rendered out;
    HoverSet hover;
    for (unsigned state = 0; state < 3; ++state) {
        if (state)
            hover.insert(&button);
        out.primaryDown = state == 2;
        RenderScene(scene, hover, pack, 320, 240, out);
        ASSERT_EQ(out.batches.size(), 1u);
        EXPECT_EQ(out.batches.front().texture, 11u + state);
    }
}

TEST(UiCanvas, BuiltInFormKeepsItsOwnButtonLayers) {
    Scene scene;
    scene.theme = Theme::Form;
    auto& button = scene.nodes.emplace_back();
    button.cls = "btn";
    button.w = 120;
    button.h = 20;
    auto& face = button.children.emplace_back();
    face.cls = "face";
    face.w = 116;
    face.h = 15;
    Source source;
    Rendered out;
    RenderScene(scene, {}, source, 320, 240, out);
    ASSERT_EQ(out.batches.size(), 1u);
    EXPECT_EQ(out.batches.front().vertices.back().abgr, PackPremultiplied(Rgb(0x6f6f6f)));
}

TEST(UiCanvas, HotbarScaleFitsSmallScreens) {
    EXPECT_FLOAT_EQ(HotbarScale(320, 1), 1);
    EXPECT_FLOAT_EQ(HotbarScale(320, 2) * 236, 320);
    EXPECT_FLOAT_EQ(HotbarScale(640, 2), 2);
    EXPECT_FLOAT_EQ(HotbarScale(640, .2f), .5f);
}

TEST(UiCanvas, ExactScalesGoBetweenTheWholeSteps) {
    const auto whole = ResolveGuiScale(1280, 720, 2, 0.0f);
    EXPECT_EQ(whole.raster, 2);
    EXPECT_FLOAT_EQ(whole.unit, 2);
    const auto exact = ResolveGuiScale(1280, 720, 2, 2.5f);
    EXPECT_EQ(exact.raster, 3) << "text is laid out sharper than it is shown";
    EXPECT_FLOAT_EQ(exact.unit, 2.5f);
    EXPECT_EQ(GuiExtent(1280, exact.unit), 512);
    EXPECT_EQ(GuiExtent(720, exact.unit), 288);
    EXPECT_FLOAT_EQ(ResolveGuiScale(1280, 720, 6, 5.5f).unit, 3) << "the smallest menu has to fit";
    EXPECT_FLOAT_EQ(ResolveGuiScale(200, 100, 1, 1.5f).unit, 1);
    EXPECT_EQ(ResolveGuiScale(1280, 720, 1, 0.5f).raster, 1);
    for (int scale = 1; scale <= 8; ++scale)
        for (const int pixels : {0, 1, 719, 720, 721, 1281, 2560, 3841, 7680})
            EXPECT_EQ(GuiExtent(pixels, static_cast<float>(scale)), ScaledGuiExtent(pixels, scale));
}
