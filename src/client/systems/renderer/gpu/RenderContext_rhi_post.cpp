#include "client/systems/renderer/gpu/passes/PostTargets.hpp"
#include "client/systems/renderer/gpu/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/DrawPartition.hpp"
#include "client/systems/renderer/gpu/PassFusionSearch.hpp"
#include "client/systems/renderer/gpu/FrameGenQuality.hpp"
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/PostEffects.hpp"
#include "client/systems/renderer/gpu/MenuBlurKernel.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"

#include "client/systems/resources/ShaderPack.hpp"
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"

namespace perlin {
    using namespace post;
    namespace {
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
        stages.push_back(world);
    }

    void RenderContext_rhi::PlanOverlayStages() {
        Stage hand;
        hand.toScreen = hand.useScreenDepth = hand.clearDepth = true;
        // The HUD paper doll is drawn after the rest of the HUD and before the debug screen;
        // SplitOverlayStages gives it a depth buffer of its own on the frames that draw it.
        hand.views = {View::Hand, View::Gui, View::HudDoll, View::Debug};
        stages.push_back(hand);
        Stage top;
        top.toScreen = top.useScreenDepth = top.clearDepth = true;
        top.views = {View::Doll, View::Top, View::ExportUi};
        stages.push_back(top);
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
                const auto uiOnly = [](View v) {
                    return v == View::HudDoll || v == View::Debug || v == View::Doll || v == View::Top ||
                           v == View::ExportUi;
                };
                if (s.toScreen && !s.clearColor && !s.views.empty() &&
                    std::all_of(s.views.begin(), s.views.end(), uiOnly)) {
                    size_t draws = 0;
                    for (View v : s.views)
                        draws += views[static_cast<size_t>(v)].draws.size();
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
            stages.push_back(opaque);
            post.sceneValid = true;
            views[static_cast<size_t>(View::Late)].colorCount = 2;
        } else if (plan.sceneCopy) {
            opaque.views = {View::World, View::Entity};
            stages.push_back(opaque);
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
            stages.push_back(copyDepth);
            Stage late;
            late.target = world;
            late.views = {View::Late};
            stages.push_back(late);
            post.sceneValid = true;
        } else {
            opaque.views = {View::World, View::Entity, View::Late};
            stages.push_back(opaque);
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
            Stage s;
            s.target.color = post.bloom[pass.target];
            s.target.w = post.bloomW[pass.target];
            s.target.h = post.bloomH[pass.target];
            s.target.colorFormat = colorFormat;
            s.views = {pass.view};
            s.clearColor = !pass.additive;
            stages.push_back(s);
            ViewData& vd = views[static_cast<size_t>(pass.view)];
            vd.colorFormat = colorFormat;
            vd.depthFormat = conduit::format::unknown;
        }
    }

    void RenderContext_rhi::PlanBlurStage(const Target& world, conduit::format colorFormat) {
        Stage s;
        s.target.color = post.hist[1 - post.read];
        s.target.w = world.w;
        s.target.h = world.h;
        s.target.colorFormat = colorFormat;
        s.views = {View::Blur};
        s.overwrite = true;
        stages.push_back(s);
        ViewData& vd = views[static_cast<size_t>(View::Blur)];
        vd.colorFormat = colorFormat;
        vd.depthFormat = conduit::format::unknown;
    }

    void RenderContext_rhi::PlanUpscaleStages(const FrameParams& params, bool noUpscale,
                                              conduit::format colorFormat) {
        const bool spatial = !plan.temporal && plan.scaled && params.upscaler != 0 &&
                             (params.upscaler != 4 || params.upscaleSharpness > 0.001f) && !noUpscale &&
                             ProgramIndex(Program::Upscale) >= 0;
        const bool sharpen = params.upscaleSharpness > 0.001f && ProgramIndex(Program::Upscale) >= 0;
        const auto screenFormat = gpu.TargetFormat();
        const bool native = gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan;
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
        if (!((plan.temporal || spatial) && (!required || EnsureUpscaleTargets(required)))) {
            plan.fusedSpatial = false;
            plan.temporal = false;
            return;
        }
        const auto addPass = [&](int target, View view) {
            Stage s;
            s.toScreen = target < 0;
            if (!s.toScreen)
                s.target.color = post.up[target];
            s.target.w = static_cast<uint32_t>(width);
            s.target.h = static_cast<uint32_t>(height);
            s.target.colorFormat = s.toScreen ? screenFormat : colorFormat;
            s.views = {view};
            s.overwrite = true;
            stages.push_back(s);
            ViewData& vd = views[static_cast<size_t>(view)];
            vd.colorFormat = s.target.colorFormat;
            vd.depthFormat = conduit::format::unknown;
        };
        addPass(plan.fusedSpatial && !sharpen ? -1 : plan.temporal ? 1 - post.upHistory : 0, View::Up0);
        if (sharpen)
            addPass(plan.fusedSpatial ? -1 : plan.temporal ? 2 : 1, View::Up1);
    }

    void RenderContext_rhi::PlanOutputStage() {
        Stage out;
        out.toScreen = true;
        out.views = {View::BlurOut};
        out.overwrite = true;
        stages.push_back(out);
        ViewData& vd = views[static_cast<size_t>(View::BlurOut)];
        vd.colorFormat = gpu.TargetFormat();
        vd.depthFormat = conduit::format::unknown;
    }

