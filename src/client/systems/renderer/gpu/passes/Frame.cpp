#include "client/systems/renderer/gpu/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/DynamicLightBound.hpp"
#include "client/systems/renderer/gpu/UiTexturePolicy.hpp"
#include "client/systems/renderer/gpu/DirectDrawOffsets.hpp"
#include <thread>
#include "client/systems/renderer/gpu/InstanceCoalescing.hpp"
#include <chrono>
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/QueueOverlapPolicy.hpp"
#include "client/systems/renderer/gpu/CullWorkPolicy.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include "client/systems/renderer/gpu/PostEffects.hpp"
#include "util/GraphicsDebugger.hpp"

#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/systems/resources/BundledShaderPack.hpp"
#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "client/systems/gfx/MaterialDb.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include <conduit/render_profile.hpp>
#include <conduit/submission.hpp>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/RenderWorkerBudget.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
// clang-format off
EM_JS(void, perlin_web_gpu_ready, (int ready), {
    if (Module.perlinGpuFrameReady)
        Module.perlinGpuFrameReady(!!ready);
});
// clang-format on
// clang-format off
EM_JS(int, perlin_web_gpu_slot_ready, (int depth), {
    return Module['perlinWebGpuFrameReady'] ? Module['perlinWebGpuFrameReady'](depth) : -1;
});
// clang-format on
// clang-format off
EM_JS(int, perlin_web_java_pack_status, (int active), {
    var failed = !!Module.perlinJavaPackValidationFailed && !!Module.perlinJavaPackActive;
    Module.perlinJavaPackValidationFailed = false;
    Module.perlinJavaPackActive = !!active;
    return failed && active ? 1 : 0;
});
// clang-format on

#endif
namespace perlin {
    void RenderContext_rhi::SavePipelineCache() {
        if (!PERLIN_ENV("PERLIN_NO_PIPELINE_CACHE"))
            gpu.SavePipelineCache();
    }

    bool RenderContext_rhi::FrameSlotReady() {
#ifdef __EMSCRIPTEN__
        if (initialized && gpu.Api() == conduit::api::webgpu) {
            // Continue pumping the backend's callback queue, but do not stall
            // on a C callback that has not been dispatched after the browser
            // has already completed every submission using the ring slot.
            bool nativeReady = true;
#ifdef CONDUIT_FRAME_SLOT_READINESS_ABI
            if (auto ready = gpu.Dev().next_frame_ready())
                nativeReady = *ready;
#endif
            const int browserReady = perlin_web_gpu_slot_ready(static_cast<int>(gpu.Frames()));
            const bool ready = browserReady < 0 ? nativeReady : browserReady != 0;
            if (ready && !nativeReady) {
                static bool reported = false;
                if (!reported) {
                    reported = true;
                    Log("webgpu", "browser queue completed; recovering from delayed backend fence callback");
                }
            }
            perlin_web_gpu_ready(ready ? 1 : 0);
            return ready;
        }
#endif
        return true;
    }

