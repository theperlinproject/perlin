#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/pack/PackMipPolicy.hpp"
#include "client/systems/renderer/gpu/passes/PostTargets.hpp"
#include "client/systems/renderer/gpu/passes/PostEffectPlan.hpp"
#include "client/systems/renderer/gpu/passes/ScreenPassPolicy.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "util/Env.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace perlin {
    using namespace post;
    namespace {
        constexpr int kScreenTarget = -1;
        constexpr View kWorldViews[] = {View::World, View::WorldLate, View::Entity, View::Late};
    }

    void RenderContext_rhi::PlanDirectStages(const FrameParams& params) {
        plan.active = false;
        Stage world;
        world.toScreen = true;
        world.useScreenDepth = true;
        world.views = {View::World, View::Entity, View::Late};
        world.clearColor = world.clearDepth = true;
        const float clear[4] = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
        std::memcpy(world.clear, clear, sizeof(clear));
        stages.push_back(std::move(world));
    }

    void RenderContext_rhi::PlanOverlayStages() {
        Stage hand;
        hand.toScreen = hand.useScreenDepth = hand.clearDepth = true;
        // The HUD paper doll is drawn after the rest of the HUD and before the debug screen;
        // SplitOverlayStages gives it a depth buffer of its own on the frames that draw it.
        hand.views = {View::Hand, View::Gui, View::HudDoll, View::Debug};
        stages.push_back(std::move(hand));
        Stage top;
        top.toScreen = top.useScreenDepth = top.clearDepth = true;
        top.views = {View::Doll, View::Top, View::ExportUi};
        stages.push_back(std::move(top));
    }

    void RenderContext_rhi::SplitOverlayStages() {
        // The HUD doll is a 3-D model composited with the HUD (after its controls, before the F3 debug
        // screen, which draws over it). It needs its own cleared depth (the hand's depth is from another
        // projection), so it splits the overlay pass, but only on frames that draw it. An overlay pass with
        // nothing to draw and no colour clear is dropped: on tiled GPUs every pass costs a full tile load
        // and store of the screen.
        const bool doll = !views[static_cast<size_t>(View::HudDoll)].draws.empty();
        auto& out = overlayStageScratch;
        out.clear();
        out.reserve(stages.size() + 1);
        for (Stage& s : stages) {
            if (s.kind == Stage::Kind::Pass && !s.views.empty()) {
                // A missing full-screen draw used to skip this pass entirely. The optional
                // overlay depth clear must never discard the existing color in that case.
                if (s.useScreenDepth && gpu::ScreenPostOutput(s) &&
                    views[static_cast<size_t>(s.views.front())].draws.empty())
                    continue;
                const auto at = std::find(s.views.begin(), s.views.end(), View::HudDoll);
                if (at != s.views.end()) {
                    if (doll && at != s.views.begin()) {
                        Stage rest = s;
                        rest.views.assign(at, s.views.end());
                        rest.clearColor = false;
                        rest.clearDepth = true;
                        s.views.erase(at, s.views.end());
                        out.push_back(std::move(s));
                        out.push_back(std::move(rest));
                        continue;
                    }
                    if (!doll)
                        s.views.erase(at);
                }
                if (s.toScreen && !s.clearColor && !s.views.empty() &&
                    std::ranges::all_of(s.views, gpu::OverlayTailView)) {
                    size_t draws = 0;
                    for (View v : s.views)
                        draws +=
                            views[static_cast<size_t>(v)].draws.size() +
                            (v == View::Top ? views[static_cast<size_t>(View::TopOver)].draws.size() : 0);
                    if (!draws)
                        continue;
                }
            }
            out.push_back(std::move(s));
        }
        stages.swap(out);
        out.clear();
    }

    void RenderContext_rhi::PlanDirectFrame(const FrameParams& params) {
        PlanDirectStages(params);
        PlanOverlayStages();
    }

    void RenderContext_rhi::ReleaseBloomTargets() {
        for (conduit::texture_handle& t : post.bloom)
            ReleasePostTexture(t);
    }

    void RenderContext_rhi::ApplyTemporalJitter() {
        const gpu::TemporalJitter jitter = gpu::JitterFor(post.frameIndex++, plan.w, plan.h, kOrigin > 0.5f);
        plan.jitter[0] = jitter.clip[0];
        plan.jitter[1] = jitter.clip[1];
        plan.jitterUv[0] = jitter.uv[0];
        plan.jitterUv[1] = jitter.uv[1];

        glm::mat4& proj = views[static_cast<size_t>(View::World)].proj;
        float m[16];
        std::memcpy(m, glm::value_ptr(proj), sizeof(m));
        gpu::ApplyJitter(m, plan.jitter[0], plan.jitter[1]);
        const glm::mat4 jittered = glm::make_mat4(m);
        for (View v : kWorldViews)
            views[static_cast<size_t>(v)].proj = jittered;
    }

    void RenderContext_rhi::ConfigureWorldViews(conduit::format colorFormat) {
        for (View v : kWorldViews) {
            ViewData& vd = views[static_cast<size_t>(v)];
            vd.w = static_cast<uint32_t>(plan.w);
            vd.h = static_cast<uint32_t>(plan.h);
            vd.colorFormat = colorFormat;
            vd.depthFormat = kPostDepth;
            vd.colorCount = javaActive && post.javaAux ? 2 : 1;
            vd.colorFormat1 = colorFormat;
        }
    }

    bool RenderContext_rhi::EnsureJavaAuxTarget(conduit::format colorFormat) {
        if (post.javaAux && post.worldW == static_cast<uint32_t>(plan.w) &&
            post.worldH == static_cast<uint32_t>(plan.h))
            return true;
        if (post.javaAux)
            gpu.DestroyTexture(post.javaAux);
        post.javaAux = MakeTarget(gpu, static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h),
                                  colorFormat, kColorRt, "java aux");
        if (!post.javaAux)
            return false;
        postTextures.push_back(post.javaAux);
        return true;
    }

    void RenderContext_rhi::PlanWorldStages(const Target& world, const float clear[4]) {
        Stage opaque;
        opaque.target = world;
        opaque.clearColor = opaque.clearDepth = true;
        std::memcpy(opaque.clear, clear, sizeof(float) * 4);
        if (JavaChainReady()) {
            opaque.views = {View::World, View::Entity};
            stages.push_back(std::move(opaque));
            post.sceneValid = true;
            views[static_cast<size_t>(View::Late)].colorCount = 2;
        } else if (plan.sceneCopy) {
            opaque.views = {View::World, View::Entity};
            stages.push_back(std::move(opaque));
            Stage copyColor;
            copyColor.kind = Stage::Kind::Copy;
            copyColor.copySrc = post.worldColor;
            copyColor.copyDst = post.sceneColor;
            copyColor.copyW = world.w;
            copyColor.copyH = world.h;
            stages.push_back(copyColor);
            Stage copyDepth = copyColor;
            copyDepth.copySrc = post.worldDepth;
            copyDepth.copyDst = post.sceneDepth;
            copyDepth.copyDepth = true;
            stages.push_back(std::move(copyDepth));
            Stage late;
            late.target = world;
            late.views = {View::Late};
            stages.push_back(std::move(late));
            post.sceneValid = true;
        } else {
            opaque.views = {View::World, View::Entity, View::Late};
            stages.push_back(std::move(opaque));
            post.sceneValid = false;
        }
    }

    void RenderContext_rhi::PlanBloomStages(conduit::format colorFormat) {
        static const struct {
            View view;
            int target;
            bool additive;
        } kBloom[7] = {{View::Bloom0, 0, false}, {View::Bloom1, 1, false}, {View::Bloom2, 2, false},
                       {View::Bloom3, 3, false}, {View::Bloom4, 2, true},  {View::Bloom5, 1, true},
                       {View::Bloom6, 0, true}};
        for (const auto& pass : kBloom) {
            Stage& s = stages.emplace_back();
            s.target.color = post.bloom[pass.target];
            s.target.w = post.bloomW[pass.target];
            s.target.h = post.bloomH[pass.target];
            s.target.colorFormat = colorFormat;
            s.views = {pass.view};
            s.clearColor = !pass.additive;
            ViewData& vd = views[static_cast<size_t>(pass.view)];
            vd.colorFormat = colorFormat;
            vd.depthFormat = conduit::format::unknown;
        }
    }

    void RenderContext_rhi::PlanBlurStage(const Target& world, conduit::format colorFormat) {
        const auto addPass = [&](conduit::texture_handle target, View view) {
            Stage& s = stages.emplace_back();
            s.target.color = target;
            s.target.w = world.w;
            s.target.h = world.h;
            s.target.colorFormat = colorFormat;
            s.views = {view};
            s.overwrite = true;
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.colorFormat = colorFormat;
            vd.depthFormat = conduit::format::unknown;
        };
        addPass(post.hist[1 - post.read], View::Blur);
        if (plan.softened)
            addPass(post.hist[post.read], View::BlurDown);
    }

    bool RenderContext_rhi::CanFuseGlesScreen() const {
        return platform::kOs == platform::Os::Android && !offscreen &&
               gpu::AndroidScreenPasses(platform::kOs, gpu.Api(), gpu.TargetFormat(),
                                        gpu.Caps().adapter.type == conduit::adapter_type::cpu,
                                        gpu::SafeModeLevel().load() != 0);
    }

    void RenderContext_rhi::PlanUpscaleStages(const FrameParams& params, bool noUpscale,
                                              conduit::format colorFormat) {
        const bool spatial = !plan.temporal && plan.scaled && !plan.softened &&
                             params.upscaler != upscaler::kOff &&
                             (params.upscaler != upscaler::kBilinear || params.upscaleSharpness > 0.001f) &&
                             !noUpscale && ProgramIndex(Program::Upscale) >= 0;
        const bool sharpen = params.upscaleSharpness > 0.001f && ProgramIndex(Program::Upscale) >= 0;
        const auto screenFormat = gpu.TargetFormat();
        const bool native =
            gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan || CanFuseGlesScreen();
        const bool compatibleTarget =
            native && colorFormat == conduit::format::rgba8_unorm &&
            (screenFormat == conduit::format::rgba8_unorm || screenFormat == conduit::format::bgra8_unorm);
        const bool builtins = builtinPrograms[static_cast<size_t>(Program::Post)] &&
                              builtinPrograms[static_cast<size_t>(Program::Upscale)];
        plan.fusedSpatial =
            gpu::FuseFilteredOutput(spatial, plan.temporal, sharpen, compatibleTarget, builtins,
                                    plan.blur || plan.bloom || plan.sceneCopy || params.antiAliasing > 0 ||
                                        params.modPost.enabled || packActive || javaActive || PackRunning(),
                                    PERLIN_ENV("PERLIN_NO_POST_FUSION") != nullptr);
        const uint32_t required = (plan.temporal ? 2u : 1u) + unsigned(sharpen) - unsigned(plan.fusedSpatial);
        if ((!plan.temporal && !spatial) || (required && !EnsureUpscaleTargets(required))) {
            plan.fusedSpatial = false;
            plan.temporal = false;
            return;
        }
        const auto addPass = [&](int target, View view) {
            Stage& s = stages.emplace_back();
            s.toScreen = target < 0;
            if (!s.toScreen)
                s.target.color = post.up[target];
            s.target.w = static_cast<uint32_t>(width);
            s.target.h = static_cast<uint32_t>(height);
            s.target.colorFormat = s.toScreen ? screenFormat : colorFormat;
            s.views = {view};
            s.overwrite = true;
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.colorFormat = s.target.colorFormat;
            vd.depthFormat = conduit::format::unknown;
        };
        // Temporal history alternates between slots 0 and 1. Sharpening needs a separate target.
        int resolveTarget = kScreenTarget;
        if (!plan.fusedSpatial || sharpen)
            resolveTarget = plan.temporal ? 1 - post.upHistory : 0;
        addPass(resolveTarget, View::Up0);
        if (sharpen) {
            int sharpenTarget = kScreenTarget;
            if (!plan.fusedSpatial)
                sharpenTarget = plan.temporal ? 2 : 1;
            addPass(sharpenTarget, View::Up1);
        }
    }

    void RenderContext_rhi::PlanOutputStage() {
        Stage out;
        out.toScreen = true;
        out.views = {View::BlurOut};
        out.overwrite = true;
        stages.push_back(std::move(out));
        ViewData& vd = views[static_cast<size_t>(View::BlurOut)];
        vd.colorFormat = gpu.TargetFormat();
        vd.depthFormat = conduit::format::unknown;
    }

    void RenderContext_rhi::PlanPost(const FrameParams& params) {
        const conduit::format colorFormat = WorldColorFormat(javaActive);
        plan = PostPlan{};
        stages.clear();
        shadowStages.clear();
        static const bool noUpscale = PERLIN_ENV("PERLIN_NO_UPSCALE") != nullptr;
        static const bool noSsr = PERLIN_ENV("PERLIN_NO_SSR") != nullptr;
        static const bool noBloom = PERLIN_ENV("PERLIN_NO_BLOOM") != nullptr;
        static const bool noBlur = PERLIN_ENV("PERLIN_NO_BLUR") != nullptr;

        gpu::PostEffectInputs inputs;
        inputs.width = width;
        inputs.height = height;
        inputs.renderScale = params.renderScale;
        inputs.upscaler = params.upscaler;
        inputs.antiAliasing = params.antiAliasing;
        inputs.bloom = params.bloom;
        inputs.motionBlur = params.motionBlur;
        inputs.menuBlur = std::max(params.menuBlur, params.modPost.enabled ? params.modPost.blur : 0.0f);
        // Ground fog reads the depth of the world.
        inputs.modEffect = params.modPost.enabled || (params.groundFog && !PackRunning() && !javaActive);
        inputs.disableUpscale = noUpscale;
        inputs.disableSsr = noSsr;
        inputs.disableBloom = noBloom;
        inputs.disableBlur = noBlur;
        inputs.hasPostProgram = ProgramIndex(Program::Post) >= 0;
        inputs.hasTemporalProgram = ProgramIndex(Program::Temporal) >= 0;
        inputs.hasBloomProgram = ProgramIndex(Program::Bloom) >= 0;
        inputs.postFailed = post.failed;
        inputs.packSceneCopyWanted = packActive && ShaderPack::Instance().Flag("sceneCopy", false);
        inputs.packRunning = PackRunning();
        inputs.javaActive = javaActive;
        inputs.javaChainReady = JavaChainReady();
        auto fx = gpu::ChoosePostEffects(inputs);
        // The presentation image stays on node zero. Use the ordinary stock
        // scene target at the original resolution when no effects are active.
        if (gpu.Caps().features.split_frame && inputs.hasPostProgram && !inputs.postFailed &&
            !inputs.packRunning && !inputs.javaActive && !packActive)
            fx.active = true;
        plan.active = fx.active;
        plan.scaled = fx.scaled;
        plan.temporal = fx.temporal;
        plan.bloom = fx.bloom;
        plan.blur = fx.blur;
        plan.softened = fx.softened;
        plan.sceneCopy = fx.sceneCopy;
        plan.w = fx.w;
        plan.h = fx.h;

        if (!plan.active) {
            TrimPostTargets(false, false, false);
            // When switching into a runtime pack, release the old built-in
            // render targets immediately (different renderer and potentially
            // large allocations). Otherwise keep them warm during brief menu transitions.
            constexpr uint32_t maxInactiveFrames = 120;
            if (post.worldColor && (PackRunning() || post.inactiveFrames >= maxInactiveFrames))
                DestroyPostTargets();
            else if (post.worldColor)
                ++post.inactiveFrames;
            post.histValid = post.sceneValid = false;
            if (!PackRunning() || jpackUpscaler != upscaler::kTemporal)
                post.upHistoryValid = false;
            PlanPackUpscale(params);
            PlanDirectFrame(params);
            return;
        }
        post.inactiveFrames = 0;
        if (!EnsureWorldTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h),
                                plan.temporal || plan.sceneCopy, plan.blur)) {
            PlanDirectFrame(params);
            return;
        }
        if (plan.sceneCopy && !EnsureSceneTargets())
            plan.sceneCopy = false;
        // The final post shader returns directly from its separable menu-blur
        // branch: it never samples bloom, history blending or underwater wobble.
        // Decide after history allocation because that can disable menu blur.
        const bool menuBlurOutput = plan.blur && inputs.menuBlur > 0.01f;
        plan.bloomMasked = plan.bloom && menuBlurOutput;
        plan.bloom = plan.bloom && !menuBlurOutput && EnsureBloomTargets();
        TrimPostTargets(plan.blur, plan.bloom || (menuBlurOutput && fx.bloom), plan.sceneCopy);
        if (!plan.temporal)
            post.upHistoryValid = false;
        ConfigureWorldViews(colorFormat);

        if (JavaChainReady() &&
            !EnsureJavaChainTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h))) {
            PlanDirectFrame(params);
            return;
        }
        Target world;
        world.color = post.worldColor;
        world.depth = post.worldDepth;
        if (javaActive) {
            if (!EnsureJavaAuxTarget(colorFormat))
                return;
            world.color1 = post.javaAux;
            world.color2 = post.javaC4;
            for (View v : kWorldViews) {
                ViewData& vd = views[static_cast<size_t>(v)];
                vd.colorCount = 3;
                vd.colorFormat2 = colorFormat;
                vd.colorFormat1 = colorFormat;
            }
        }
        world.w = static_cast<uint32_t>(plan.w);
        world.h = static_cast<uint32_t>(plan.h);
        world.colorFormat = colorFormat;
        const float clear[4] = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
        PlanWorldStages(world, clear);

        if (JavaChainReady() &&
            EnsureJavaChainTargets(static_cast<uint32_t>(plan.w), static_cast<uint32_t>(plan.h))) {
            plan.finalAA = params.antiAliasing > 0 && ProgramIndex(Program::Upscale) >= 0;
            if ((plan.temporal || plan.finalAA) && ProgramIndex(Program::Upscale) >= 0) {
                const uint32_t w = static_cast<uint32_t>(plan.w), h = static_cast<uint32_t>(plan.h);
                if (post.javaFinalW != w || post.javaFinalH != h)
                    ReleasePostTexture(post.javaFinal);
                if (!post.javaFinal) {
                    post.javaFinal =
                        MakeTarget(gpu, w, h, conduit::format::rgba8_unorm, kColorRt, "java temporal input");
                    if (post.javaFinal)
                        postTextures.push_back(post.javaFinal);
                    post.javaFinalW = w;
                    post.javaFinalH = h;
                    post.upHistoryValid = false;
                }
                plan.finalAA = plan.finalAA && static_cast<bool>(post.javaFinal);
                plan.temporal = plan.temporal && post.javaFinal &&
                                EnsureUpscaleTargets(params.upscaleSharpness > 0.001f ? 3 : 2);
            } else
                plan.temporal = false;
            BuildJavaChainStages();
            if (plan.temporal) {
                PlanUpscaleStages(params, noUpscale, conduit::format::rgba8_unorm);
                ApplyTemporalJitter();
                PlanOutputStage();
            } else {
                post.upHistoryValid = false;
                if (plan.finalAA)
                    PlanOutputStage();
                else
                    ReleasePostTexture(post.javaFinal);
            }
            PlanOverlayStages();
            return;
        }
        if (plan.bloom)
            PlanBloomStages(colorFormat);
        if (plan.blur)
            PlanBlurStage(world, colorFormat);
        PlanUpscaleStages(params, noUpscale, colorFormat);
        // Jitter only after we know a resolve pass and its history targets exist.
        if (plan.temporal)
            ApplyTemporalJitter();
        else
            post.upHistoryValid = false;
        if (!plan.fusedSpatial)
            PlanOutputStage();
        // The final color pass neither tests nor writes depth. Share its color attachment
        // with the hand and clear D32 once at the beginning of the combined pass.
        const bool postOverlay =
            !params.modPost.enabled &&
            gpu::PostOverlay(gpu.Api(), gpu.TargetFormat(),
                             gpu.Caps().adapter.type == conduit::adapter_type::cpu,
                             gpu::SafeModeLevel().load() != 0);
        if ((CanFuseGlesScreen() || postOverlay) && !params.frameGenRequested && AllowPassFusion() &&
            screenDepth && gpu::ScreenPostOutput(stages.back())) {
            Stage& output = stages.back();
            output.useScreenDepth = output.clearDepth = true;
            views[static_cast<size_t>(output.views.front())].depthFormat = conduit::format::d32_float;
        }
        PlanOverlayStages();
    }

    bool RenderContext_rhi::PlanPackUpscale(const FrameParams& params) {
        plan.packUpscale = plan.packSharpen = false;
        static const bool noUpscale = PERLIN_ENV("PERLIN_NO_UPSCALE") != nullptr;
        const float scale = noUpscale ? 1.0f : std::clamp(jpackScale, 0.25f, 1.0f);
        // Runtime packs control their own jitter, motion vectors and temporal history.
        // Use a spatial upscale rather than injecting a second incompatible temporal sequence.
        const bool spatial = !noUpscale && jpackUpscaler != upscaler::kOff && scale < 0.999f;
        const bool aa = params.antiAliasing > 0;
        // Keep a completed image even at native resolution, with AA disabled.
        const bool keepPackImage =
            PackRunning() && ProgramIndex(Program::Upscale) >= 0 && width > 0 && height > 0;
        const auto retirePackImage = [this](uint64_t nextPixels) {
            post.packLowValid = post.packWaiting = post.upHistoryValid = false;
            ReleasePostTexture(post.packDepth);
            if (!post.packLow)
                return;
            const auto api = gpu.Api();
            const uint64_t previousPixels = uint64_t{post.packLowW} * post.packLowH;
            const bool deferred = gpu::PackDirectSampling(api) &&
                                  (!nextPixels || gpu::CanOverlapPackResize(gpu.Dev().query_memory_budget(),
                                                                            previousPixels, nextPixels));
            if (api != conduit::api::webgpu && !deferred)
                gpu.Dev().wait_idle();
            ReleasePostTexture(post.packLow);
            post.packLowW = post.packLowH = 0;
        };
        if (!keepPackImage) {
            retirePackImage(0);
            return false;
        }
        const uint32_t inputWidth = std::max(1u, static_cast<uint32_t>(static_cast<float>(width) * scale));
        const uint32_t inputHeight = std::max(1u, static_cast<uint32_t>(static_cast<float>(height) * scale));
        if (!post.packLow || post.packLowW != inputWidth || post.packLowH != inputHeight) {
            retirePackImage(uint64_t{inputWidth} * inputHeight);
            post.packLow = MakeTarget(gpu, inputWidth, inputHeight, conduit::format::rgba8_unorm, kColorRt,
                                      "pack completed color");
            post.packLowW = post.packLow ? inputWidth : 0;
            post.packLowH = post.packLow ? inputHeight : 0;
            if (!post.packLow)
                return false;
            postTextures.push_back(post.packLow);
        }
        const bool sharpen = spatial && params.upscaleSharpness > 0.001f;
        ReleasePostTexture(post.packDepth);
        post.upHistoryValid = false;
        const bool filter = spatial && (jpackUpscaler != upscaler::kBilinear || sharpen);
        const uint32_t intermediates =
            (filter && (sharpen || aa) ? 1u : 0u) + (filter && sharpen && aa ? 1u : 0u);
        if (intermediates && !EnsureUpscaleTargets(intermediates))
            return false;
        plan.packUpscale = true;
        plan.packSharpen = filter && sharpen;
        plan.packSpatial = filter;
        plan.finalAA = aa;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const auto add = [&](View view, int target) {
            Stage& s = stages.emplace_back();
            s.views = {view};
            s.overwrite = true;
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.depthFormat = conduit::format::unknown;
            vd.colorFormat = target < 0 ? gpu.TargetFormat() : kPostColor;
            if (target < 0) {
                s.toScreen = true;
                s.clearColor = true;
            } else {
                s.target.color = post.up[target];
                s.target.w = W;
                s.target.h = H;
                s.target.colorFormat = kPostColor;
            }
        };
        if (filter) {
            add(View::Up0, (sharpen || aa) ? 0 : kScreenTarget);
            if (sharpen)
                add(View::Up1, aa ? 1 : kScreenTarget);
        }
        if (aa || !filter)
            PlanOutputStage();
        return true;
    }

    void RenderContext_rhi::RecordPackUpscale() {
        if (!post.packLow || !jpackGathered)
            return;
        if (plan.temporal) {
            RecordTemporalOutput(RecordUpscale(post.packLow, post.packLowW, post.packLowH));
            return;
        }
        const FrameParams& params = frame;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const float sharp = std::clamp(params.upscaleSharpness, 0.0f, 1.0f);
        const float mode = gpu::upscale_shader::SpatialMode(jpackUpscaler);
        const auto pass = [&](View view, conduit::texture_handle from, float m, uint32_t fromW,
                              uint32_t fromH, conduit::format format) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_up", m, sharp, 0.0f, 0.0f);
            uni.Vec4("u_upSize", static_cast<float>(fromW), static_cast<float>(fromH), static_cast<float>(W),
                     static_cast<float>(H));
            BindTexture("s_cur", from, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Upscale, format, W, H, false);
            ResetBindings();
        };
        conduit::texture_handle shown = post.packLow;
        if (plan.packSpatial) {
            pass(View::Up0, post.packLow, mode, post.packLowW, post.packLowH,
                 (plan.packSharpen || plan.finalAA) ? kPostColor : gpu.TargetFormat());
            if (plan.packSharpen) {
                pass(View::Up1, post.up[0], gpu::upscale_shader::kSharpen, W, H,
                     plan.finalAA ? kPostColor : gpu.TargetFormat());
                shown = post.up[1];
            } else
                shown = post.up[0];
        }
        if (plan.finalAA || !plan.packSpatial)
            RecordTemporalOutput(shown);
    }

    void RenderContext_rhi::RecordTemporalOutput(conduit::texture_handle source) {
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_up", gpu::upscale_shader::kBilinear, 0.0f, static_cast<float>(frame.antiAliasing), 0.0f);
        const auto* src = gpu.Dev().get_desc(source);
        uni.Vec4("u_upSize", static_cast<float>(src ? src->width : W),
                 static_cast<float>(src ? src->height : H), static_cast<float>(W), static_cast<float>(H));
        BindTexture("s_cur", source, gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::BlurOut, Program::Upscale, gpu.TargetFormat(), W, H, false);
        ResetBindings();
    }

    bool RenderContext_rhi::PrepareEditorPreview(conduit::texture_handle image) {
        if (offscreen || editorPreviewRect[2] <= 1 || editorPreviewRect[3] <= 1) {
            ReleasePostTexture(editorPreviewColor);
            return false;
        }
        const auto* desc = gpu.Dev().get_desc(image);
        const uint32_t W = gpu.TargetWidth(), H = gpu.TargetHeight();
        const auto format = gpu.TargetFormat();
        if (!desc || ProgramIndex(Program::Upscale) < 0 || !W || !H ||
            (!conduit::has(desc->usage, conduit::texture_usage::copy_src) &&
             gpu.Api() != conduit::api::d3d12) ||
            !conduit::has(gpu.Caps().format_support(format), conduit::format_use::sampled))
            return false;
        const int x = std::clamp(editorPreviewRect[0], 0, static_cast<int>(W) - 1);
        const int y = std::clamp(editorPreviewRect[1], 0, static_cast<int>(H) - 1);
        const uint32_t w = std::clamp(editorPreviewRect[2], 1, static_cast<int>(W) - x);
        const uint32_t h = std::clamp(editorPreviewRect[3], 1, static_cast<int>(H) - y);
        if (!editorPreviewColor || editorPreviewW != W || editorPreviewH != H ||
            editorPreviewFormat != format) {
            ReleasePostTexture(editorPreviewColor);
            editorPreviewColor = MakeTarget(
                gpu, W, H, format, conduit::texture_usage::sampled | conduit::texture_usage::copy_dst,
                "replay editor preview");
            editorPreviewW = W;
            editorPreviewH = H;
            editorPreviewFormat = format;
        }
        if (!editorPreviewColor)
            return false;
        ResetBindings();
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_up", gpu::upscale_shader::kBicubic, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_upSize", static_cast<float>(W), static_cast<float>(H), static_cast<float>(w),
                 static_cast<float>(h));
        BindTexture("s_cur", editorPreviewColor, gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::ReplayPreview, Program::Upscale, format, w, h, false);
        auto& view = views[static_cast<size_t>(View::ReplayPreview)];
        view.x = static_cast<uint32_t>(x);
        view.y = static_cast<uint32_t>(y);
        return !view.draws.empty();
    }

    void RenderContext_rhi::InsertEditorPreview(const Target& screen) {
        const auto it = std::find_if(stages.begin(), stages.end(), [](const Stage& s) {
            return s.kind == Stage::Kind::Pass &&
                   std::find(s.views.begin(), s.views.end(), View::Top) != s.views.end();
        });
        if (it == stages.end())
            return;
        const auto index = it - stages.begin();
        Stage copy;
        copy.kind = Stage::Kind::Copy;
        copy.copySrc = screen.color;
        copy.copyDst = editorPreviewColor;
        copy.copyW = screen.w;
        copy.copyH = screen.h;
        Stage preview;
        preview.toScreen = true;
        preview.target = screen;
        preview.target.depth = {};
        preview.clearColor = true;
        preview.clear[0] = preview.clear[1] = preview.clear[2] = .065f;
        preview.views = {View::ReplayPreview};
        stages.insert(stages.begin() + index, std::move(copy));
        stages.insert(stages.begin() + index + 1, std::move(preview));
    }

    bool RenderContext_rhi::EnsureBackdrop() {
        const uint32_t w = gpu.TargetWidth(), h = gpu.TargetHeight();
        if (!w || !h || ProgramIndex(Program::Upscale) < 0 ||
            !conduit::has(gpu.Caps().format_support(gpu.TargetFormat()), conduit::format_use::sampled))
            return false;
        backdropIdle = 0;
        if (backdrop[0] && backdropW == w && backdropH == h)
            return true;
        ReleaseBackdrop();
        for (int level = 0; level < kBackdropLevels; ++level) {
            auto& target = backdrop[static_cast<size_t>(level)];
            target = MakeTarget(gpu, w >> level, h >> level, gpu.TargetFormat(), kColorRt, "ui backdrop");
            if (!target) {
                ReleaseBackdrop();
                return false;
            }
            postTextures.push_back(target);
        }
        backdropW = w;
        backdropH = h;
        return true;
    }

    void RenderContext_rhi::ReleaseBackdrop() {
        for (auto& target : backdrop)
            ReleasePostTexture(target);
        backdropW = backdropH = 0;
    }

    namespace {
        constexpr View kBackdropViews[] = {View::Backdrop1, View::Backdrop2, View::Backdrop3,
                                           View::Backdrop4};

        uint32_t LevelSize(uint32_t full, int level) {
            return std::max(1u, full >> level);
        }
    }

    // Records the smaller copies. Draws are only taken while the frame is open.
    void RenderContext_rhi::PrepareBackdrop() {
        const auto wanted = [this](View view) {
            return !views[static_cast<size_t>(view)].draws.empty();
        };
        if (!wanted(View::GuiOver) && !wanted(View::TopOver)) {
            if (backdrop[0] && ++backdropIdle > 600)
                ReleaseBackdrop();
            return;
        }
        if (!backdrop[0])
            return;
        ResetBindings();
        for (int level = 1; level < kBackdropLevels; ++level) {
            const uint32_t w = LevelSize(backdropW, level), h = LevelSize(backdropH, level);
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_up", gpu::upscale_shader::kBilinear, 0.0f, 0.0f, 0.0f);
            uni.Vec4("u_upSize", static_cast<float>(LevelSize(backdropW, level - 1)),
                     static_cast<float>(LevelSize(backdropH, level - 1)), static_cast<float>(w),
                     static_cast<float>(h));
            BindTexture("s_cur", backdrop[static_cast<size_t>(level - 1)], gpu::SamplerKind::LinearClamp);
            FullscreenPass(kBackdropViews[level - 1], Program::Upscale, gpu.TargetFormat(), w, h, false);
        }
        ResetBindings();
    }

    void RenderContext_rhi::InsertBackdrop(const Target& screen) {
        const auto draws = [this](View view) -> auto& {
            return views[static_cast<size_t>(view)].draws;
        };
        if (draws(View::GuiOver).empty() && draws(View::TopOver).empty())
            return;
        const auto* desc = gpu.Dev().get_desc(screen.color);
        const bool readable = desc && (conduit::has(desc->usage, conduit::texture_usage::copy_src) ||
                                       gpu.Api() == conduit::api::d3d12);
        if (!readable || !backdrop[0]) {
            draws(View::GuiOver).clear();
            draws(View::TopOver).clear();
            return;
        }
        std::vector<Stage> copies;
        Stage copy;
        copy.kind = Stage::Kind::Copy;
        copy.copySrc = screen.color;
        copy.copyDst = backdrop[0];
        copy.copyW = std::min(screen.w, backdropW);
        copy.copyH = std::min(screen.h, backdropH);
        copies.push_back(std::move(copy));
        for (int level = 1; level < kBackdropLevels; ++level) {
            Stage down;
            down.target.color = backdrop[static_cast<size_t>(level)];
            down.target.w = LevelSize(backdropW, level);
            down.target.h = LevelSize(backdropH, level);
            down.target.colorFormat = gpu.TargetFormat();
            down.clearColor = true;
            down.views = {kBackdropViews[level - 1]};
            copies.push_back(std::move(down));
        }
        for (const View base : {View::Gui, View::Top}) {
            const View over = BackdropView(base);
            if (draws(over).empty())
                continue;
            size_t index = 0, split = 0;
            for (size_t i = 0; i < stages.size(); ++i) {
                const auto at = std::ranges::find(stages[i].views, base);
                if (stages[i].kind != Stage::Kind::Pass || !stages[i].toScreen || at == stages[i].views.end())
                    continue;
                index = i;
                split = static_cast<size_t>(at - stages[i].views.begin()) + 1;
            }
            if (!split) {
                draws(over).clear();
                continue;
            }
            Stage rest = stages[index];
            rest.clearColor = rest.overwrite = false;
            rest.views.assign(stages[index].views.begin() + static_cast<ptrdiff_t>(split),
                              stages[index].views.end());
            rest.views.insert(rest.views.begin(), over);
            stages[index].views.resize(split);
            const auto next = stages.begin() + static_cast<ptrdiff_t>(index) + 1;
            stages.insert(stages.insert(next, copies.begin(), copies.end()) +
                              static_cast<ptrdiff_t>(copies.size()),
                          std::move(rest));
        }
    }

    // Records the passes of plugins. InsertModGrade puts them into the frame.
    void RenderContext_rhi::PrepareModGrade() {
        const auto& grade = frame.modGrade;
        const bool fog = frame.groundFog && plan.active && post.worldDepth && !PackRunning() && !javaActive;
        if ((!grade.enabled && !fog) || ProgramIndex(Program::ModGrade) < 0)
            return;
        if (fog) {
            const glm::mat4 back = glm::inverse(glm::make_mat4(
                frame.hasRelativeViewProjection ? frame.relativeViewProjection : frame.skyViewProjection));
            const auto wayTo = [&](float x, float y) {
                const glm::vec4 a = back * glm::vec4(x, y, 0.25f, 1.0f),
                                b = back * glm::vec4(x, y, 0.75f, 1.0f);
                const glm::vec3 way = glm::vec3(b) / b.w - glm::vec3(a) / a.w;
                return glm::normalize(way);
            };
            glm::vec3 middle = wayTo(0, 0);
            if (glm::dot(middle, glm::vec3(frame.playerLook[0], frame.playerLook[1], frame.playerLook[2])) <
                0)
                middle = -middle;
            // Points one block in front of the eye.
            const auto ahead = [&](float x, float y) {
                const glm::vec3 way = wayTo(x, y);
                return way / glm::dot(way, middle);
            };
            const glm::vec3 right = ahead(1, 0) - middle, up = ahead(0, 1) - middle;
            constexpr float kDensity = 0.05f;
            uni.Vec4("u_groundFog", frame.groundFogTop, kDensity, frame.cameraNear, frame.cameraFar);
            uni.Vec4("u_groundColor", frame.fogColor[0], frame.fogColor[1], frame.fogColor[2], 1.0f);
            uni.Vec4("u_rayMiddle", middle.x, middle.y, middle.z, 0.0f);
            uni.Vec4("u_rayRight", right.x, right.y, right.z, 0.0f);
            uni.Vec4("u_rayUp", up.x, up.y, up.z, 0.0f);
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            BindTexture("s_depth", post.worldDepth, gpu::SamplerKind::PointClamp);
            ViewData& view = views[static_cast<size_t>(View::GroundFog)];
            view.x = view.y = 0;
            view.w = static_cast<uint32_t>(plan.w);
            view.h = static_cast<uint32_t>(plan.h);
            view.colorFormat = post.worldFormat;
            view.depthFormat = conduit::format::unknown;
            DrawState state = Base(Program::ModGrade, false, false, conduit::compare_op::always);
            state.layout = gpu::VertexLayout::Position;
            state.mask = conduit::color_mask::rgb;
            state.cull = conduit::cull_mode::none;
            state.blend = true;
            state.srcColor = conduit::blend_factor::src_alpha;
            state.dstColor = conduit::blend_factor::inv_src_alpha;
            Submit(View::GroundFog, state, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
            ResetBindings();
        }
        if (grade.enabled && EnsureBackdrop()) {
            ResetBindings();
            uni.Vec4("u_groundColor", 0.0f, 0.0f, 0.0f, 0.0f);
            uni.Vec4("u_gradeBasic", grade.hue, grade.saturation, grade.brightness, grade.contrast);
            uni.Vec4("u_gradeMore", grade.gamma, grade.temperature, grade.grain, grade.chromatic);
            uni.Vec4("u_gradeShape", grade.vignette, grade.softness, grade.sharpen, grade.pixelate);
            uni.Vec4("u_gradeTint", grade.tint[0], grade.tint[1], grade.tint[2],
                     std::fmod(frame.timeSeconds, 1000.0f));
            uni.Vec4("u_gradeVignette", grade.vignetteColor[0], grade.vignetteColor[1],
                     grade.vignetteColor[2], 1.0f);
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_viewRect", 0.0f, 0.0f, static_cast<float>(backdropW), static_cast<float>(backdropH));
            BindTexture("s_cur", backdrop[0], gpu::SamplerKind::LinearClamp);
            BindTexture("s_depth", gpu.White2D(), gpu::SamplerKind::PointClamp);
            FullscreenPass(View::ModGrade, Program::ModGrade, gpu.TargetFormat(), backdropW, backdropH,
                           false);
            ResetBindings();
        }
    }

    void RenderContext_rhi::InsertModGrade(const Target& screen) {
        const auto recorded = [this](View view) -> auto& {
            return views[static_cast<size_t>(view)].draws;
        };
        // Fog belongs to the world, so it comes before bloom and the other effects.
        if (!recorded(View::GroundFog).empty())
            for (size_t i = stages.size(); i-- > 0;) {
                if (stages[i].kind != Stage::Kind::Pass || stages[i].target.color != post.worldColor)
                    continue;
                Stage pass;
                pass.target = stages[i].target;
                pass.target.depth = {};
                pass.views = {View::GroundFog};
                stages.insert(stages.begin() + static_cast<ptrdiff_t>(i) + 1, std::move(pass));
                break;
            }
        if (recorded(View::ModGrade).empty())
            return;
        const auto* desc = gpu.Dev().get_desc(screen.color);
        if (!backdrop[0] || !desc ||
            !(conduit::has(desc->usage, conduit::texture_usage::copy_src) ||
              gpu.Api() == conduit::api::d3d12))
            return;
        // Where the stage begins that draws the first of these views.
        const auto splitBefore = [&](std::initializer_list<View> firsts) {
            for (size_t i = 0; i < stages.size(); ++i) {
                if (stages[i].kind != Stage::Kind::Pass || !stages[i].toScreen)
                    continue;
                const auto at = std::ranges::find_first_of(stages[i].views, firsts);
                if (at == stages[i].views.end())
                    continue;
                if (at == stages[i].views.begin())
                    return i;
                Stage rest = stages[i];
                rest.clearColor = rest.overwrite = false;
                rest.views.assign(at, stages[i].views.end());
                stages[i].views.erase(at, stages[i].views.end());
                stages.insert(stages.begin() + static_cast<ptrdiff_t>(i) + 1, std::move(rest));
                return i + 1;
            }
            return stages.size();
        };
        const auto insert = [&](size_t at, View view) {
            Stage copy;
            copy.kind = Stage::Kind::Copy;
            copy.copySrc = screen.color;
            copy.copyDst = backdrop[0];
            copy.copyW = std::min(screen.w, backdropW);
            copy.copyH = std::min(screen.h, backdropH);
            Stage pass;
            pass.toScreen = pass.overwrite = true;
            pass.target = screen;
            pass.target.depth = {};
            pass.views = {view};
            const auto where = stages.begin() + static_cast<ptrdiff_t>(at);
            stages.insert(stages.insert(where, std::move(copy)) + 1, std::move(pass));
        };
        {
            const auto& grade = frame.modGrade;
            const size_t at = grade.ui     ? stages.size()
                              : grade.hand ? splitBefore({View::Gui, View::GuiOver, View::HudDoll,
                                                          View::Debug, View::Doll, View::Top, View::ExportUi})
                                           : splitBefore({View::Hand});
            insert(at, View::ModGrade);
        }
    }
}