    void RenderContext_rhi::PlanPost(const FrameParams& params) {
        const conduit::format colorFormat =
            javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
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
        inputs.modEffect = params.modPost.enabled;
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
        const gpu::PostEffects fx = gpu::ChoosePostEffects(inputs);
        plan.active = fx.active;
        plan.scaled = fx.scaled;
        plan.temporal = fx.temporal;
        plan.bloom = fx.bloom;
        plan.blur = fx.blur;
        plan.sceneCopy = fx.sceneCopy;
        plan.w = fx.w;
        plan.h = fx.h;

        if (!plan.active) {
            TrimPostTargets(false, false, false);
            // When switching into a runtime pack, release the old built-in
            // render targets immediately (different renderer and potentially
            // large allocations). Otherwise keep them warm during brief menu transitions.
            if (post.worldColor && (PackRunning() || post.inactiveFrames >= 120))
                DestroyPostTargets();
            else if (post.worldColor)
                ++post.inactiveFrames;
            post.histValid = post.sceneValid = false;
            if (!PackRunning() || jpackUpscaler != 3)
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
        PlanOverlayStages();
    }

    bool RenderContext_rhi::PlanPackUpscale(const FrameParams& params) {
        plan.packUpscale = plan.packSharpen = false;
        static const bool noUpscale = PERLIN_ENV("PERLIN_NO_UPSCALE") != nullptr;
        const float scale = noUpscale ? 1.0f : std::clamp(jpackScale, 0.25f, 1.0f);
        const bool temporal = !noUpscale && jpackUpscaler == 3 && ProgramIndex(Program::Temporal) >= 0;
        const bool spatial = !noUpscale && jpackUpscaler != 0 && scale < 0.999f;
        const bool aa = params.antiAliasing > 0;
        const bool want = PackRunning() && (spatial || (!noUpscale && temporal) || aa) &&
                          ProgramIndex(Program::Upscale) >= 0 && width > 0 && height > 0;
        if (!want) {
            ReleasePostTexture(post.packDepth);
            post.upHistoryValid = false;
            if (post.packLow) {
                if (gpu.Api() != conduit::api::webgpu)
                    gpu.Dev().wait_idle();
                postTextures.erase(std::remove(postTextures.begin(), postTextures.end(), post.packLow),
                                   postTextures.end());
                gpu.DestroyTexture(post.packLow);
                post.packLow = {};
                post.packLowW = post.packLowH = 0;
            }
            return false;
        }
        const uint32_t iw = std::max(1u, static_cast<uint32_t>(static_cast<float>(width) * scale));
        const uint32_t ih = std::max(1u, static_cast<uint32_t>(static_cast<float>(height) * scale));
        if (!post.packLow || post.packLowW != iw || post.packLowH != ih) {
            ReleasePostTexture(post.packDepth);
            post.upHistoryValid = false;
            if (post.packLow) {
                if (gpu.Api() != conduit::api::webgpu)
                    gpu.Dev().wait_idle();
                postTextures.erase(std::remove(postTextures.begin(), postTextures.end(), post.packLow),
                                   postTextures.end());
                gpu.DestroyTexture(post.packLow);
            }
            post.packLow =
                MakeTarget(gpu, iw, ih, conduit::format::rgba8_unorm, kColorRt, "pack low resolution");
            post.packLowW = post.packLow ? iw : 0;
            post.packLowH = post.packLow ? ih : 0;
            if (!post.packLow)
                return false;
            postTextures.push_back(post.packLow);
        }
        const bool sharpen = (spatial || temporal) && params.upscaleSharpness > 0.001f;
        if (temporal) {
            if (!post.packDepth) {
                post.packDepth =
                    MakeTarget(gpu, iw, ih, kPostDepth,
                               conduit::texture_usage::depth_target | conduit::texture_usage::sampled,
                               "pack temporal depth");
                if (post.packDepth)
                    postTextures.push_back(post.packDepth);
                post.upHistoryValid = false;
            }
            if (post.packDepth && EnsureUpscaleTargets(sharpen ? 3 : 2)) {
                plan.packUpscale = plan.temporal = true;
                plan.w = static_cast<int>(iw);
                plan.h = static_cast<int>(ih);
                PlanUpscaleStages(params, noUpscale, conduit::format::rgba8_unorm);
                const auto j = gpu::JitterFor(post.frameIndex++, plan.w, plan.h, kOrigin > 0.5f);
                plan.jitter[0] = j.clip[0];
                plan.jitter[1] = j.clip[1];
                plan.jitterUv[0] = j.uv[0];
                plan.jitterUv[1] = j.uv[1];
                PlanOutputStage();
                return true;
            }
        }
        ReleasePostTexture(post.packDepth);
        post.upHistoryValid = false;
        const bool filter = spatial && (jpackUpscaler != 4 || sharpen);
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
            Stage s;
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
            stages.push_back(s);
        };
        if (filter) {
            add(View::Up0, (sharpen || aa) ? 0 : -1);
            if (sharpen)
                add(View::Up1, aa ? 1 : -1);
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
        const float mode = jpackUpscaler == 1 ? 0.0f : jpackUpscaler == 4 ? 3.0f : 1.0f;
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
                pass(View::Up1, post.up[0], 2.0f, W, H, plan.finalAA ? kPostColor : gpu.TargetFormat());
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
        uni.Vec4("u_up", 3.0f, 0.0f, static_cast<float>(frame.antiAliasing), 0.0f);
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
        uni.Vec4("u_up", 0.0f, 0.0f, 0.0f, 0.0f);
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

}
