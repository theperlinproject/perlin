#include "client/systems/renderer/gpu/passes/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/passes/DynamicLightBound.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "client/systems/renderer/gpu/terrain/DirectDrawOffsets.hpp"
#include <thread>
#include "client/systems/renderer/gpu/passes/InstanceCoalescing.hpp"
#include <chrono>
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/device/QueueOverlapPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"
#include "client/systems/renderer/gpu/passes/PostEffectPlan.hpp"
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
#include "util/ThreadPool.hpp"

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
EM_JS(void, perlin_web_saved_screenshot, (const char* path), {
    try {
        var name = UTF8ToString(path);
        if (Module.perlinOfferDownload && name.indexOf('/screenshots/') !== -1)
            Module.perlinOfferDownload(name.substring(name.lastIndexOf('/') + 1), Module.FS.readFile(name));
    } catch (e) {
        console.warn('[screenshot] ' + e);
    }
});
// clang-format on

#endif
namespace perlin {
    void RenderContext_rhi::InitDeviceTuner() {
        const auto& a = gpu.Caps().adapter;
        tuner.SetDevice(std::string(conduit::api_name(a.api)) + "/" + std::to_string(a.vendor_id) + ":" +
                        std::to_string(a.device_id) + "/" + std::to_string(a.driver_version));
        std::ifstream in(paths::DataDir() + "/gpu_tuning.txt");
        tuner.Load(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }

    void RenderContext_rhi::SaveDeviceTuner() {
        if (!tuner.Dirty())
            return;
        std::ofstream(paths::DataDir() + "/gpu_tuning.txt", std::ios::trunc) << tuner.Save();
    }

    uint64_t RenderContext_rhi::TunerSceneKey() const {
        // Coarse view identity: a few blocks of movement or a few degrees of
        // turn keep it, so trials run during normal slow play, while real
        // scene changes restart them. ABBA interleaving absorbs slow drift.
        uint64_t h = 1469598103934665603ull;
        const auto mix = [&](int64_t v) {
            h = (h ^ static_cast<uint64_t>(v)) * 1099511628211ull;
        };
        for (int i = 0; i < 3; i++)
            mix(static_cast<int64_t>(std::floor(frame.cameraPosition[i] / 4.0f)));
        // Rotation/projection part of the view-projection (columns 0-2, rows 0-3).
        for (int i = 0; i < 12; i++)
            mix(static_cast<int64_t>(std::floor(frame.viewProjection[i] * 8.0f)));
        mix(gpu.TargetWidth());
        mix(gpu.TargetHeight());
        mix(chunkCullRadius);
        mix(frame.rgss);
        mix(frame.shadowQuality);
        if (softwareRayTracing)
            mix(lastRayQuality);
        return h;
    }

    void RenderContext_rhi::UpdateTerrainFormat() {
        const bool compact =
            !packActive && !javaActive && !jpack && !PERLIN_ENV("PERLIN_FULL_TERRAIN_VERTICES");
        terrainLayout = compact ? gpu::VertexLayout::TerrainCompact : gpu::VertexLayout::Terrain;
        for (Program p : {Program::TerrainSolid, Program::TerrainCutout, Program::TerrainTranslucent,
                          Program::TerrainDepth})
            programLayouts[static_cast<size_t>(p)] = terrainLayout;
        meshes.SetVertexStride(compact ? gpu::kCompactVertexBytes : static_cast<uint32_t>(sizeof(Vertex)));
        const bool halfUv = compact && conduit::has(gpu.Caps().format_support(conduit::format::rg16_float),
                                                    conduit::format_use::vertex);
        const bool halfPosition = halfUv && !PERLIN_ENV("PERLIN_NO_HALF_TERRAIN_POSITION") &&
                                  (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan ||
                                   gpu.Api() == conduit::api::metal || gpu.Api() == conduit::api::gles ||
                                   gpu.Api() == conduit::api::opengl) &&
                                  conduit::has(gpu.Caps().format_support(conduit::format::rgba16_float),
                                               conduit::format_use::vertex);
        meshes.SetHalfUvPacking(halfUv, halfPosition);
    }

    bool RenderContext_rhi::ReloadShaders() {
        const auto& pack = ShaderPack::Instance();
        const bool want = pack.Active() && pack.Bundled();
        if (!initialized)
            return false;
        if (frameOpen) {
            shaderReloadPending = true;
            return true;
        }
        shaderReloadPending = false;
        const bool wantRay = want && pack.Flag("softwareRayTracing", false);
        if (want != packActive || wantRay != softwareRayRequested) {
            fgen.valid = fgen.historyValid = false;
            fgen.captureTime = 0.0;
            packActive = want;
            softwareRayRequested = wantRay;
            softwareRayTracing = wantRay;
            shadowConfigDirty = true;
            post.upHistoryValid = false;
            rayVolumeReadyThisFrame = false;
            rayQuality.Reset();
            lastRayQuality = -1;
            gpu.Dev().wait_idle();
            gpu.ClearPipelines();
            if (!softwareRayTracing) {
                FreeTexture(rayMaterialTex);
                FreeTexture(rayVolumeTex);
                rayVolumeRevision = 0;
            }
            if (!ResolvePrograms()) {
                packActive = false;
                softwareRayTracing = false;
                ResolvePrograms();
                return false;
            }
        }
        return true;
    }

    bool RenderContext_rhi::CreateStaticResources() {
        if (UseMultiDraw() && features.On(gpu::GpuFeatures::GpuCull) && !terrain.Ready()) {
            if (terrain.Init(gpu, meshes)) {
                Log("render", "terrain is gpu-driven (compute culling, indirect count draws)");
            } else {
                terrain.Shutdown();
                Log("render",
                    "terrain culls on the cpu: the device lacks multi draw indirect with a gpu count");
            }
        }
        // Prefer compact-count terrain. Only allocate the fixed-slot fallback when
        // counted terrain is unavailable; do not pay for both buffers on every GPU.
        if (UseMultiDraw() && !terrain.Ready() && !PERLIN_ENV("PERLIN_NO_GPU_CULL") && !fixedCull.Ready() &&
            gpu::SafeModeLevel().load() == 0 && gpu.Caps().adapter.type != conduit::adapter_type::cpu) {
            if (!fixedCull.Init(gpu))
                fixedCull.Shutdown();
            else
                Log("render", "fixed-slot GPU terrain culling available");
        }
        if (!ResolvePrograms())
            return false;

        const auto upload = [&](const auto& vertices, const char* name) {
            return gpu.CreateStatic(vertices.data(), vertices.size() * sizeof(vertices[0]),
                                    conduit::buffer_usage::vertex, name);
        };
        const auto uploadIndices = [&](const std::vector<uint16_t>& indices, const char* name) {
            return gpu.CreateStatic(indices.data(), indices.size() * sizeof(uint16_t),
                                    conduit::buffer_usage::index, name);
        };
        const std::vector<PositionVertex> topSkyV = BuildSkyDisc(16.0f);

        const auto toTerrain = [](const std::vector<PositionVertex>& in) {
            std::vector<Vertex> out;
            out.reserve(in.size());
            const uint32_t bright = PackLight(15.0f, 15.0f);
            for (const PositionVertex& p : in) {
                const float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
                const float inv = l > 1e-6f ? 1.0f / l : 0.0f;
                Vertex v{};
                v.x = p.x;
                v.y = p.y;
                v.z = p.z;
                v.rgba = 0xFFFFFFFFu;
                v.light = bright;
                v.normal =
                    PackColor(p.x * inv * 0.5f + 0.5f, p.y * inv * 0.5f + 0.5f, p.z * inv * 0.5f + 0.5f);
                out.push_back(v);
            }
            return out;
        };
        topSky = upload(toTerrain(topSkyV), "sky top");
        bottomSky = upload(toTerrain(BuildSkyDisc(-16.0f)), "sky bottom");
        belowSky = upload(toTerrain(BuildBelowSky(topSkyV)), "below the sky");
        {
            std::vector<PositionVertex> box;
            box.reserve(8);
            for (int i = 0; i < 8; i++)
                box.push_back({(i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f});
            skyBox = upload(box, "sky box");
            skyBoxIdx = uploadIndices({0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                       2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3},
                                      "sky box indices");
        }
        {
            const std::vector<PositionVertex> screen = {
                {-1.0f, -1.0f, 0.0f}, {3.0f, -1.0f, 0.0f}, {-1.0f, 3.0f, 0.0f}};
            screenTri = upload(screen, "screen triangle");
        }
        const std::vector<uint16_t> skyFan = FanIndices(static_cast<int>(topSkyV.size()));
        skyFanIndexCount = static_cast<uint32_t>(skyFan.size());
        fanIdx = uploadIndices(skyFan, "sky fan");
        const std::vector<ColorVertex> sunrise = BuildSunriseFan();
        sunriseVerts = upload(sunrise, "sunrise");
        const std::vector<uint16_t> sunriseFan = FanIndices(static_cast<int>(sunrise.size()));
        sunriseIndexCount = static_cast<uint32_t>(sunriseFan.size());
        sunriseIdx = uploadIndices(sunriseFan, "sunrise indices");
        const std::vector<PositionVertex> stars = BuildStars();
        starVerts = upload(stars, "stars");
        const std::vector<uint16_t> starQuads = QuadIndices(static_cast<int>(stars.size() / 4));
        starIndexCount = static_cast<uint32_t>(starQuads.size());
        starIdx = uploadIndices(starQuads, "star indices");
        sunVerts = upload(BuildSunQuad(), "sun");
        moonVerts = upload(BuildMoonQuads(), "moon");
        quadIdx = uploadIndices(QuadIndices(1), "quad");
        customSkyBox = upload(BuildCustomSkyBox(), "custom sky box");
        customSkyCube = upload(BuildCustomSkyCube(), "custom sky cube");
        endSkyBox = upload(BuildEndSkyBox(), "end sky box");

        if (!MakeTexture(lightmap, kLightmapSize, kLightmapSize, 1, 1, conduit::format::rgba8_unorm,
                         gpu::SamplerKind::LinearClamp, "lightmap"))
            return false;
        const std::vector<uint8_t> blank(kLightmapBytes, 0);
        gpu.WriteTexture(lightmap.handle, 0, 0, 0, kLightmapSize, kLightmapSize, blank.data());
        if (!CreateScreenTargets())
            return false;
        // Both native compute pipelines can compile synchronously on first use.
        // Keep that cost out of the first player draw and its end-frame submission.
        if (!offscreen &&
            (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan ||
             gpu.Api() == conduit::api::metal) &&
            EnsureSkinning())
            EnsureSkinBatch();
        return true;
    }

    void RenderContext_rhi::DestroyStaticResources() {
        terrain.Shutdown();
        fixedCull.Shutdown();
        packFixedCullAttempted = false;
        auto& dev = gpu.Dev();
        terrainCrossover.Reset();
        features.Release(dev);
        generatedFeatures.Release(dev);
        dev.destroy(overlayDepthReset);
        overlayDepthReset = {};
        overlayDepthResetFormat = conduit::format::unknown;
        dev.destroy(uiCull.pipeline);
        dev.destroy(uiCull.layout);
        dev.destroy(uiCull.bindLayout);
        dev.destroy(uiCull.shader);
        dev.destroy(uiCull.output);
        uiCull = UiCull{};
        DestroySkinning();
        DestroyPostTargets();
        DestroyFrameGenTargets();
        fgenBlocked = false;
        post.failed = false;
        DestroyShadows();
        for (conduit::buffer_handle* b :
             {&topSky, &bottomSky, &belowSky, &skyBox, &skyBoxIdx, &screenTri, &starVerts, &starIdx,
              &sunriseVerts, &sunriseIdx, &sunVerts, &moonVerts, &quadIdx, &fanIdx, &customSkyBox,
              &customSkyCube, &endSkyBox}) {
            if (*b) {
                gpu.ForgetBuffer(*b);
                dev.destroy(*b);
            }
            *b = {};
        }
        cloudVb.Destroy(dev);
        cloudPackVb.Destroy(dev);
        cloudPackCapacity = 0;
        cloudPackSerial = ~0u;
        cloudIb.Destroy(dev);
        cloudVertexCapacity = cloudIndexCapacity = 0;
        if (cloudCulledIb.Buffer())
            gpu.ForgetBuffer(cloudCulledIb.Buffer());
        cloudCulledIb.Destroy(dev);
        cloudCulledCapacity = cloudCulledCount = 0;
        cloudCulledSerial = ~0u;
        cloudCulledState.clear();
        cloudBuilt = false;
        for (TexRec* t : {&lightmap, &sunTex, &moonTex, &endSkyTex, &cloudMapTex, &tileFlagsTex, &crosshair,
                          &javaNoise, &javaNormalDef, &javaSpecDef, &javaBlack, &javaCloudWater,
                          &javaMaterials, &rayMaterialTex, &rayVolumeTex})
            FreeTexture(*t);
        FreeCustomSkyVb();
        for (TexRec& t : customSkyTex)
            FreeTexture(t);
        customSkyTex.clear();
        FreeAtlas();
        javaTexReady = false;
        javaMaterialCount = 0;
        DestroyScreenTargets();
    }

    bool RenderContext_rhi::CreateScreenTargets() {
        const uint32_t w = std::max(1u, gpu.TargetWidth()), h = std::max(1u, gpu.TargetHeight());
        if (screenDepth && screenDepthW == w && screenDepthH == h)
            return true;
        DestroyScreenTargets();
        conduit::texture_desc td;
        td.format = conduit::format::d32_float;
        td.width = w;
        td.height = h;
        td.usage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                   conduit::texture_usage::copy_src;
        td.name = "screen depth";
        gpu::SetOptimizedDepthClear(td, true);
        screenDepth = gpu.Dev().create_texture(td);
        screenDepthW = w;
        screenDepthH = h;
        return static_cast<bool>(screenDepth);
    }

    void RenderContext_rhi::DestroyScreenTargets() {
        DestroyStationaryTerrainTargets();
        if (screenDepth)
            gpu.DestroyTexture(screenDepth);
        screenDepth = {};
        screenDepthW = screenDepthH = 0;
    }

    void RenderContext_rhi::SetVsync(bool enabled) {
        vsync = enabled;
        // Apply only at the next frame boundary, before any swapchain image is acquired.
    }

    void RenderContext_rhi::ApplyPresentMode() {
#ifdef __EMSCRIPTEN__
        // Browser compositor owns presentation timing and the canvas context.
        if (gpu.Api() == conduit::api::webgpu || gpu.Api() == conduit::api::gles)
            return;
#endif
        if (!initialized || offscreen)
            return;
        const auto want = gpu::WindowPresentMode(vsync, gpu.Caps().features.tearing);
        if (presentApplied == static_cast<int>(want))
            return;
        presentApplied = static_cast<int>(want);
        gpu.SetPresentMode(want);
#ifdef PERLIN_UWP
        Log("uwp", "presentation policy: vsync={} mode={} tearing_supported={} frames_in_flight={}", vsync,
            want == conduit::present_mode::fifo        ? "fifo"
            : want == conduit::present_mode::immediate ? "immediate"
                                                       : "mailbox",
            gpu.Caps().features.tearing, gpu.Frames());
#endif
    }

    bool RenderContext_rhi::QueryNativeHandles(NativeHandleInfo& out) const {
        if (!initialized)
            return false;
        out.api = rendererName;
        out.adapter = adapterName;
        out.window = nativeWindow;
        out.display = nativeDisplay;
        const conduit::native_handles h = const_cast<gpu::Gpu&>(gpu).Dev().native();
        out.device = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h.device));
        return true;
    }