    void RenderContext_rhi::BeginFrame(const FrameParams& paramsIn) {
        indexedAtlasPrepared = false;
        editorPreviewRect = {};
        if (!initialized)
            return;
        lateSkyFrame = false;
        terrainTimingSample = {};
        tunerSample = {};
        terrainPrepass = false;
        terrainPreparationMs = 0;
        if (++pipelineSaveCounter % 7200 == 1800)
            SavePipelineCache();
        if (shaderReloadPending)
            ReloadShaders();
#ifdef __EMSCRIPTEN__
        if (perlin_web_java_pack_status(gpu.Api() == conduit::api::webgpu && jpack && jpackError.empty())) {
            jpackError = "browser WebGPU rejected a shader pack GPU operation (see browser console)";
            jpackReady = false;
            Log("javapack", "{}; using normal renderer", jpackError);
        }
#endif
        if (jpack && jpackReady && gpu.Api() == conduit::api::webgpu && !jpack->Error().empty()) {
            jpackError = jpack->Error();
            jpackReady = false;
            Log("javapack", "WebGPU pack disabled: {} (using normal renderer)", jpackError);
        }
        if (jpack && !jpackReady && jpackError.empty()) {
            static uint32_t waitFrames = 0;
            const int left = jpack->WarmUp();
            if (left == 0 && !jpack->TerrainUsable()) {
                jpackError =
                    !jpack->Error().empty()
                        ? jpack->Error()
                        : "the shader pack's terrain program failed to compile (see [jshader] lines above)";
                Log("javapack", "{}", jpackError);
            } else if (left == 0) {
                jpackReady = true;
                Log("javapack", "shaders ready");
            } else if (++waitFrames % 120 == 1) {
                Log("javapack", "compiling shaders, {} left (using the normal renderer meanwhile)", left);
            }
        }
        jpackShadowQuality = paramsIn.shadowQuality;

        FrameParams packParams;
        const FrameParams* chosen = &paramsIn;
        if (PackRunning()) {
            packParams = paramsIn;

            jpackScale =
                paramsIn.upscaler != 0 && !PERLIN_ENV("PERLIN_NO_UPSCALE") ? paramsIn.renderScale : 1.0f;
            jpackUpscaler = paramsIn.upscaler;
            packParams.renderScale = 1.0f;
            packParams.upscaler = 0;
            packParams.motionBlur = 0.0f;
            packParams.bloom = 0.0f;
            packParams.menuBlur = 0.0f;
            packParams.shadowQuality = 0;
            chosen = &packParams;
        }
        const FrameParams& params = *chosen;
        jpackGathered = false;
        {
            std::string request;
            {
                std::lock_guard lock(switchMutex);
                request.swap(requestedSwitch);
            }

            static const int rebuildEvery = [] {
                const char* v = std::getenv("PERLIN_DEV_REBUILD_FRAMES");
                return v ? std::max(0, std::atoi(v)) : 0;
            }();
            static int rebuildCountdown = rebuildEvery;

            static const bool rebuildOnce = std::getenv("PERLIN_DEV_REBUILD_ONCE") != nullptr;
            if (rebuildEvery > 0 && --rebuildCountdown <= 0) {
                rebuildCountdown = rebuildOnce ? INT32_MAX : rebuildEvery;
                if (!RebuildDevice(conduit::api_id(gpu.Api())))
                    Log("render", "developer rebuild did not run (frame open: {})", frameOpen);
            } else if (!request.empty())
                ApplySwitchTo(request);
        }
        int w = 0, h = 0;
        if (surface && (!offscreen || surface->IsHeadless()))
            surface->GetFramebufferSize(w, h);
        else {
            w = width;
            h = height;
        }
        if (forcedW > 0 && forcedH > 0) {
            w = forcedW;
            h = forcedH;
        }
        bool drawable = offscreen || (w > 0 && h > 0 && !surface->WindowMinimized());
        const bool nativeChanged = !offscreen && drawable && surface->TakeSurfaceChanged();
        if (nativeChanged) {
            const NativeWindowInfo native = surface->GetNativeWindowInfo();
            if (!native.window) {
                drawable = false;
                gpu.InvalidateSurface();
            } else {
                gpu.SetWindow({native.window, native.display, native.wayland}, native.lifetime);
                settings.window = {native.window, native.display, native.wayland};
                settings.windowLifetime = native.lifetime;
                nativeWindow = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.window));
                nativeDisplay = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.display));
            }
        }
        if (drawable)
            ApplyPresentMode();
#ifdef __EMSCRIPTEN__
        webFrameDrawable = drawable && !offscreen && gpu.Api() == conduit::api::webgpu;
        webFrameRendered = false;
