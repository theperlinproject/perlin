#include "client/systems/renderer/gpu/passes/PostEffectPlan.hpp"
#include "client/systems/renderer/gpu/passes/ScreenPassPolicy.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <conduit/device.hpp>
#include <initializer_list>
#include <random>
#include <span>
#include <vector>

using namespace perlin::gpu;

namespace {
    static_assert(upscale_shader::SpatialMode(1) == 0.0f);
    static_assert(upscale_shader::SpatialMode(2) == 1.0f);
    static_assert(upscale_shader::SpatialMode(3) == 1.0f);
    static_assert(upscale_shader::SpatialMode(4) == 3.0f);
    static_assert(upscale_shader::SpatialMode(-1) == 1.0f);
    static_assert(upscale_shader::kSharpen == 2.0f);

    // Pin the persisted IDs independently of the production filter constants.
    constexpr int temporalFilter = 3;
    constexpr int bilinearFilter = 4;

    TEST(PostEffects, AndroidGlesScreenFusionRequiresHardwareAndUnorm) {
        using perlin::platform::Os;
        using conduit::api;
        using conduit::format;
        EXPECT_TRUE(AndroidScreenPasses(Os::Android, api::gles, format::rgba8_unorm, false, false));
        EXPECT_FALSE(AndroidScreenPasses(Os::Web, api::gles, format::rgba8_unorm, false, false));
        EXPECT_FALSE(AndroidScreenPasses(Os::Android, api::vulkan, format::rgba8_unorm, false, false));
        EXPECT_FALSE(AndroidScreenPasses(Os::Android, api::gles, format::rgba16_float, false, false));
        EXPECT_FALSE(AndroidScreenPasses(Os::Android, api::gles, format::rgba8_unorm, true, false));
        EXPECT_FALSE(AndroidScreenPasses(Os::Android, api::gles, format::rgba8_unorm, false, true));
    }

    TEST(PostEffects, PostOverlayRequiresHardwareAndStandardColor) {
        using conduit::api;
        using conduit::format;
        EXPECT_TRUE(PostOverlay(api::d3d12, format::rgba8_unorm, false, false));
        EXPECT_TRUE(PostOverlay(api::d3d12, format::bgra8_unorm, false, false));
        EXPECT_FALSE(PostOverlay(api::d3d12, format::rgba16_float, false, false));
        EXPECT_FALSE(PostOverlay(api::d3d12, format::rgba8_unorm, true, false));
        EXPECT_FALSE(PostOverlay(api::d3d12, format::rgba8_unorm, false, true));
        EXPECT_TRUE(PostOverlay(api::vulkan, format::bgra8_unorm, false, false));
        EXPECT_FALSE(PostOverlay(api::vulkan, format::bgra8_unorm, true, false));
        EXPECT_FALSE(PostOverlay(api::d3d11, format::bgra8_unorm, false, false));
    }