    void RenderContext_rhi::UploadLightmap(const uint8_t* pixels) {
        if (lightmapValid && std::memcmp(lastLightmap, pixels, kLightmapBytes) == 0)
            return;
        std::memcpy(lastLightmap, pixels, kLightmapBytes);
        ++lightmapRevision;
        lightmapValid = true;
        gpu.WriteTexture(lightmap.handle, 0, 0, 0, kLightmapSize, kLightmapSize, pixels);
    }

    void RenderContext_rhi::RequestScreenshot(const std::string& path) {
        if (!initialized)
            return;
        std::lock_guard lock(captureMutex);
        pendingShots.push_back(path);
    }

    void RenderContext_rhi::RequestFrameCapture(CaptureSink sink) {
        if (!initialized || !sink)
            return;
        std::lock_guard lock(captureMutex);
        pendingSinks.push_back(std::move(sink));
    }

    void RenderContext_rhi::RequestWorldCapture(CaptureSink sink) {
        if (!initialized || !sink)
            return;
        std::lock_guard lock(captureMutex);
        worldSinks.push_back(std::move(sink));
        worldCapturePending.store(true, std::memory_order_release);
    }

    void RenderContext_rhi::ResolveCapture(conduit::command_list& list, const Target& target,
                                           bool worldOnly) {
        std::vector<CaptureSink> sinks;
        std::vector<std::string> shots;
        {
            std::lock_guard lock(captureMutex);
            auto& queue = worldOnly ? worldSinks : pendingSinks;
            sinks.assign(std::make_move_iterator(queue.begin()), std::make_move_iterator(queue.end()));
            queue.clear();
            if (worldOnly)
                worldCapturePending.store(false, std::memory_order_release);
            else
                shots.swap(pendingShots);
        }
        CopyCapture(list, target, std::move(sinks), std::move(shots));
    }