#endif
        frameSurfaceReady =
            gpu.PrepareSurface(static_cast<uint32_t>(std::max(0, w)), static_cast<uint32_t>(std::max(0, h)),
                               drawable, nativeChanged);
        gpu.BeginFrame();
        // Vulkan can recreate a chain during acquire(). Acquire before sizing attachments and
        // planning passes; never combine an old depth target with a new swapchain image.
        frameAcquireEarly =
            !offscreen && (gpu.Api() == conduit::api::vulkan || gpu.Api() == conduit::api::webgpu);
        frameImage = {};
        frameImageReady = frameSurfaceReady && (!frameAcquireEarly || gpu.AcquireImage(frameImage));
        width = static_cast<int>(gpu.TargetWidth());
        height = static_cast<int>(gpu.TargetHeight());
        frameTargetFormat = gpu.TargetFormat();
        frameTargetsReady = CreateScreenTargets();
        FinishReadbacks();
        ReleaseFrameMeshes();
        BeginSkinFrame();
        // Uniform-ring entries are keyed by the monotonic device frame number.
        gpuCullFrame = fixedCullFrame = false;
        frameOpen = true;
        frame = params;
        if (jpack)
            jpack->SetFluidTiles(static_cast<int>(params.waterTile), static_cast<int>(params.waterFlowTile),
                                 static_cast<int>(params.lavaTile), static_cast<int>(params.lavaFlowTile));
        PlanViews(params);
        {
            const bool usable = std::isfinite(params.projection[0]) && params.projection[0] != 0.0f &&
                                std::isfinite(params.view[12]);
            cam.havePrev =
                cam.haveCur && usable && !params.teleported && cam.sizeW == width && cam.sizeH == height;
            if (usable) {
                cam.prev2View = cam.prevView;
                cam.havePrev2 = cam.havePrev;
                cam.prevView = cam.view;
                cam.prevProj = cam.proj;
                cam.prevEye = cam.eye;
                cam.prevRelativeView = cam.relativeView;
                cam.prevRelativeValid = cam.relativeValid;
                cam.relativeValid = params.frameGenRequested;
                cam.prevFirstPerson = cam.firstPerson;
                const auto widen = [](const float* m) {
                    glm::dmat4 r(1.0);
                    for (int col = 0; col < 4; col++)
                        for (int row = 0; row < 4; row++)
                            r[col][row] = static_cast<double>(m[col * 4 + row]);
                    return r;
                };
                cam.view = widen(params.view);
                cam.proj = widen(params.projection);
                {
                    glm::dmat4 rz = cam.proj;
                    for (int c = 0; c < 4; c++)
                        rz[c][2] = cam.proj[c][3] - cam.proj[c][2];
                    cam.proj = rz;
                }
                cam.eye =
                    glm::dvec3(params.cameraPosition[0], params.cameraPosition[1], params.cameraPosition[2]);
                cam.firstPerson = params.firstPerson;
                if (params.frameGenRequested && params.hasRelativeViewProjection) {
                    glm::dmat4 rel = widen(params.relativeViewProjection);
                    for (int c = 0; c < 4; ++c)
                        rel[c][2] = rel[c][3] - rel[c][2];
                    cam.relativeView = glm::inverse(cam.proj) * rel;
                } else if (params.frameGenRequested) {
                    cam.relativeView = cam.view * glm::translate(glm::dmat4(1.0), cam.eye);
                }
                cam.prevTime = cam.time;
                cam.time = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
                               .count();
            }
            cam.haveCur = usable;
            cam.teleported = params.teleported;
            cam.sizeW = width;
            cam.sizeH = height;
        }
        PlanPost(params);
        if (shadowConfigDirty || params.shadowQuality != shadowQualityBuilt ||
            params.shadowDistance != shadowDistanceBuilt) {
            shadowConfigDirty = false;
            shadowQualityBuilt = params.shadowQuality;
            shadowDistanceBuilt = params.shadowDistance;
            InitShadows(params.shadowQuality, params.shadowDistance);
        }

        ConvertDepth(params.viewProjection, mvp);
        ConvertDepth(params.skyViewProjection, skyMvp);

        if (plan.temporal) {
            float* m = mvp;
            for (int col = 0; col < 4; col++) {
                m[col * 4 + 0] += plan.jitter[0] * m[col * 4 + 3];
                m[col * 4 + 1] += plan.jitter[1] * m[col * 4 + 3];
            }
        }
        SetFrameUniforms(params);
        uni.Vec4("u_cloudMap", 0.0f, 3.96f, 1.0f / 3072.0f, 1.0f / 3072.0f);
        if (cloudTexture.width > 0 && cloudTexture.height > 0) {
            const double widthBlocks = cloudTexture.width * 12.0;
            uni.Vec4("u_cloudMap",
                     static_cast<float>(std::fmod(params.cloud.gameTicks * 0.030000001, widthBlocks)), 3.96f,
                     static_cast<float>(1.0 / widthBlocks),
                     static_cast<float>(1.0 / (cloudTexture.height * 12.0)));
        }
        {
            const glm::mat4 inverse = glm::inverse(glm::make_mat4(mvp));
            uni.Vec4("u_sceneInfo", 0.0f, 0.0f, 0.0f, 0.0f);
            uni.Mat4("u_invMvp", glm::value_ptr(inverse));
        }
        UploadLightmap(params.lightmap);
        ResetBindings();
    }

    bool RenderContext_rhi::EndFrame() {
        if (!initialized || !frameOpen)
            return false;
        if (frameImageReady && frameTargetsReady)
            RecordPost();
        frameOpen = false;
        const bool submitted = ExecuteFrame();
        gpu.EndFrame();
#ifdef __EMSCRIPTEN__
        // A completed queue fence alone does not prove a frame was rendered.
        // In particular an abandoned/clear-only frame also advances the fence.
        if (!webFrameDrawable || webFrameRendered) {
            if (webFrameDrawable && webMissedFrames >= 8)
                Log("webgpu", "normal frame submission resumed after {} missed frames", webMissedFrames);
            webMissedFrames = 0;
        } else {
            if (webMissedFrames != UINT32_MAX)
                ++webMissedFrames;
            if (webMissedFrames == 1 || webMissedFrames == 8 || webMissedFrames == 120 ||
                webMissedFrames % 600 == 0)
                Log("webgpu",
                    "missed normal frame {}: surface={} image={} targets={} extent={}x{} depth={}x{}",
                    webMissedFrames, frameSurfaceReady, frameImageReady, frameTargetsReady, width, height,
                    screenDepthW, screenDepthH);
            if (webMissedFrames == 8 || webMissedFrames == 120 || webMissedFrames % 600 == 0) {
                gpu.InvalidateSurface();
                InvalidatePresentedHistory();
            }
        }
#endif
        if (jpack && jpackGathered)
            jpack->DropQueued();
        jpackGathered = false;
        frameImage = {};
        frameImageReady = false;
        for (ViewData& v : views)
            v.draws.clear();
        return submitted;
    }

    const char* ViewName(View v) {
        static constexpr const char* kViewNames[] = {"shadow",
                                                     "shadow_glass",
                                                     "shadow_entity",
                                                     "world",
                                                     "world_late",
                                                     "entities",
                                                     "late",
                                                     "hand",
                                                     "gui",
                                                     "doll",
                                                     "top",
                                                     "export_ui",
                                                     "blur",
                                                     "post_out",
                                                     "bloom0",
                                                     "bloom1",
                                                     "bloom2",
                                                     "bloom3",
                                                     "bloom4",
                                                     "bloom5",
                                                     "bloom6",
                                                     "upscale",
                                                     "sharpen",
                                                     "java_deferred",
                                                     "java_composite",
                                                     "java_composite1",
                                                     "java_composite3",
                                                     "java_composite4",
                                                     "java_composite5",
                                                     "java_composite6",
                                                     "java_composite7",
                                                     "java_final",
                                                     "hud_doll",
                                                     "debug",
                                                     "replay_preview"};
        static_assert(std::size(kViewNames) == static_cast<size_t>(View::Count));
        return kViewNames[static_cast<size_t>(v)];
    }

    void RenderContext_rhi::InvalidatePresentedHistory() {
        fgen.valid = fgen.historyValid = false;
        fgen.captureTime = 0.0;
        post.histValid = false;
        cam.haveCur = cam.havePrev = cam.havePrev2 = false;
        gpuCullFrame = fixedCullFrame = false;
    }

    void RenderContext_rhi::PresentClearImage(conduit::command_list& list,
                                              const conduit::swapchain::image& image) {
        // An acquired image must be consumed/presented even if its size changed after pass planning.
        // A clear-only pass uses no old depth attachments, pipelines, viewports or post targets.
        gpu.SetState(image.texture, conduit::state::undefined);
        conduit::fence_op copyReady{};
        gpu.FlushAtFrameStart(list, &copyReady);
        gpu.Transition(list, image.texture, conduit::state::color_target);
        conduit::rendering_desc rd{};
        rd.color_count = 1;
        rd.colors[0].texture = image.texture;
        rd.colors[0].load = conduit::load_op::clear;
        rd.colors[0].store = conduit::store_op::store;
        rd.colors[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        rd.name = "surface resize fallback";
        list.begin_rendering(rd);
        list.end_rendering();
        gpu.Transition(list, image.texture, offscreen ? conduit::state::copy_src : conduit::state::present);
        gpu.FlushRings();
        gpu.SubmitFrameGraphics(list, copyReady);
        gpu.PresentImage();
        InvalidatePresentedHistory();
    }

    bool RenderContext_rhi::ExecuteFrame() {
        lastGpuWork = {};
        lastGpuWork.safeMode = gpu::SafeModeLevel().load() != 0;
        parallelDrawPasses = parallelDrawCommands = 0;
        conduit::swapchain::image image{};
        bool acquired = frameImageReady;
        if (acquired && frameAcquireEarly)
            image = frameImage;
        else if (acquired) {
            // Do not abandon an already acquired image on a late minimize event.
            acquired = !(!offscreen && surface && surface->WindowMinimized()) && gpu.AcquireImage(image);
        }
        if (!acquired) {
            InvalidatePresentedHistory();
            const uint32_t failures = gpu.AcquireFailures();
            if (!offscreen && surface && frameSurfaceReady &&
                (failures == 1 || failures == 20 || failures == 600 || (failures && failures % 6000 == 0)))
                Log("render", "{} has no swapchain image ({} consecutive failures)", rendererName, failures);
            return false;
        }
        conduit::device& dev = gpu.Dev();
        conduit::command_list* list = dev.acquire_command_list(conduit::queue_type::graphics);
        if (!list) {
            gpu.InvalidateSurface();
            InvalidatePresentedHistory();
            return false;
        }
        if (!gpu::SurfaceFrameMatches({static_cast<uint32_t>(width), static_cast<uint32_t>(height)},
                                      {gpu.TargetWidth(), gpu.TargetHeight()},
                                      frameTargetsReady && screenDepthW == gpu.TargetWidth() &&
                                          screenDepthH == gpu.TargetHeight(),
                                      frameTargetFormat == gpu.TargetFormat())) {
            PresentClearImage(*list, image);
            return false;
        }
        const auto occlusionSample = gpuCullFrame ? terrain.TimingSample() : gpu::OcclusionSample{};
        features.TimeEveryFrame(diagnostics::Profile().enabled || frame.frameGenRequested ||
                                    bool(occlusionSample) || bool(terrainTimingSample) || bool(tunerSample),
                                diagnostics::Profile().enabled);
        features.GpuBegin(dev, *list, gpu.FrameSlot(), gpu.Frames(), occlusionSample, terrainTimingSample,
                          tunerSample);
        if (const auto timing = features.TakeTunerTiming();
            timing.sample && tuner.Observe(timing.sample, timing.ms)) {
            Log("render", "device tuning: {} {} (current {} ms, alternative {} ms)",
                gpu::TunableName(tuner.LastKnob()), tuner.Value(tuner.LastKnob()) ? "on" : "off",
                tuner.LastCurrentMs(), tuner.LastOtherMs());
            SaveDeviceTuner();
        }
        if (terrainCrossover.Observe(features.TakeTerrainTiming()))
            Log("render", "terrain CPU/GPU trial: {} sections, selected {}, baseline {} ms, alternate {} ms",
                terrainCrossover.Sections(), terrainCrossover.ChoiceCpu() ? "CPU" : "GPU",
                terrainCrossover.BaselineMs(), terrainCrossover.AlternateMs());
        const auto recordStart = std::chrono::steady_clock::now();
        if (const auto timing = features.TakeOcclusionTiming(); timing.sample && gpuCullFrame)
            terrain.ObserveTiming(timing);
        gpu.SetState(image.texture, conduit::state::undefined);
        if (!modGpu)
            modGpu = std::make_unique<gpu::ModGpu>(gpu);
        if (!modGpu->Active())
            modGpu->Start(rendererName);
        modGpu->BeginFrame(gpu.TargetWidth(), gpu.TargetHeight());
        // Launch terrain compute before the frame upload flush, but only if its
        // inputs are stable. Transfer work on unrelated mesh/texture resources
        // and CPU command recording can then overlap it. Graphics timestamps
        // describe the graphics timeline, including its waits, not the sum of
        // time spent on independent compute/copy queues.
        const bool asyncCull =
            !diagnostics::Profile().views &&
            (gpuCullFrame ? terrain.TryRecordEarlyAsync() : fixedCullFrame && fixedCull.TryRecordAsync());
        const bool editorFit = PrepareEditorPreview(image.texture);
        conduit::fence_op copyReady{};
        gpu.FlushAtFrameStart(*list, &copyReady);
        uint64_t pendingSkinVertices = 0;
        if (asyncCull && !packActive && !javaActive)
            for (const auto& job : skinning.jobs)
                if (!job.recorded)
                    pendingSkinVertices += job.params.count;
        RecordSkins(*list);
        gpu::ModGpu::Screen modScreen;
        modScreen.color = image.texture;
        modScreen.width = gpu.TargetWidth();
        modScreen.height = gpu.TargetHeight();
        modScreen.format = gpu.TargetFormat();
        modGpu->Record(*list, gpu::ModStage::Pre, &modScreen);
        if (!asyncCull) {
            if (gpuCullFrame)
                terrain.RecordEarly(*list);
            else if (fixedCullFrame)
                fixedCull.Record(*list);
        }
        {
            const bool noBatch = !features.On(gpu::GpuFeatures::GpuUi);
            const bool cullEnabled = features.On(gpu::GpuFeatures::EntityCull);
            const size_t candidates = views[static_cast<size_t>(View::Entity)].draws.size() +
                                      views[static_cast<size_t>(View::Late)].draws.size();
            const bool forceGpu = gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_ENTITY_CULL")) ||
                                  gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_ENTITIES"));
            const bool indirectUi = UseMultiDraw() && gpu.Caps().features.draw_indirect_first_instance;
            const bool cpuCull =
                cullEnabled && (CpuEntityFallback() || !indirectUi || noBatch ||
                                gpu::PreferCpuCull(candidates, gpu::kCpuEntityDraws, forceGpu));
            const bool noCull = !cullEnabled || cpuCull;
            if (cpuCull) {
                const Frustum f = Frustum::FromViewProjection(glm::make_mat4(frame.viewProjection));
                for (View v : {View::Entity, View::Late}) {
                    auto& draws = views[static_cast<size_t>(v)].draws;
                    // Custom shaders may displace geometry. Only reject bounded
                    // built-in draws, and preserve the order of everything else.
                    std::erase_if(draws, [&](const DrawCall& d) {
                        return d.builtinInstances && d.cullable && gpu::SphereOutside(f.planes, d.bounds);
                    });
                }
            }
            if (!noBatch && !PERLIN_ENV("PERLIN_NO_INSTANCE_COALESCE")) {
                CoalesceUiInstances(View::Entity, indirectUi && !noCull);
                CoalesceUiInstances(View::Late, indirectUi && !noCull);
                for (View v : {View::Hand, View::Gui, View::HudDoll, View::Debug, View::Doll, View::Top,
                               View::ExportUi})
                    CoalesceUiInstances(v);
            }
            if (!noBatch && indirectUi) {
                size_t worldDraws = views[static_cast<size_t>(View::Entity)].draws.size() +
                                    views[static_cast<size_t>(View::Late)].draws.size();
                const bool cull = !noCull && worldDraws && gpu.RingStorage() && EnsureUiCull();
                const bool shrinkCull =
                    gpu::BufferShrinkDue(uiCull.capacity, worldDraws, 0, 4096u, uiCull.lowFrames);
                if ((cull && worldDraws > uiCull.capacity) || (shrinkCull && uiCull.output)) {
                    uint64_t size = shrinkCull ? 4096u : std::max(uiCull.capacity, 4096u);
                    const uint64_t need = shrinkCull ? std::max<uint64_t>(4096u, worldDraws * 2) : worldDraws;
                    const uint64_t max =
                        std::min<uint64_t>(UINT32_MAX, gpu.Caps().limits.max_buffer_size /
                                                           sizeof(conduit::draw_indexed_indirect_command));
                    while (size < need && size <= max / 2)
                        size *= 2;
                    if (size >= need && size <= max && size != uiCull.capacity) {
                        conduit::buffer_desc bd;
                        bd.size = size * sizeof(conduit::draw_indexed_indirect_command);
                        bd.usage = conduit::buffer_usage::storage | conduit::buffer_usage::indirect;
                        bd.memory = conduit::memory_class::gpu_only;
                        bd.stride = 4;
                        bd.name = "ui culled draws";
                        const auto next = gpu.Dev().create_buffer(bd);
                        if (next) {
                            if (uiCull.output)
                                gpu.Dev().destroy(uiCull.output);
                            uiCull.output = next;
                            uiCull.capacity = static_cast<uint32_t>(size);
                        }
                    }
                }
                uiCull.entries.clear();
                for (View v : {View::Entity, View::Late})
                    BatchUiDraws(v, cull && uiCull.output);
                for (View v : {View::Hand, View::Gui, View::HudDoll, View::Debug, View::Doll, View::Top,
                               View::ExportUi})
                    BatchUiDraws(v, false);
                RecordUiCull(*list);
            }
        }

        Target screen;
        screen.color = image.texture;
        screen.depth = screenDepth;
        screen.w = gpu.TargetWidth();
        screen.h = gpu.TargetHeight();
        screen.colorFormat = gpu.TargetFormat();

        SplitOverlayStages();
        for (Stage& stage : stages) {
            if (stage.toScreen) {
                stage.target = screen;
                if (!stage.useScreenDepth)
                    stage.target.depth = {};
            }
        }
        if (editorFit)
            InsertEditorPreview(screen);
        bool generate = !editorFit && FrameGenWanted(image.texture) &&
                        EnsureFrameGenTargets(screen.w, screen.h, screen.colorFormat);
        if (PackRunning() && !jpackGathered)
            generate = false;
        if (PackRunning() && jpackGathered) {
            gpu::JavaPack::Output po;
            po.color = image.texture;
            po.colorFormat = gpu.TargetFormat();
            po.depth = screenDepth;
            po.width = gpu.TargetWidth();
            po.height = gpu.TargetHeight();
            po.scale = jpackScale;
            po.lightmap = lightmap.handle;
            po.sun = sunTex.handle;
            po.moon = moonTex.handle;
            po.endSky = endSkyTex.handle;
            const gpu::JavaPack::Output full = po;
            if (plan.packUpscale && post.packLow) {
                po.color = post.packLow;
                po.colorFormat = conduit::format::rgba8_unorm;
                po.depth = plan.temporal ? post.packDepth : conduit::texture_handle{};
                po.width = post.packLowW;
                po.height = post.packLowH;
                po.scale = 1.0f;
            }

            FrameParams packFrame = frame;
            if (plan.temporal)
                gpu::ApplyJitter(packFrame.projection, plan.jitter[0], plan.jitter[1]);
            const bool recorded = jpack->Record(*list, packFrame, po);
            if (recorded && plan.packUpscale && post.packLow) {
                if (plan.temporal) {
                    if (jpack->EngineDepthReady())
                        gpu.Transition(*list, post.packDepth, conduit::state::shader_read);
                    else {
                        views[static_cast<size_t>(View::Up0)].draws.clear();
                        views[static_cast<size_t>(View::Up1)].draws.clear();
                        views[static_cast<size_t>(View::BlurOut)].draws.clear();
                        post.upHistoryValid = false;
                        RecordTemporalOutput(post.packLow);
                    }
                }
                const bool depthReady = jpack->WriteEngineDepth(*list, full);
                generate = generate && depthReady;
                gpu.Transition(*list, post.packLow, conduit::state::shader_read);
            } else if (plan.packUpscale) {
                views[static_cast<size_t>(View::Up0)].draws.clear();
                views[static_cast<size_t>(View::Up1)].draws.clear();
                views[static_cast<size_t>(View::BlurOut)].draws.clear();
                if (plan.temporal)
                    post.upHistoryValid = false;
            }
            if (!recorded || (!plan.packUpscale && !jpack->EngineDepthReady()))
                generate = false;
            jpack->DropQueued();
            if (std::getenv("JSHADER_TRACE"))
                std::fprintf(stderr, "[jshader] pack frame recorded: %d (stages %zu, first views %zu)\n",
                             recorded ? 1 : 0, stages.size(),
                             stages.empty() ? size_t{0} : stages[0].views.size());
            if (recorded)
                for (Stage& stage : stages)
                    if (stage.toScreen && !stage.views.empty() && stage.views[0] == View::World) {
                        stage.clearColor = stage.clearDepth = false;
                        break;
                    }
        }
        {
            size_t firstOverlay = stages.size();
            for (size_t i = 0; i < stages.size(); i++)
                if (stages[i].kind == Stage::Kind::Pass && !stages[i].views.empty() &&
                    stages[i].views.front() == View::Hand) {
                    firstOverlay = i;
                    break;
                }
            for (size_t i = 0; i < stages.size(); i++) {
                Stage& s = stages[i];
                s.discardDepth = false;
                if (s.kind != Stage::Kind::Pass || !s.target.depth || (generate && i < firstOverlay))
                    continue;
                bool decided = false;
                for (size_t j = i + 1; j < stages.size() && !decided; j++) {
                    const Stage& n = stages[j];
                    if (n.kind == Stage::Kind::Occlusion) {
                        decided = true;
                        continue;
                    }
                    if (n.kind == Stage::Kind::Copy) {
                        decided = n.copySrc == s.target.depth || n.copyDst == s.target.depth;
                        continue;
                    }
                    if (n.target.depth == s.target.depth) {
                        s.discardDepth = n.clearDepth;
                        decided = true;
                    } else if (s.target.depth != screenDepth) {
                        decided = true;
                    }
                }
                if (!decided && s.target.depth == screenDepth)
                    s.discardDepth = true;
            }
        }
        if (!javaActive && !packActive && !PackRunning() && !PERLIN_ENV("PERLIN_NO_PASS_FUSION") &&
            !diagnostics::Profile().views) {
            FuseStages(shadowStages);
            FuseStages(stages);
        }
        const auto stageLabel = [](const Stage& s) -> const char* {
            if (s.kind == Stage::Kind::Copy)
                return "copy";
            return s.views.empty() ? "pass" : ViewName(s.views.front());
        };
        std::vector<conduit::command_list*> orderedGraphics;
        if (!RecordParallelStages(shadowStages, list, orderedGraphics)) {
            for (const Stage& stage : shadowStages) {
                features.Mark(*list, stageLabel(stage));
                if (!RecordParallelDraws(stage, list, orderedGraphics))
                    RunStage(*list, stage);
            }
        }
        // The first graphics consumer of terrain commands is either a GPU
        // caster shadow pass or the world pass. CPU caster/entity shadows do
        // not read those buffers. Submit this independent prefix without
        // waiting on cull results, then join at the world submission.
        size_t shadowDraws = 0;
        bool shadowNeedsCull = false;
        for (const auto& stage : shadowStages) {
            for (View v : stage.views) {
                shadowNeedsCull |= v == View::ShadowBuild && shadow.gpuCasters && gpuCullFrame;
                for (const auto& draw : views[static_cast<size_t>(v)].draws)
                    shadowDraws += std::max(1u, draw.indirectDraws);
            }
        }
        if (gpu::OverlapGraphicsPrefix(asyncCull, shadowNeedsCull, PackRunning(), shadowDraws,
                                       pendingSkinVertices, !packActive && !javaActive)) {
            if (auto* next = dev.acquire_command_list(conduit::queue_type::graphics)) {
                orderedGraphics.push_back(list);
                if (gpu.SubmitIndependentGraphics(orderedGraphics, copyReady)) {
                    orderedGraphics.clear();
                    copyReady = {};
                    list = next;
                } else
                    orderedGraphics.pop_back();
            }
        }
        fgen.valid = false;
        if (!generate)
            fgen.captureTime = 0.0;
        bool hudlessTaken = false;
        bool underHudDone = false;
        conduit::texture_handle passDepth;
        // Built-in post passes read image attachments, not terrain storage or
        // indirect commands. Release terrain after its last world/occlusion
        // consumer, so next-frame compute can overlap the graphics-only tail.
        // Avoid an additional native submit for short tails, shader packs,
        // generated frames. Use the conservative Vulkan path.
        size_t releaseAt = stages.size();
        if (asyncCull && gpu.Settings().api == conduit::api::vulkan && !generate && !PackRunning() &&
            !javaActive && !packActive && (plan.bloom || plan.temporal || plan.blur)) {
            size_t lastScene = 0;
            bool haveScene = false;
            for (size_t i = 0; i < stages.size(); ++i) {
                const auto& pass = stages[i];
                if (pass.kind == Stage::Kind::Occlusion || std::ranges::any_of(pass.views, [](View v) {
                        return v == View::World || v == View::WorldLate || v == View::Entity ||
                               v == View::Late || v == View::ShadowBuild || v == View::ShadowGlass ||
                               v == View::ShadowEntity;
                    })) {
                    lastScene = i;
                    haveScene = true;
                }
            }
            if (haveScene && stages.size() - lastScene >= 4)
                releaseAt = lastScene + 1;
        }
        for (size_t stageIndex = 0; stageIndex < stages.size(); ++stageIndex) {
            if (stageIndex == releaseAt) {
                if (auto* next = dev.acquire_command_list(conduit::queue_type::graphics)) {
                    orderedGraphics.push_back(list);
                    if (gpu.SubmitTerrainReleaseGraphics(orderedGraphics, copyReady)) {
                        orderedGraphics.clear();
                        copyReady = {};
                        list = next;
                    } else
                        orderedGraphics.pop_back();
                }
            }
            const Stage& stage = stages[stageIndex];
            // Parallelize contiguous ordinary passes only. Stop at every
            // resource-copy/occlusion/HUD hook boundary; GPU order stays exact.
            if (gpu.Api() == conduit::api::vulkan && gpu.Settings().parallelSceneRecording &&
                stage.kind == Stage::Kind::Pass) {
                size_t end = stageIndex;
                while (end < stages.size() && end - stageIndex < 16 &&
                       (stageIndex >= releaseAt || end < releaseAt)) {
                    const auto& candidate = stages[end];
                    if (candidate.kind != Stage::Kind::Pass ||
                        std::ranges::any_of(candidate.views, [](View v) {
                            return v == View::Hand || v == View::Gui;
                        }))
                        break;
                    ++end;
                }
                if (end > stageIndex + 1 &&
                    RecordParallelStages(std::span<const Stage>(stages).subspan(stageIndex, end - stageIndex),
                                         list, orderedGraphics)) {
                    passDepth = stages[end - 1].target.depth;
                    stageIndex = end - 1;
                    continue;
                }
            }
            if (stage.kind == Stage::Kind::Occlusion) {
                features.Mark(*list, "occlusion");
                terrain.RecordLate(*list, passDepth);
                continue;
            }
            if (stage.kind == Stage::Kind::Pass)
                passDepth = stage.target.depth;
            if (generate && !hudlessTaken && stage.kind == Stage::Kind::Pass && !stage.views.empty() &&
                stage.views.front() == View::Hand) {
                CaptureHudless(*list, screen);
                hudlessTaken = true;
            }
            if (!underHudDone && stage.kind == Stage::Kind::Pass &&
                std::ranges::any_of(stage.views, [](View v) {
                    return v == View::Hand || v == View::Gui;
                })) {
                modGpu->Record(*list, gpu::ModStage::UnderHud, &modScreen);
                underHudDone = true;
            }
            features.Mark(*list, stageLabel(stage));
            if (!RecordParallelDraws(stage, list, orderedGraphics))
                RunStage(*list, stage);
        }
        features.Mark(*list, "mods_overlay");
        if (!underHudDone)
            modGpu->Record(*list, gpu::ModStage::UnderHud, &modScreen);
        modGpu->Record(*list, gpu::ModStage::Overlay, &modScreen);
        if (generate && hudlessTaken)
            CaptureFinal(*list, screen);
        else
            fgen.captureTime = 0.0;

        if (!pendingSinks.empty() || !pendingShots.empty())
            ResolveCapture(*list, screen);
        // Vertex relocation is deliberately outside all shadow/world/post
        // consumers, and disabled for runtime shader packs and safe mode.
        if (!javaActive && !packActive && !PackRunning() && !gpu::SafeModeLevel().load())
            meshes.RecordTrimCopies(*list);
        const double trialCpuMs =
            terrainTimingSample ? terrainPreparationMs + std::chrono::duration<double, std::milli>(
                                                             std::chrono::steady_clock::now() - recordStart)
                                                             .count()
                                : -1;
        features.GpuEnd(*list, trialCpuMs);
        gpu.Transition(*list, image.texture, offscreen ? conduit::state::copy_src : conduit::state::present);
        gpu.FlushRings();
        if (orderedGraphics.empty())
            gpu.SubmitFrameGraphics(*list, copyReady);
        else {
            orderedGraphics.push_back(list);
            gpu.SubmitFrameGraphics(orderedGraphics, copyReady);
        }
        CommitSkinFrame();
        if (gpuCullFrame)
            terrain.CommitFrame();
        if (fixedCullFrame)
            fixedCull.CommitFrame();
        lastGpuWork = {meshes.VertexBytes(),
                       meshes.IndexBytes(),
                       meshes.PackedVertexBytes(),
                       gpuCullFrame,
                       gpuCullFrame && terrain.Occluding(),
                       gpuCullFrame && terrain.ReusedEarly(),
                       asyncCull,
                       gpu::SafeModeLevel().load() != 0,
                       gpuCullFrame && terrain.LocalIndices(),
                       lateSkyFrame,
                       plan.bloomMasked,
                       gpuCullFrame ? terrain.GetStats().hizDispatches : 0u,
                       gpuCullFrame && terrain.NearFirst(),
                       parallelDrawPasses,
                       parallelDrawCommands};
        gpuCullFrame = fixedCullFrame = false;
#ifdef PERLIN_UWP
        static bool firstGamePresent = true;
        if (firstGamePresent)
            Log("uwp", "first game swapchain Present entered");
#endif
        gpu.PresentImage();
#ifdef __EMSCRIPTEN__
        webFrameRendered = true;
#endif
#ifdef PERLIN_UWP
        if (firstGamePresent) {
            Log("uwp", "first game swapchain Present returned");
            firstGamePresent = false;
        }
#endif
        modGpu->EndFrame();
        return true;
    }

}