    TEST(PostEffects, OnlyFinalColorOverwritesCanShareTheHandClear) {
        using perlin::View;
        struct Stage {
            enum class Kind { Pass, Copy, Occlusion } kind = Kind::Pass;
            bool toScreen = true, overwrite = true, clearColor = false, reuseDepth = false;
            std::vector<View> views{View::BlurOut};
        };
        for (auto view : {View::BlurOut, View::Up0, View::Up1})
            EXPECT_TRUE(ScreenPostOutput(Stage{.views = {view}}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.views = {}}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.views = {View::World}}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.views = {View::ReplayPreview}}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.views = {View::Up1, View::Gui}}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.kind = Stage::Kind::Copy}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.kind = Stage::Kind::Occlusion}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.toScreen = false}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.overwrite = false}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.clearColor = true}));
        EXPECT_FALSE(ScreenPostOutput(Stage{.reuseDepth = true}));
    }

    TEST(PostEffects, DirectWorldCannotLeakDepthIntoTheHandOrFollowingPasses) {
        for (bool discard : {false, true}) {
            EXPECT_TRUE(CanShareGlesDepth(true, true, discard));
            EXPECT_TRUE(CanShareGlesDepth(true, false, discard));
            EXPECT_FALSE(CanShareGlesDepth(false, true, discard));
            EXPECT_EQ(CanShareGlesDepth(false, false, discard), discard);
        }
    }

    struct ScreenStage {
        enum class Kind { Pass, Copy, Occlusion, ReadVisibility } kind = Kind::Pass;
        bool toScreen = true, useScreenDepth = true, clearColor = false, clearDepth = true;
        bool overwrite = false, reuseDepth = false, discardDepth = true;
        std::vector<perlin::View> views;
    };

    TEST(PostEffects, ScreenFusionPreservesWorldClearsAndOcclusionLoads) {
        using perlin::View;
        ScreenStage world{.clearColor = true, .views = {View::World, View::Entity, View::Late}};
        EXPECT_TRUE(DirectScreenWorld(world, false));
        world.clearDepth = false;
        EXPECT_FALSE(DirectScreenWorld(world, false));
        world.clearColor = false;
        EXPECT_FALSE(DirectScreenWorld(world, true));
        world.views.front() = View::WorldLate;
        EXPECT_FALSE(DirectScreenWorld(world, false));
        EXPECT_TRUE(DirectScreenWorld(world, true));
        world.clearColor = true;
        EXPECT_FALSE(DirectScreenWorld(world, true));
        world.clearColor = false;
        world.reuseDepth = true;
        EXPECT_FALSE(DirectScreenWorld(world, true));
        EXPECT_FALSE(
            DirectScreenWorld(ScreenStage{.clearColor = true, .views = {View::TerrainSurface}}, false));
    }

    TEST(PostEffects, MetalFusesOnlyContiguousDiscardableScreenOverlaysInOrder) {
        using perlin::View;
        using conduit::api;
        const ScreenStage hand{.views = {View::Hand, View::Gui}};
        const ScreenStage hud{.views = {View::HudDoll, View::Debug}};
        const ScreenStage top{.views = {View::Doll, View::Top, View::ExportUi}};
        const auto count = [](std::initializer_list<ScreenStage> passes, api backend = api::metal) {
            return ScreenOverlayCount(std::span<const ScreenStage>(passes), backend);
        };
        EXPECT_EQ(count({}), 0u);
        EXPECT_EQ(count({top}), 0u);
        EXPECT_EQ(count({hand}), 1u);
        EXPECT_EQ(count({hand, hud}), 2u);
        EXPECT_EQ(count({hand, top}), 2u);
        EXPECT_EQ(count({hand, hud, top}), 3u);
        EXPECT_EQ(count({hand, top, hud}), 2u);
        EXPECT_EQ(count({hand, hud, top}, api::gles), 1u);
        EXPECT_EQ(count({hand, hud, top}, api::d3d12), 1u);
        EXPECT_EQ(count({hud, top}, api::d3d12), 0u);
        EXPECT_EQ(count({hand, hud, top}, api::vulkan), 1u);
        EXPECT_EQ(count({hand, hud, top}, api::d3d11), 0u);
        for (auto kind :
             {ScreenStage::Kind::Copy, ScreenStage::Kind::Occlusion, ScreenStage::Kind::ReadVisibility}) {
            auto barrier = hud;
            barrier.kind = kind;
            EXPECT_EQ(count({hand, barrier, top}), 1u);
        }
        auto otherHook = hud;
        otherHook.views.push_back(View::Gui);
        EXPECT_EQ(count({hand, otherHook, top}), 1u);
        for (auto flag : {&ScreenStage::toScreen, &ScreenStage::useScreenDepth, &ScreenStage::clearColor,
                          &ScreenStage::clearDepth, &ScreenStage::overwrite, &ScreenStage::reuseDepth,
                          &ScreenStage::discardDepth}) {
            auto invalid = hand;
            invalid.*flag = !(invalid.*flag);
            EXPECT_EQ(count({invalid, top}), 0u);
            invalid.views = hud.views;
            EXPECT_EQ(count({hand, invalid, top}), 1u);
        }
    }

    TEST(PostEffects, MetalDepthResetCoversAllScissorsOfEachDepthUsingView) {
        using perlin::View;
        struct Draw {
            bool usesDepth = false, scissor = false;
            conduit::rect rect{};
        };
        const conduit::rect full{0, 0, 2560, 1440};
        ScreenStage overlay{.views = {View::HudDoll, View::Debug}};
        std::array<Draw, 2> model{{{true, true, {30, 50, 80, 120}}, {false, true, {10, 90, 60, 110}}}};
        std::array<Draw, 1> debug{};
        const auto draws = [&](View view) -> std::span<const Draw> {
            if (view == View::HudDoll)
                return model;
            return debug;
        };
        const auto check = [&](conduit::rect expected) {
            const auto reset = OverlayDepthReset(overlay, full, draws);
            EXPECT_EQ(reset.x, expected.x);
            EXPECT_EQ(reset.y, expected.y);
            EXPECT_EQ(reset.width, expected.width);
            EXPECT_EQ(reset.height, expected.height);
        };
        check({10, 50, 100, 150});
        debug[0].usesDepth = true;
        check(full);
        debug[0] = {true, true, {2550, 1430, 10, 10}};
        check({10, 50, 2550, 1390});
        debug[0].rect.width = UINT32_MAX;
        check(full);
        debug[0].usesDepth = model[0].usesDepth = false;
        check({0, 0, 0, 0});
        overlay.discardDepth = false;
        check(full);
    }

    float RefHalton(uint32_t index, uint32_t base) {
        float fraction = 1.0f, result = 0.0f;
        while (index > 0) {
            fraction /= static_cast<float>(base);
            result += fraction * static_cast<float>(index % base);
            index /= base;
        }
        return result;
    }

    PostEffects Reference(const PostEffectInputs& in) {
        PostEffects plan;
        const float scale = in.disableUpscale ? 1.0f : std::clamp(in.renderScale, 0.25f, 1.0f);
        plan.scaled = scale < 0.999f;
        plan.w = plan.scaled
                     ? std::max(32, static_cast<int>(std::lround(static_cast<float>(in.width) * scale)))
                     : in.width;
        plan.h = plan.scaled
                     ? std::max(32, static_cast<int>(std::lround(static_cast<float>(in.height) * scale)))
                     : in.height;
        plan.temporal = !in.disableUpscale && in.upscaler == temporalFilter && in.hasTemporalProgram;
        plan.bloom = in.bloom > 0.001f && !in.disableBloom && in.hasBloomProgram;
        plan.blur = (in.motionBlur > 0.001f || in.menuBlur > 0.01f) && !in.disableBlur && in.hasPostProgram;
        plan.sceneCopy = in.packSceneCopyWanted && !in.disableSsr && !in.packRunning;
        plan.active = !in.postFailed &&
                      (plan.blur || plan.sceneCopy || plan.bloom || plan.scaled || plan.temporal ||
                       in.modEffect || (in.antiAliasing > 0 && !in.packRunning)) &&
                      in.hasPostProgram;
        if (in.javaActive && !in.postFailed && in.hasPostProgram)
            plan.active = true;
        if (in.javaChainReady) {
            plan.scaled = plan.bloom = plan.blur = false;
            plan.sceneCopy = true;
            plan.w = in.width;
            plan.h = in.height;
        }
        return plan;
    }

    bool Same(const PostEffects& a, const PostEffects& b) {
        return a.active == b.active && a.scaled == b.scaled && a.temporal == b.temporal &&
               a.bloom == b.bloom && a.blur == b.blur && a.sceneCopy == b.sceneCopy && a.w == b.w &&
               a.h == b.h;
    }

    TEST(PostEffects, BloomRejection) {
        EXPECT_EQ(BloomPartialCutoff(0.82f, false), 0.0f) << "HDR must retain all bloom samples";
        for (int i = 0; i <= 1024; ++i) {
            const float threshold = 0.82f - 0.12f * (i / 1024.0f);
            const float cutoff = BloomPartialCutoff(threshold, true);
            // Worst case for every rejected channel, including all-white corners.
            const float brightest = std::nextafter(cutoff, 0.0f) + (1.0f + 1.0f + 1.0f + 1.0f) * 0.03125f;
            EXPECT_GT(cutoff, 0.0f) << "bloom rejection bound";
            EXPECT_LE((brightest - threshold) + kBloomKnee, 0.0f);
            // The first rejection also assumes all four side samples are white.
            constexpr float maxSides = 4.0f * 0.0625f;
            const float boundary = cutoff - maxSides;
            EXPECT_GT(boundary, 0.0f);
            EXPECT_LE(((boundary + maxSides) + 0.125f - threshold) + kBloomKnee, 0.0f);
        }
    }

    TEST(PostEffects, RandomPlans) {
        std::mt19937 rng(31337);
        std::uniform_real_distribution<float> unit(0.0f, 1.2f);
        for (int trial = 0; trial < 50000; trial++) {
            PostEffectInputs in;
            in.width = 320 + static_cast<int>(rng() % 3000);
            in.height = 200 + static_cast<int>(rng() % 2000);
            in.renderScale = unit(rng) * 1.2f;
            in.upscaler = static_cast<int>(rng() % 5);
            in.antiAliasing = static_cast<int>(rng() % 4);
            in.bloom = rng() % 2 ? unit(rng) * 0.01f : 0.0f;
            in.motionBlur = rng() % 2 ? unit(rng) * 0.01f : 0.0f;
            in.menuBlur = rng() % 2 ? unit(rng) * 0.02f : 0.0f;
            in.disableUpscale = rng() % 8 == 0;
            in.disableSsr = rng() % 8 == 0;
            in.disableBloom = rng() % 8 == 0;
            in.disableBlur = rng() % 8 == 0;
            in.hasPostProgram = rng() % 4 != 0;
            in.hasTemporalProgram = rng() % 2;
            in.hasBloomProgram = rng() % 2;
            in.postFailed = rng() % 6 == 0;
            in.packSceneCopyWanted = rng() % 2;
            in.packRunning = rng() % 3 == 0;
            in.javaActive = rng() % 3 == 0;
            in.javaChainReady = rng() % 5 == 0;
            ASSERT_TRUE(Same(Reference(in), ChoosePostEffects(in))) << "trial " << trial;
        }
    }

    TEST(PostEffects, TheBlurOfAMenuHidesHalfTheResolution) {
        PostEffectInputs in;
        in.width = 2940;
        in.height = 1846;
        in.hasPostProgram = in.hasTemporalProgram = true;
        in.upscaler = temporalFilter;
        in.menuBlur = 20;
        const PostEffects menu = ChoosePostEffects(in);
        EXPECT_TRUE(menu.softened);
        EXPECT_EQ(menu.w, 1470);
        EXPECT_EQ(menu.h, 923);
        EXPECT_FALSE(menu.temporal) << "nobody sees what an upscaler adds behind the blur";
        in.renderScale = 0.25f;
        EXPECT_EQ(ChoosePostEffects(in).w, 735) << "a smaller resolution stays";
        in.renderScale = 1;
        in.menuBlur = 4;
        EXPECT_EQ(ChoosePostEffects(in).w, 2940) << "a light blur does not hide it";
        in.menuBlur = 20;
        in.packRunning = true;
        EXPECT_EQ(ChoosePostEffects(in).w, 2940) << "a shader pack has no menu blur";
        in.packRunning = false;
        in.disableBlur = true;
        EXPECT_EQ(ChoosePostEffects(in).w, 2940);
    }

    TEST(PostEffects, PluginActivation) {
        PostEffectInputs in;
        in.width = 1280;
        in.height = 720;
        in.hasPostProgram = true;
        EXPECT_FALSE(ChoosePostEffects(in).active) << "no offscreen pass for inactive plugin effect";
        in.modEffect = true;
        EXPECT_TRUE(ChoosePostEffects(in).active) << "plugin effect enables offscreen pass";
        in.postFailed = true;
        EXPECT_FALSE(ChoosePostEffects(in).active) << "failed post chain is not used";
        in.postFailed = false;
        in.hasPostProgram = false;
        EXPECT_FALSE(ChoosePostEffects(in).active) << "missing shader does not activate post chain";
    }

    TEST(PostEffects, AntiAliasingAndScaling) {
        PostEffectInputs in;
        in.width = 1280;
        in.height = 720;
        in.hasPostProgram = true;
        for (int quality : {1, 2, 4, 8, 16}) {
            in.antiAliasing = quality;
            EXPECT_TRUE(ChoosePostEffects(in).active) << "AA works at native resolution without an upscaler";
            EXPECT_FALSE(ChoosePostEffects(in).scaled);
        }
        in.antiAliasing = 0;
        in.upscaler = bilinearFilter;
        in.renderScale = 0.5f;
        EXPECT_TRUE(ChoosePostEffects(in).active) << "bilinear upscaler works without AA";
        EXPECT_TRUE(ChoosePostEffects(in).scaled);
        in.antiAliasing = 4;
        in.disableUpscale = true;
        EXPECT_TRUE(ChoosePostEffects(in).active) << "disabling upscale does not disable AA";
        EXPECT_FALSE(ChoosePostEffects(in).scaled);
    }

    TEST(PostEffects, TemporalJitter) {
        for (uint32_t frame = 0; frame < 200; frame++) {
            const uint32_t index = (frame % 16) + 1;
            const float jx = RefHalton(index, 2) - 0.5f, jy = RefHalton(index, 3) - 0.5f;
            for (bool originBottom : {false, true}) {
                const float ySign = originBottom ? 1.0f : -1.0f;
                const TemporalJitter jitter = JitterFor(frame, 1280, 720, originBottom);
                EXPECT_EQ(jitter.clip[0], 2.0f * jx / 1280.0f) << "jitter matches original";
                EXPECT_EQ(jitter.clip[1], 2.0f * jy / 720.0f);
                EXPECT_EQ(jitter.uv[0], jx / 1280.0f);
                EXPECT_EQ(jitter.uv[1], ySign * jy / 720.0f);
            }
        }
        EXPECT_EQ(JitterFor(0, 100, 100, true).x, JitterFor(16, 100, 100, true).x)
            << "jitter sequence repeats every 16 frames";

        float projection[16] = {};
        for (int column = 0; column < 4; column++)
            projection[column * 4 + 3] = static_cast<float>(column + 1);
        ApplyJitter(projection, 0.5f, -0.25f);
        EXPECT_EQ(projection[0], 0.5f) << "projection jitter offsets x and y";
        EXPECT_EQ(projection[4], 1.0f);
        EXPECT_EQ(projection[1], -0.25f);
        EXPECT_EQ(projection[13], -1.0f);
        EXPECT_EQ(projection[5], -0.5f);
    }
}

TEST(PostEffects, FlatNotificationSharesHudButPreservesDepthAndCopies) {
    using perlin::View;
    ScreenStage base{.views = {View::Hand, View::Gui}};
    ScreenStage tail{.views = {View::Doll, View::Top, View::ExportUi}};
    auto flat = [](View) {
        return false;
    };
    EXPECT_TRUE(FlatOverlayTail(base, tail, flat));
    EXPECT_FALSE(FlatOverlayTail(base, tail, [](View v) {
        return v == View::Doll;
    }));
    tail.discardDepth = false;
    EXPECT_FALSE(FlatOverlayTail(base, tail, flat));
    tail.discardDepth = true;
    base.kind = ScreenStage::Kind::Copy;
    EXPECT_FALSE(FlatOverlayTail(base, tail, flat));
    base.kind = ScreenStage::Kind::Pass;
    base.views = {View::World};
    EXPECT_FALSE(FlatOverlayTail(base, tail, flat));
}