    void RenderContext_rhi::RequestStageCapture(CaptureSink sink, bool withHud) {
        std::lock_guard lock(captureMutex);
        pendingStages[withHud ? 1 : 0].push_back(std::move(sink));
    }

    void RenderContext_rhi::ResolveStageCapture(conduit::command_list& list, const Target& target,
                                                size_t stage) {
        std::vector<CaptureSink> sinks;
        {
            std::lock_guard lock(captureMutex);
            sinks.swap(pendingStages[stage]);
        }
        CopyCapture(list, target, std::move(sinks), {});
    }

    void RenderContext_rhi::CopyCapture(conduit::command_list& list, const Target& target,
                                        std::vector<CaptureSink> sinks, std::vector<std::string> shots) {
        if (sinks.empty() && shots.empty())
            return;
        const uint32_t w = target.w, h = target.h;
        const uint32_t pitch = static_cast<uint32_t>(
            (static_cast<uint64_t>(w) * 4 + gpu.Caps().limits.copy_row_pitch_alignment - 1) /
            gpu.Caps().limits.copy_row_pitch_alignment * gpu.Caps().limits.copy_row_pitch_alignment);
        conduit::buffer_desc bd;
        bd.size = static_cast<uint64_t>(pitch) * h;
        bd.usage = conduit::buffer_usage::copy_dst;
        bd.memory = conduit::memory_class::readback;
        bd.name = "capture";
        conduit::buffer_handle buffer{};
        const auto reusable = std::ranges::find_if(capturePool, [&](const CaptureBuffer& b) {
            return b.bytes == bd.size;
        });
        if (reusable != capturePool.end()) {
            buffer = reusable->handle;
            capturePool.erase(reusable);
        } else {
            buffer = gpu.Dev().create_buffer(bd);
        }
        if (!buffer)
            return;
        gpu.Transition(list, target.color, conduit::state::copy_src);
        conduit::buffer_texture_copy c;
        c.buffer_row_pitch = pitch;
        c.width = w;
        c.height = h;
        list.copy_texture_to_buffer(buffer, target.color,
                                    std::span<const conduit::buffer_texture_copy>(&c, 1));
        Readback r;
        r.buffer = buffer;
        r.w = w;
        r.h = h;
        r.pitch = pitch;
        r.bgra = target.colorFormat == conduit::format::bgra8_unorm ||
                 target.colorFormat == conduit::format::bgra8_srgb;
        r.frame = gpu.FrameNumber();
        r.sinks = std::move(sinks);
        r.paths = std::move(shots);
        readbacks.push_back(std::move(r));
    }

    void RenderContext_rhi::FinishReadbacks() {
        for (size_t i = 0; i < readbacks.size();) {
            Readback& r = readbacks[i];
            if (r.frame + gpu.Frames() > gpu.FrameNumber()) {
                i++;
                continue;
            }
            gpu.Dev().invalidate(r.buffer, 0, static_cast<uint64_t>(r.pitch) * r.h);
            const uint8_t* data = gpu.Dev().map(r.buffer);
#ifdef __EMSCRIPTEN__
            // WebGPU buffer mapping is asynchronous. The queue fence becoming ready
            // does not guarantee that the browser has delivered the map callback yet.
            if (!data && gpu.Api() == conduit::api::webgpu && gpu.FrameNumber() - r.frame < 120) {
                ++i;
                continue;
            }
#endif
            if (!data)
                Log("capture", "readback did not become available for frame {}", r.frame);
            if (data) {
                const uint8_t* bgra = data;
                if (!r.bgra) {
                    auto& swapped = captureSwizzle;
                    swapped.assign(data, data + static_cast<size_t>(r.pitch) * r.h);
                    for (uint32_t y = 0; y < r.h; y++) {
                        uint8_t* row = swapped.data() + static_cast<size_t>(y) * r.pitch;
                        for (size_t at = 0, end = static_cast<size_t>(r.w) * 4; at < end; at += 4) {
                            uint32_t pixel;
                            std::memcpy(&pixel, row + at, 4);
                            pixel = (pixel & 0xFF00FF00u) | (pixel >> 16 & 0xFFu) | (pixel & 0xFFu) << 16;
                            std::memcpy(row + at, &pixel, 4);
                        }
                    }
                    bgra = swapped.data();
                }
                for (CaptureSink& sink : r.sinks)
                    sink(r.w, r.h, r.pitch, bgra, false);
#ifdef __EMSCRIPTEN__
                for (const std::string& path : r.paths)
                    SaveBmp(path, r.w, r.h, r.pitch, bgra);
#else
                if (!r.paths.empty()) {
                    // Bound the outstanding screenshot storage and preserve file write order.
                    if (screenshotWrite.valid())
                        screenshotWrite.get();
                    const size_t bytes = static_cast<size_t>(r.pitch) * r.h;
                    const auto pixels = std::make_shared<std::vector<uint8_t>>(bgra, bgra + bytes);
                    const auto write = [paths = std::move(r.paths), pixels, w = r.w, h = r.h,
                                        pitch = r.pitch] {
                        for (const std::string& path : paths)
                            SaveBmp(path, w, h, pitch, pixels->data());
                    };
                    try {
                        screenshotWrite = std::async(std::launch::async, [write] {
                            LowerThreadPriority();
                            write();
                        });
                    } catch (const std::system_error&) {
                        write();
                    }
                }
#endif
            }
            gpu.ForgetBuffer(r.buffer);
            const uint64_t bytes = static_cast<uint64_t>(r.pitch) * r.h;
            uint64_t pooled = 0;
            for (const auto& b : capturePool)
                pooled += b.bytes;
            if (gpu.Api() != conduit::api::webgpu && capturePool.size() < gpu.Frames() + 1 &&
                pooled + bytes <= (128ull << 20))
                capturePool.push_back({r.buffer, bytes});
            else
                gpu.Dev().destroy(r.buffer);
            readbacks.erase(readbacks.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    void RenderContext_rhi::ClearCapturePool() {
#ifndef __EMSCRIPTEN__
        if (screenshotWrite.valid())
            screenshotWrite.get();
#endif
        for (auto& b : capturePool) {
            gpu.ForgetBuffer(b.handle);
            gpu.Dev().destroy(b.handle);
        }
        capturePool.clear();
        std::vector<uint8_t>().swap(captureSwizzle);
        // Device is idle at these call sites; any remaining readbacks belong
        // to the retired device, not the replacement device.
        for (auto& r : readbacks) {
            gpu.ForgetBuffer(r.buffer);
            gpu.Dev().destroy(r.buffer);
        }
        readbacks.clear();
    }

    void RenderContext_rhi::SaveBmp(const std::string& path, uint32_t w, uint32_t h, uint32_t pitch,
                                    const uint8_t* bgra) {
        FILE* f = fopen(path.c_str(), "wb");
        if (!f)
            return;
        const uint32_t rowBytes = w * 4;
        const uint32_t fileSize = 14 + 40 + rowBytes * h;
        uint8_t fh[14] = {'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0};
        std::memcpy(fh + 2, &fileSize, 4);
        uint8_t ih[40] = {};
        const uint32_t biSize = 40;
        std::memcpy(ih + 0, &biSize, 4);
        std::memcpy(ih + 4, &w, 4);
        const int32_t negH = -static_cast<int32_t>(h);
        std::memcpy(ih + 8, &negH, 4);
        ih[12] = 1;
        ih[14] = 32;
        const uint32_t imgSize = rowBytes * h;
        std::memcpy(ih + 20, &imgSize, 4);
        fwrite(fh, 1, 14, f);
        fwrite(ih, 1, 40, f);
        std::vector<uint8_t> row(rowBytes);
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t* src = bgra + static_cast<size_t>(y) * pitch;
            for (uint32_t x = 0; x < w; x++) {
                row[x * 4 + 0] = src[x * 4 + 0];
                row[x * 4 + 1] = src[x * 4 + 1];
                row[x * 4 + 2] = src[x * 4 + 2];
                row[x * 4 + 3] = 255;
            }
            fwrite(row.data(), 1, rowBytes, f);
        }
        const bool saved = ferror(f) == 0;
        if (fclose(f) != 0 || !saved) {
            Log("capture", "screenshot write failed: {}", path);
            return;
        }
#ifdef __EMSCRIPTEN__
        perlin_web_saved_screenshot(path.c_str());
#endif
    }

    bool RenderContext_rhi::ReadBackFrame(std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h) {
        const conduit::texture_handle image = gpu.OffscreenTexture();
        if (!image)
            return false;
        conduit::device& dev = gpu.Dev();
        dev.wait_idle();
        w = gpu.TargetWidth();
        h = gpu.TargetHeight();
        const uint32_t align = gpu.Caps().limits.copy_row_pitch_alignment;
        const uint32_t pitch = (w * 4 + align - 1) / align * align;
        conduit::buffer_desc bd;
        bd.size = static_cast<uint64_t>(pitch) * h;
        bd.usage = conduit::buffer_usage::copy_dst;
        bd.memory = conduit::memory_class::readback;
        bd.name = "frame readback";
        const conduit::buffer_handle buffer = dev.create_buffer(bd);
        if (!buffer)
            return false;
        conduit::command_list* list = dev.acquire_command_list(conduit::queue_type::graphics);
        gpu.Transition(*list, image, conduit::state::copy_src);
        conduit::buffer_texture_copy c;
        c.buffer_row_pitch = pitch;
        c.width = w;
        c.height = h;
        list->copy_texture_to_buffer(buffer, image, std::span<const conduit::buffer_texture_copy>(&c, 1));
        dev.submit(conduit::queue_type::graphics, list);
        dev.wait_idle();
        dev.invalidate(buffer, 0, bd.size);
        const uint8_t* data = dev.map(buffer);
        rgba.resize(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; y++)
            std::memcpy(rgba.data() + static_cast<size_t>(y) * w * 4, data + static_cast<size_t>(y) * pitch,
                        static_cast<size_t>(w) * 4);
        gpu.ForgetBuffer(buffer);
        dev.destroy(buffer);
        return true;
    }

}
