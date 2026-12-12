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
// clang-format off
EM_JS(int, perlin_web_renderer_override, (), {
    return Module['perlinRendererOverride'] === 'webgpu' ? 1 :
           Module['perlinRendererOverride'] === 'gles' ? 2 : 0;
});
// clang-format on
#endif

namespace perlin {
    namespace {
        struct ProgramName {
            const char* builtin;

            const char* pack;
            gpu::VertexLayout layout;

            const char* java = nullptr;
        };

        constexpr ProgramName kPrograms[static_cast<size_t>(Program::Count)] = {
            {"terrain_solid", "vv_terrain_solid", gpu::VertexLayout::Terrain, "java_gbuffers_terrain"},
            {"terrain_cutout", "vv_terrain_cutout", gpu::VertexLayout::Terrain, "java_gbuffers_terrain"},
            {"terrain_translucent", "vv_terrain_translucent", gpu::VertexLayout::Terrain,
             "java_gbuffers_water"},
            {"sky", "vv_sky", gpu::VertexLayout::Terrain, "java_gbuffers_skybasic"},
            {"star", "vv_star", gpu::VertexLayout::Position},
            {"sunrise", "vv_sunrise", gpu::VertexLayout::Color},
            {"celestial", "vv_celestial", gpu::VertexLayout::Texture},
            {"cloud", "vv_cloud", gpu::VertexLayout::Texture},
            {"screen", nullptr, gpu::VertexLayout::Position},
            {"ui", nullptr, gpu::VertexLayout::UiInstanced},
            {"post", nullptr, gpu::VertexLayout::Position},
            {nullptr, "vv_shadow", gpu::VertexLayout::Terrain, "vv_shadow"},
            {nullptr, "vv_shadow_cutout", gpu::VertexLayout::Terrain, "vv_shadow_cutout"},
            {nullptr, "vv_shadow_glass", gpu::VertexLayout::Terrain, "vv_shadow_glass"},
            {"celestial", nullptr, gpu::VertexLayout::Texture},
            {"entity_shadow", nullptr, gpu::VertexLayout::Ui},
            {"bloom", nullptr, gpu::VertexLayout::Position},
            {"upscale", nullptr, gpu::VertexLayout::Position},
            {"taa", nullptr, gpu::VertexLayout::Position},
            {"framegen", nullptr, gpu::VertexLayout::Position},
            {"entity", nullptr, gpu::VertexLayout::UiInstanced},
            {"entity_mask", nullptr, gpu::VertexLayout::UiInstanced},
            {"entity_emissive", nullptr, gpu::VertexLayout::UiInstanced},
            {"entity_emissive_only", nullptr, gpu::VertexLayout::UiInstanced},
            {"entity_glint", nullptr, gpu::VertexLayout::UiInstanced},
            {"particle", nullptr, gpu::VertexLayout::UiInstanced},
            {"particle_cutout", nullptr, gpu::VertexLayout::UiInstanced},
            {"weather", nullptr, gpu::VertexLayout::UiInstanced},
            {"cracks", nullptr, gpu::VertexLayout::UiInstanced},
            {"nametag", nullptr, gpu::VertexLayout::UiInstanced},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_deferred1"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite1"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite3"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite4"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite5"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite6"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_composite7"},
            {nullptr, nullptr, gpu::VertexLayout::Position, "java_final"},
            {"particle_instances", nullptr, gpu::VertexLayout::ParticleInstanced},
            {"particle_cutout_instances", nullptr, gpu::VertexLayout::ParticleInstanced},
            {"framegen_motion", nullptr, gpu::VertexLayout::Position},
            {"terrain_depth", "vv_terrain_depth", gpu::VertexLayout::Terrain},
        };

        bool LoadPackBytes(std::vector<uint8_t>& out) {
            std::string embedded;
            if (resources::Read("perlin_shaders.pack", embedded) && !embedded.empty()) {
                out.assign(embedded.begin(), embedded.end());
                return true;
            }
            for (const std::string& path :
                 {paths::ExeDir() + "/perlin_shaders.pack", std::string("perlin_shaders.pack")}) {
                std::ifstream in(path, std::ios::binary);
                if (!in)
                    continue;
                file::ReadRest(in, out);
                if (!out.empty())
                    return true;
            }
            if (const char* env = PERLIN_ENV("PERLIN_SHADER_PACK")) {
                std::ifstream in(env, std::ios::binary);
                file::ReadRest(in, out);
                return !out.empty();
            }
            return false;
        }

        std::string FailureFile() {
            return paths::DataDir() + "/render_failures.txt";
        }

        std::vector<conduit::known_failure> ReadFailures() {
            std::ifstream in(FailureFile());
            if (!in)
                return {};
            return conduit::parse_failures(
                std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
        }

        void WriteFailures(const std::vector<conduit::known_failure>& failures) {
            std::ofstream out(FailureFile(), std::ios::trunc);
            out << conduit::serialize_failures(failures);
        }
    }

    RenderContext_rhi::RenderContext_rhi()
#ifdef __ANDROID__
        : animatedTiles(platform::LowMemoryAndroid() ? 8u << 20 : 32u << 20)
#endif
    {
        programIds.fill(-1);
        programLayouts.fill(gpu::VertexLayout::Ui);
    }

    RenderContext_rhi::~RenderContext_rhi() {
        Shutdown();
    }

    std::string RenderContext_rhi::GpuVendor() const {
        return initialized ? conduit::vendor_name(const_cast<gpu::Gpu&>(gpu).Caps().adapter.vendor_id)
                           : std::string();
    }

    std::string RenderContext_rhi::GpuDescription() const {
        return initialized ? const_cast<gpu::Gpu&>(gpu).Caps().adapter.name : std::string();
    }

    bool RenderContext_rhi::Initialize(RenderSurface& p, const Options& options) {
        surface = &p;
        vsync = options.vsync;
        NativeWindowInfo native = surface->GetNativeWindowInfo();
        surface->GetFramebufferSize(width, height);

        std::vector<uint8_t> pack;
        if (!LoadPackBytes(pack)) {
            Log("render", "the shader pack is missing");
            return false;
        }

        std::string forced = PERLIN_ENV("PERLIN_RENDERER") ? PERLIN_ENV("PERLIN_RENDERER") : options.renderer;
#ifdef __EMSCRIPTEN__
        const int webOverride = perlin_web_renderer_override();
        if (webOverride != 0)
            forced = webOverride == 1 ? "webgpu" : "gles";
        else if ((forced.empty() || forced == "auto") && !options.shaderPack.empty() &&
                 !IsBundledName(options.shaderPack) && !jshader::WebGpuTranslatorAvailable()) {
            const auto selected =
                std::filesystem::path(paths::DataDir()) / "shaderpacks" / options.shaderPack;
            std::error_code ec;
            if (std::filesystem::exists(selected, ec) ||
                std::filesystem::exists(selected.string() + ".zip", ec)) {
                forced = "gles";
                Log("gpu", "keeping WebGL for the installed shader pack (WGSL translation unavailable)");
            }
        }
#endif
        if (!StartDevice(forced, pack, false))
            return false;
        packData = std::move(pack);
        offscreen = gpu.OffscreenTexture().value != 0 || settings.offscreen;

        initialized = true;
        presentApplied = -1;
        nativeWindow = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.window));
        nativeDisplay = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.display));
        adapterName = gpu.Caps().adapter.name;
        rendererName = conduit::api_name(gpu.Api());
        caveCulling = !PERLIN_ENV("PERLIN_NO_CAVECULL");
        Log("render", "{} on {}", rendererName, adapterName);
        features.Init(gpu.Caps().adapter, gpu.Caps().features, paths::DataDir());
        InitDeviceTuner();
        features.TimeEveryFrame(diagnostics::Profile().enabled);
        if (diagnostics::Profile().enabled)
            Log("profile",
                "GPU timestamps measure graphics timeline, including queue waits; asynchronous work may overlap; fused and parallel passes are grouped");
        meshes.Init(gpu);
        if (!CreateStaticResources())
            return false;
#ifdef PERLIN_UWP
        // Submit an actual CoreWindow back buffer before starting any of the
        // optional first-frame services. The OS splash is not our game UI.
        if (!offscreen) {
            Log("uwp", "startup presentation: extent={}x{} minimized={}", width, height,
                surface->WindowMinimized());
            gpu.BeginFrame();
            conduit::swapchain::image image{};
            if (!surface->WindowMinimized() && gpu.AcquireImage(image)) {
                Log("uwp", "startup presentation: image acquired");
                if (auto* list = gpu.Dev().acquire_command_list(conduit::queue_type::graphics)) {
                    PresentClearImage(*list, image);
                    Log("uwp", "startup presentation: Present returned");
                } else {
                    gpu.InvalidateSurface();
                    Log("uwp", "startup presentation: no graphics command list");
                }
            } else {
                Log("uwp", "startup presentation: no image; normal loop will retry");
            }
            gpu.EndFrame();
        }
#endif
        return true;
    }

    bool RenderContext_rhi::StartDevice(const std::string& forced, std::span<const uint8_t> pack,
                                        bool strict) {
        NativeWindowInfo native = surface->GetNativeWindowInfo();
#ifdef PERLIN_MOBILE
        if (!surface->IsHeadless() && !native.window) {
            Log("gpu", "native mobile surface became unavailable during initialization");
            return false;
        }
#endif
        conduit::user_choice user;
        user.api = forced == "auto" || forced.empty() ? conduit::api::none : conduit::api_from_id(forced);
        if (forced == "opengl" || forced == "gl")
            user.api = conduit::api::none;
        // The API choice is a workload decision, not an OS-specific hard override.
        // In particular Android can have faster Vulkan or GLES drivers.
#ifdef PERLIN_UWP
        user.api = conduit::api::d3d12;
#endif
        if constexpr (platform::kAndroidArm32) {
            // Also handles a saved Vulkan preference from a previous ARM64 install.
            user.api = conduit::api::gles;
        }
        user.workload = conduit::workload::draw_heavy;
        user.output_width = static_cast<uint32_t>(std::max(1, width));
        user.output_height = static_cast<uint32_t>(std::max(1, height));
        conduit::system_info system = conduit::query_system();
        if constexpr (platform::kAndroidArm32) {
            const auto tuningBytes = AddressSpaceTuningBytes(system.memory_bytes, true);
            Log("gpu", "ARM32 address-space tuning: host {} MiB, tuning budget {} MiB",
                system.memory_bytes >> 20, tuningBytes >> 20);
            system.memory_bytes = tuningBytes;
        }
#if defined(_WIN32)
        constexpr bool kWindows = true;
#elif defined(__APPLE__)
        constexpr bool kWindows = false;
#else
        constexpr bool kWindows = false;
#endif
        const char* debugger = gfxdebug::Attached();
        // Read the same persisted safety state before creating native queues;
        // GpuFeatures::Init runs after device creation.
        if (const char* reset = PERLIN_ENV("PERLIN_GPU_RESET");
            !reset || !*reset || std::strcmp(reset, "0") == 0) {
            int hangs = 0;
            std::ifstream(paths::DataDir() + "/gpu-hang.txt") >> hangs;
            if (hangs > 0)
                gpu::SafeModeLevel().store(hangs);
        }
        const bool chosenByUser = user.api != conduit::api::none;
        if (debugger && kWindows && !chosenByUser && !strict) {
            user.api = conduit::api::d3d12;
            Log("gpu", "{} attached: starting on Direct3D 12, which it captures without a Vulkan layer",
                debugger);
        }
        conduit::probe_options probeOptions;
        probeOptions.read_caps = !debugger;
        if (debugger && chosenByUser)
            probeOptions.apis = {user.api};
        else if (debugger && kWindows)
            probeOptions.apis = {conduit::api::d3d12, conduit::api::d3d11};
        const conduit::probe probe = conduit::probe_system(probeOptions);
        std::vector<conduit::known_failure> failures =
            debugger ? std::vector<conduit::known_failure>{} : ReadFailures();
        if (debugger)
            Log("gpu", "{} attached: probing without throwaway devices", debugger);
        if (!debugger) {
            const std::string early = paths::DataDir() + "/gpu-early-crash";
            std::error_code ec;
            const auto crashes = std::filesystem::file_size(early, ec);
            if (!ec && crashes >= 2) {
                std::ifstream last(paths::DataDir() + "/gpu-session.txt");
                std::string id;
                conduit::adapter_info crashed;
                if (last >> id >> crashed.vendor_id >> crashed.device_id >> crashed.driver_version) {
                    crashed.api = conduit::api_from_id(id);
                    if (crashed.api != conduit::api::none) {
                        conduit::record_failure(failures, crashed);
                        conduit::record_failure(failures, crashed);
                        WriteFailures(failures);
                        Log("gpu", "the last {} launches crashed early on {}: trying another renderer",
                            crashes, conduit::api_name(crashed.api));
                    }
                }
                std::filesystem::remove(early, ec);
            }
        }
        const conduit::render_profile profile = conduit::choose_profile(probe, user, failures, system);
        if (diagnostics::Profile().enabled)
            Log("gpu", "renderer profile:\n{}", profile.explain());
        for (const std::string& reason : profile.reasons)
            Log("gpu", "{}", reason);

        std::vector<std::pair<conduit::api, uint32_t>> order;
        if (profile.api != conduit::api::none)
            order.emplace_back(profile.api, profile.adapter_index);
        for (const conduit::candidate& c : profile.fallbacks) {
            const auto entry = std::pair{c.adapter.api, c.adapter.index};
            if (std::find(order.begin(), order.end(), entry) == order.end())
                order.push_back(entry);
        }
        if (strict)
            order.erase(std::remove_if(order.begin(), order.end(),
                                       [&](const auto& o) { return o.first != user.api; }),
                        order.end());
        else if (order.empty()) {
#if defined(PERLIN_IOS)
            order.emplace_back(conduit::api::metal, 0);
#elif defined(__ANDROID__)
            if constexpr (!platform::kAndroidArm32)
                order.emplace_back(conduit::api::vulkan, 0);
            order.emplace_back(conduit::api::gles, 0);
#elif defined(__EMSCRIPTEN__)
            order.emplace_back(conduit::api::gles, 0);
#else
            order.emplace_back(conduit::api::vulkan, 0);
#endif
        }

        for (const auto& [api, adapter] : order) {
            // Each fallback gets its own settings rather than inheriting the
            // frame queue, memory and pipeline policy of the failed adapter.
            conduit::probe candidateProbe;
            for (const auto& c : probe.candidates)
                if (c.adapter.api == api && c.adapter.index == adapter)
                    candidateProbe.candidates.push_back(c);
            const auto selected = candidateProbe.candidates.empty()
                                      ? profile
                                      : conduit::choose_profile(candidateProbe, user, failures, system);
            gpu::GpuSettings s;
            s.api = api;
            s.adapterIndex = adapter;
            s.validation = PERLIN_ENV("PERLIN_GPU_VALIDATION") != nullptr;

            s.offscreen = surface->IsHeadless() || PERLIN_ENV("PERLIN_OFFSCREEN") != nullptr;
            s.window = {native.window, native.display, native.wayland};
            s.windowLifetime = native.lifetime;
            s.width = static_cast<uint32_t>(std::max(1, width));
            s.height = static_cast<uint32_t>(std::max(1, height));
            s.present = vsync ? conduit::present_mode::fifo
                              : (selected.tearing ? conduit::present_mode::immediate
                                                  : conduit::present_mode::mailbox);
#ifdef __EMSCRIPTEN__
            s.present = conduit::present_mode::fifo;
#endif
            s.framesInFlight = std::max(1u, selected.frames_in_flight);
            s.hdr = selected.hdr;
#ifdef PERLIN_UWP
            // The game's tone-mapping/UI output is SDR. Do not ask DXGI for an
            // HDR swapchain until the output transform and metadata are supported.
            s.hdr = false;
            // One frame serializes render preparation with the GPU fence. Two
            // allow CPU/GPU overlap without a deep latency-inducing queue.
            s.framesInFlight = (debugger || s.validation || gpu::SafeModeLevel().load() != 0) ? 1u : 2u;
#endif
            s.asyncPipelines = selected.async_pipelines;
            s.pipelineThreads = selected.pipeline_threads;
            // Native capabilities and workload size are checked by Gpu and the schedulers.
            // Keep safe-mode/debugger behavior conservative, but no user opt-in is required.
            const bool advancedQueues = !debugger && !s.validation && gpu::SafeModeLevel().load() == 0 &&
                                        (api == conduit::api::vulkan || api == conduit::api::d3d12);
            s.allowAsyncCompute = advancedQueues && selected.async_compute;
            s.ringChunkBytes =
                std::clamp<uint64_t>(selected.upload_ring_bytes / s.framesInFlight, 1ull << 20, 8ull << 20);
            s.terrainPageBytes = TerrainPageBytes(system.memory_bytes, system.logical_cores,
                                                  system.mobile() || system.browser());
#ifdef __ANDROID__
            if (platform::LowMemoryAndroid()) {
                s.terrainPageBytes = std::min<uint64_t>(s.terrainPageBytes, 16ull << 20);
                s.framesInFlight = std::min(s.framesInFlight, 2u);
                s.ringChunkBytes = std::min<uint64_t>(s.ringChunkBytes, 4ull << 20);
                s.pipelineThreads = std::min(s.pipelineThreads, 2u);
            }
#endif
            std::string error;
            if (!debugger && !PERLIN_ENV("PERLIN_NO_PIPELINE_CACHE"))
                s.pipelineCachePath = paths::DataDir() + "/cache/pipelines_v2_" +
                                      std::string(conduit::api_id(api)) + "_" + std::to_string(adapter) +
                                      ".bin";
            s.asyncFreshUploads = advancedQueues;
            s.asyncLiveUploads = advancedQueues;
            s.parallelUploads = advancedQueues && system.logical_cores >= 6;
            s.parallelSceneRecording =
                s.parallelUploads && !diagnostics::Profile().views && !PERLIN_ENV("PERLIN_NO_PARALLEL_SCENE");
            s.asyncTerrainCompute = s.allowAsyncCompute && !diagnostics::Profile().views;
            settings = s;
            if (gpu.Init(s, pack, &error)) {
                settings = gpu.Settings();
                {
                    const conduit::adapter_info& used = gpu.Caps().adapter;
                    std::ofstream session(paths::DataDir() + "/gpu-session.txt", std::ios::trunc);
                    session << conduit::api_id(used.api) << ' ' << used.vendor_id << ' ' << used.device_id
                            << ' ' << used.driver_version << '\n';
                }
                deviceTier = selected.tier;
#ifdef PERLIN_UWP
                Log("uwp", "SDR output: requested {}x{}, frames in flight {} (bounded GPU overlap)",
                    settings.width, settings.height, settings.framesInFlight);
#endif
                Log("gpu",
                    "host {} cores ({} performance), frames in flight {}, ring chunk {} MiB, async pipelines {}",
                    system.logical_cores, system.performance_cores, s.framesInFlight, s.ringChunkBytes >> 20,
                    s.asyncPipelines);
                Log("gpu", "upload scheduling: fresh async {}, live async {}, parallel upload recording {}",
                    settings.asyncFreshUploads, settings.asyncLiveUploads, settings.parallelUploads);
                Log("gpu",
                    "asynchronous terrain compute eligible {}; independent copy and compute queues {}; parallel scene recording eligible {}",
                    settings.asyncTerrainCompute, gpu.Caps().features.independent_copy_compute,
                    settings.parallelSceneRecording);
                break;
            }
            Log("render", "{} could not start: {}", conduit::api_name(api), error);
            gpu.Shutdown();
            for (const conduit::candidate& c : probe.candidates)
                if (c.adapter.api == api && c.adapter.index == adapter)
                    conduit::record_failure(failures, c.adapter);
            if (!debugger)
                WriteFailures(failures);
        }
        return gpu.Chain() || gpu.OffscreenTexture();
    }

    bool RenderContext_rhi::InitializeOffscreen(const gpu::GpuSettings& s, std::span<const uint8_t> pack,
                                                std::string* error) {
        settings = s;
        settings.offscreen = true;
        packData.assign(pack.begin(), pack.end());
        if (!gpu.Init(settings, packData, error))
            return false;
        settings = gpu.Settings();
        offscreen = true;
        initialized = true;
        width = static_cast<int>(settings.width);
        height = static_cast<int>(settings.height);
        rendererName = conduit::api_name(gpu.Api());
        adapterName = gpu.Caps().adapter.name;
        features.Init(gpu.Caps().adapter, gpu.Caps().features, paths::DataDir());
        meshes.Init(gpu);
        return CreateStaticResources();
    }

    void RenderContext_rhi::Shutdown() {
        if (!initialized && !gpu.Chain() && !gpu.OffscreenTexture())
            return;
        {
            std::error_code ec;
            std::filesystem::remove(paths::DataDir() + "/gpu-early-crash", ec);
        }
        if (cloudJobRunning) {
            cloudJob.wait();
            cloudJobRunning = false;
        }
        gpu.Dev().wait_idle();
        SavePipelineCache();
        FinishReadbacks();
        ClearCapturePool();
        {
            std::unique_lock jpackLock(jpackMutex);
            jpack.reset();
        }
        DestroyStaticResources();
        meshes.Shutdown();
        DestroyUi();
        if (modGpu)
            modGpu->Shutdown();
        modGpu.reset();
        gpu.Shutdown();
        initialized = false;
    }

    int RenderContext_rhi::ProgramIndex(Program program) const {
        return programIds[static_cast<size_t>(program)];
    }

    bool RenderContext_rhi::GpuMemoryUsage(uint64_t& dedicated, uint64_t& shared) {
        if (!initialized)
            return false;
        const conduit::memory_budget b = gpu.Dev().query_memory_budget();
        if (!b.valid)
            return false;
        dedicated = b.device_usage;
        shared = b.host_usage;
        return true;
    }

    bool RenderContext_rhi::MakeTexture(TexRec& rec, uint32_t w, uint32_t h, uint32_t layers, uint32_t mips,
                                        conduit::format format, gpu::SamplerKind sampler, const char* name,
                                        conduit::texture_usage extraUsage) {
        FreeTexture(rec);
        conduit::texture_desc td;
        td.usage = td.usage | extraUsage;
        td.dim = layers > 1 ? conduit::texture_dim::tex2d_array : conduit::texture_dim::tex2d;
        td.format = format;
        td.width = w;
        td.height = h;
        td.depth_or_layers = layers;
        td.mips = mips;
        td.name = name;
        const conduit::texture_handle created = gpu.CreateSampled(td);
        if (!created)
            return false;
        rec.Adopt(gpu, created);
        rec.w = w;
        rec.h = h;
        rec.layers = layers;
        rec.mips = mips;
        rec.format = format;
        rec.sampler = sampler;
        rec.used = true;
        return true;
    }

    bool RenderContext_rhi::ResolvePrograms() {
        uni.ForgetBinders();
        uniformCache.clear();
        emptyUniform = {};
        for (size_t i = 0; i < programIds.size(); i++) {
            const ProgramName& n = kPrograms[i];

            const char* name = javaActive && n.java ? n.java : (packActive && n.pack ? n.pack : n.builtin);
            programIds[i] = name ? gpu.Program(name) : -1;
            builtinPrograms[i] = name && name == n.builtin;
            programLayouts[i] = n.layout;
        }
        for (Program required : {Program::TerrainSolid, Program::Ui, Program::Sky}) {
            if (programIds[static_cast<size_t>(required)] < 0) {
                Log("render", "the shader pack lacks a required program");
                return false;
            }
        }
        UpdateTerrainFormat();
        return true;
    }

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
        const auto mix = [&](int64_t v) { h = (h ^ static_cast<uint64_t>(v)) * 1099511628211ull; };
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
                                  (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan) &&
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
        if (want != packActive) {
            packActive = want;
            gpu.Dev().wait_idle();
            gpu.ClearPipelines();
            if (!ResolvePrograms()) {
                packActive = false;
                ResolvePrograms();
                return false;
            }
        }
        return true;
    }

    bool RenderContext_rhi::CreateStaticResources() {
        if (features.On(gpu::GpuFeatures::GpuCull) && !terrain.Ready()) {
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
        if (!terrain.Ready() && !PERLIN_ENV("PERLIN_NO_GPU_CULL") && !fixedCull.Ready() &&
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
        return CreateScreenTargets();
    }

    void RenderContext_rhi::DestroyStaticResources() {
        terrain.Shutdown();
        fixedCull.Shutdown();
        auto& dev = gpu.Dev();
        terrainCrossover.Reset();
        features.Release(dev);
        generatedFeatures.Release(dev);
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
        for (conduit::buffer_handle* b : {&topSky, &bottomSky, &skyBox, &skyBoxIdx, &screenTri, &starVerts,
                                          &starIdx, &sunriseVerts, &sunriseIdx, &sunVerts, &moonVerts,
                                          &quadIdx, &fanIdx, &customSkyBox, &customSkyCube, &endSkyBox}) {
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
        for (TexRec* t :
             {&lightmap, &sunTex, &moonTex, &endSkyTex, &cloudMapTex, &tileFlagsTex, &crosshair, &javaNoise,
              &javaNormalDef, &javaSpecDef, &javaBlack, &javaCloudWater, &javaMaterials})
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
        const conduit::present_mode want = vsync                          ? conduit::present_mode::fifo
                                           : !gpu.Caps().features.tearing ? conduit::present_mode::mailbox
                                                                          : conduit::present_mode::immediate;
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

    gpu::PipelineKey RenderContext_rhi::KeyFor(const ViewData& view, const DrawState& s) const {
        gpu::PipelineKey k;
        k.program = static_cast<uint16_t>(std::max(0, ProgramIndex(s.program)));
        k.layout = s.layout;
        k.cull = s.cull;
        k.front = s.front;
        k.depthTest = s.depthTest;
        k.depthWrite = s.depthWrite;
        k.depthOp = view.reversedZ ? ReverseOp(s.depthOp) : s.depthOp;
        k.blend = s.blend;
        k.srcColor = s.srcColor;
        k.dstColor = s.dstColor;
        k.srcAlpha = s.srcAlpha;
        k.dstAlpha = s.dstAlpha;
        k.mask = s.mask;
        k.alphaOp = s.alphaOp;
        k.alphaToCoverage = s.alphaToCoverage;
        k.color = view.colorFormat;
        k.depth = view.depthFormat;
        k.colorCount = static_cast<uint8_t>(view.colorCount);
        k.color1 = view.colorFormat1;
        k.color2 = view.colorFormat2;
        return k;
    }

    void RenderContext_rhi::ResetBindings() {
        bound = {};
        model = glm::mat4(1.0f);
        modelIdentity = true;
    }

    void RenderContext_rhi::SetTransform(const glm::mat4& m) {
        model = m;
        modelIdentity = false;
    }

    void RenderContext_rhi::SetMatrix(const float columnMajor[16]) {
        uni.Mat4("u_mvp", columnMajor);
    }

    void RenderContext_rhi::BindTexture(const char* name, conduit::texture_handle texture,
                                        gpu::SamplerKind sampler) {
        const conduit::texture_slot* slot = gpu.Library().find_texture(name);
        if (!slot || !texture)
            return;
        bound.texture[slot->slot] = texture;
        bound.sampler[slot->slot] = sampler;
    }

    bool RenderContext_rhi::Prepare(View view, const DrawState& state, DrawCall& dc) {
        int program = ProgramIndex(state.program);
        if (!frameOpen || program < 0)
            return false;
        ViewData& vd = views[static_cast<size_t>(view)];
        gpu::PipelineKey key = KeyFor(vd, state);
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle textureGroup;
        if (const int variant = gpu.IndexedAtlasProgram(program); variant >= 0 && !PackRunning()) {
            // The indexed shader uses one sampler for all four atlas pages.
            // Do not change sampling semantics for nonstandard bindings.
            const bool compatible = std::ranges::all_of(gpu::kAtlasSlots, [&](uint32_t slot) {
                return bound.sampler[slot] == gpu::SamplerKind::PointMipRepeat;
            });
            if (compatible) {
                auto indexedKey = key;
                indexedKey.program = static_cast<uint16_t>(variant);
                const auto candidate = gpu.Pipeline(indexedKey);
                // A native handle may still be compiling asynchronously. Keep
                // the legacy draw until the optional pipeline is really ready.
                if (gpu.Dev().get_pipeline_status(candidate) == conduit::pipeline_status::ready) {
                    gpu::TextureSet set = bound;
                    set.indexedAtlas = true;
                    textureGroup = gpu.TextureGroup(set);
                    if (textureGroup) {
                        pipeline = candidate;
                        program = variant;
                    }
                }
            }
        }
        if (!pipeline) {
            pipeline = gpu.Pipeline(key);
            textureGroup = {};
        }
        if (!pipeline)
            return false;

        if (builtinIds[0] < 0) {
            static constexpr const char* names[kBuiltinCount] = {
                "u_modelViewProj", "u_viewProj", "u_view", "u_proj", "u_model", "u_viewRect", "u_viewTexel"};
            for (int i = 0; i < kBuiltinCount; i++)
                builtinIds[i] = uni.Id(names[i]);
        }
        const conduit::program_info& info = gpu.ProgramInfo(program);
        const auto& binder = uni.For(info, program);
        const bool builtin = builtinPrograms[static_cast<size_t>(state.program)];
        const uint32_t mask = builtin ? binder.BuiltinMask(builtinIds) : 127u;
        if (mask & 3u) {
            const glm::mat4& viewProj = vd.viewProjection.Get(vd.proj, vd.view);
            if (mask & 1u) {
                const glm::mat4 mvp = modelIdentity ? viewProj : viewProj * model;
                uni.Mat4(builtinIds[0], glm::value_ptr(mvp));
            }
            if (mask & 2u)
                uni.Mat4(builtinIds[1], glm::value_ptr(viewProj));
        }
        if (mask & 4u)
            uni.Mat4(builtinIds[2], glm::value_ptr(vd.view));
        if (mask & 8u)
            uni.Mat4(builtinIds[3], glm::value_ptr(vd.proj));
        if (mask & 16u)
            uni.Mat4(builtinIds[4], glm::value_ptr(model));
        if (mask & 32u) {
            const float rect[4] = {static_cast<float>(vd.x), static_cast<float>(vd.y),
                                   static_cast<float>(vd.w), static_cast<float>(vd.h)};
            uni.Set(builtinIds[5], rect, 4);
        }
        if (mask & 64u) {
            const float texel[4] = {vd.w ? 1.0f / static_cast<float>(vd.w) : 0.0f,
                                    vd.h ? 1.0f / static_cast<float>(vd.h) : 0.0f, 0.0f, 0.0f};
            uni.Set(builtinIds[6], texel, 4);
        }

        dc = {};
        dc.pipeline = pipeline;
        dc.builtinInstances = builtin && state.layout == gpu::VertexLayout::UiInstanced;
        dc.builtinUiOffsets = builtin && (state.layout == gpu::VertexLayout::Ui || dc.builtinInstances);
        if (info.uniform_bytes) {
            if (uniformCache.size() <= static_cast<size_t>(program))
                uniformCache.resize(static_cast<size_t>(program) + 1);
            UniformCache& cache = uniformCache[static_cast<size_t>(program)];
            const uint64_t frameId = gpu.FrameNumber();
            const uint64_t revision = uni.Revision(binder);
            if (cache.valid && cache.frame == frameId && cache.version == revision) {
                dc.uniformChunk = cache.chunk;
                dc.uniformOffset = cache.offset;
            } else {
                const gpu::RingSlice slice = gpu.Ring(info.uniform_bytes, 256);
                if (!slice.data)
                    return false;
                uni.Write(binder, slice.data);
                dc.uniformChunk = slice.chunk;
                dc.uniformOffset = static_cast<uint32_t>(slice.offset);
                cache = {revision, slice.chunk, dc.uniformOffset, frameId, true};
            }
        } else {
            const uint64_t frameId = gpu.FrameNumber();
            if (!emptyUniform.valid || emptyUniform.frame != frameId) {
                const gpu::RingSlice slice = gpu.Ring(256, 256);
                if (!slice.data)
                    return false;
                std::memset(slice.data, 0, 256);
                emptyUniform = {0, slice.chunk, static_cast<uint32_t>(slice.offset), frameId, true};
            }
            dc.uniformChunk = emptyUniform.chunk;
            dc.uniformOffset = emptyUniform.offset;
        }
        dc.textures = textureGroup ? textureGroup : gpu.TextureGroup(bound);
        if (textureGroup)
            indexedAtlasPrepared = true;
        return bool(dc.textures);
    }

    void RenderContext_rhi::Push(View view, const DrawCall& templ, const Source& vertices,
                                 const Source* indices, conduit::index_type indexType, uint32_t first,
                                 uint32_t count, const conduit::rect* scissor) {
        DrawCall dc = templ;
        dc.vertices = vertices.buffer;
        dc.vertexOffset = vertices.offset;
        if (indices) {
            dc.indices = indices->buffer;
            dc.indexOffset = indices->offset;
            dc.indexType = indexType;
        }
        dc.first = first;
        dc.count = count;
        if (scissor) {
            dc.scissor = true;
            dc.rect = *scissor;
        }
        views[static_cast<size_t>(view)].draws.push_back(dc);
    }

    bool RenderContext_rhi::CountedIndirect() const {
        static const int forced =
            PERLIN_ENV("PERLIN_COUNTED_INDIRECT") ? std::atoi(PERLIN_ENV("PERLIN_COUNTED_INDIRECT")) : -1;
        if (forced >= 0)
            return forced > 0;
        const auto& caps = const_cast<gpu::Gpu&>(gpu).Caps();
        if (!caps.features.draw_indirect_count)
            return false;
        const std::string& name = caps.adapter.name;
        return name.find("llvmpipe") != std::string::npos || name.find("lavapipe") != std::string::npos;
    }

    bool RenderContext_rhi::UseMultiDraw() const {
        static const bool off = PERLIN_ENV("PERLIN_NO_MDI") != nullptr;
        return !off && gpu.Caps().features.multi_draw_indirect;
    }

    bool RenderContext_rhi::PushRuns(View view, const DrawCall& templ, conduit::buffer_handle vertexBuffer,
                                     conduit::buffer_handle indexBuffer,
                                     std::span<const gpu::ChunkMeshStore::Run> list, size_t begin,
                                     size_t end) {
        const size_t n = end - begin;
        if (n < 2)
            return false;
        const gpu::RingSlice slice = gpu.Ring(n * sizeof(conduit::draw_indexed_indirect_command), 16);
        if (!slice.data)
            return false;
        auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(slice.data);
        for (size_t i = 0; i < n; i++)
            cmds[i] = {list[begin + i].count, 1, list[begin + i].first, 0, 0};
        DrawCall dc = templ;
        dc.vertices = vertexBuffer;
        dc.vertexOffset = 0;
        dc.indices = indexBuffer;
        dc.indexOffset = 0;
        dc.indexType = conduit::index_type::u32;
        dc.indirect = slice.buffer;
        dc.indirectOffset = slice.offset;
        dc.indirectDraws = static_cast<uint32_t>(n);
        views[static_cast<size_t>(view)].draws.push_back(dc);
        return true;
    }

    bool RenderContext_rhi::EnsureUiCull() {
        if (uiCull.pipeline)
            return true;
        if (uiCull.failed)
            return false;
        uiCull.failed = true;
        if (!gpu.Caps().features.compute_dispatch || gpu.Caps().limits.max_push_constant_bytes < 112)
            return false;
        const conduit::shader_library& library = gpu.Library();
        const conduit::program_info* info = library.find("ui_cull");
        if (!info)
            return false;
        const conduit::shader_target target = gpu.ShaderTarget();
        const auto code = library.code(*info, conduit::shader_stage::compute, target);
        if (code.empty())
            return false;
        conduit::device& dev = gpu.Dev();
        conduit::shader_desc sd;
        sd.stage = conduit::shader_stage::compute;
        sd.format = conduit::shader_library::format_for(target);
        sd.code = code;
        sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
        sd.name = "ui_cull";
        uiCull.shader = dev.create_shader(sd);
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {1, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::compute},
        };
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "ui cull bindings";
        uiCull.bindLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = uiCull.bindLayout;
        pl.push_constant_bytes = 112;
        pl.push_constant_stages = conduit::shader_stage::compute;
        pl.name = "ui cull layout";
        uiCull.layout = dev.create_pipeline_layout(pl);
        conduit::compute_pipeline_desc cp;
        cp.compute = uiCull.shader;
        cp.layout = uiCull.layout;
        cp.name = "ui_cull";
        uiCull.pipeline = uiCull.shader && uiCull.bindLayout && uiCull.layout
                              ? dev.create_compute_pipeline(cp)
                              : conduit::pipeline_handle{};
        uiCull.failed = !uiCull.pipeline;
        return !uiCull.failed;
    }

    void RenderContext_rhi::CoalesceUiInstances(View view, bool preserveCull) {
        auto& draws = views[static_cast<size_t>(view)].draws;
        size_t written = 0;
        for (size_t i = 0; i < draws.size(); ++i) {
            const DrawCall& next = draws[i];
            if (written) {
                DrawCall& a = draws[written - 1];
                if (gpu::CanCoalesceBuiltinInstances(a, next, sizeof(gpu::UiInstance), preserveCull)) {
                    a.instanceCount += next.instanceCount;
                    // Preserve the original sphere test only for byte-identical
                    // bounds. Otherwise coalescing is used without GPU culling.
                    if (!preserveCull)
                        a.cullable = false;
                    continue;
                }
            }
            if (written != i)
                draws[written] = std::move(draws[i]);
            ++written;
        }
        draws.resize(written);
    }

    void RenderContext_rhi::BatchUiDraws(View view, bool cull) {
        std::vector<DrawCall>& draws = views[static_cast<size_t>(view)].draws;
        if (draws.empty() ||
            (draws.size() == 1 && !(cull && draws[0].cullable && draws[0].instanceCount > 1)))
            return;
        constexpr uint64_t kInst = sizeof(gpu::UiInstance);
        const auto batchable = [](const DrawCall& d) {
            return !d.compactParticles && d.instances && d.indices && !d.indirectDraws &&
                   d.instanceCount != 0 && d.indexType == conduit::index_type::u32 &&
                   d.vertexOffset % sizeof(UiVertex) == 0 && d.indexOffset % 4 == 0 &&
                   d.instanceOffset % kInst == 0;
        };
        const auto same = [](const DrawCall& a, const DrawCall& b) {
            return a.pipeline == b.pipeline && a.uniformChunk == b.uniformChunk &&
                   a.uniformOffset == b.uniformOffset && a.textures == b.textures &&
                   a.vertices == b.vertices && a.indices == b.indices && a.instances == b.instances &&
                   a.scissor == b.scissor &&
                   (!a.scissor || (a.rect.x == b.rect.x && a.rect.y == b.rect.y &&
                                   a.rect.width == b.rect.width && a.rect.height == b.rect.height));
        };
        // Read runs from left to right; output never overtakes the unread
        // input. Keep the view's allocation for subsequent frames.
        size_t written = 0;
        const auto retain = [&](size_t index) {
            if (written != index)
                draws[written] = std::move(draws[index]);
            ++written;
        };
        for (size_t i = 0; i < draws.size();) {
            size_t j = i + 1;
            if (batchable(draws[i]))
                while (j < draws.size() && batchable(draws[j]) && same(draws[i], draws[j]))
                    j++;
            const size_t n = j - i;
            if (n < 2 && !(cull && batchable(draws[i]) && draws[i].cullable && draws[i].instanceCount > 1)) {
                retain(i);
                i = j;
                continue;
            }
            bool cullRun = cull;
            for (size_t k = i; k < j && cullRun; k++)
                cullRun = draws[k].cullable;
            DrawCall merged = draws[i];
            merged.vertexOffset = 0;
            merged.indexOffset = 0;
            merged.instanceOffset = 0;
            merged.first = merged.count = 0;
            merged.indirectDraws = static_cast<uint32_t>(n);
            const auto command = [&](const DrawCall& d, uint32_t* c) {
                c[0] = d.count;
                c[1] = d.instanceCount;
                c[2] = static_cast<uint32_t>(d.indexOffset / 4) + d.first;
                c[3] = static_cast<uint32_t>(d.vertexOffset / sizeof(UiVertex));
                c[4] = static_cast<uint32_t>(d.instanceOffset / kInst);
            };
            if (cullRun && uiCull.entries.size() + n <= uiCull.capacity) {
                merged.indirect = uiCull.output;
                merged.indirectOffset =
                    uiCull.entries.size() * sizeof(conduit::draw_indexed_indirect_command);
                for (size_t k = i; k < j; k++) {
                    UiCullEntry e{};
                    command(draws[k], e.command);
                    std::memcpy(e.bounds, draws[k].bounds, sizeof(e.bounds));
                    uiCull.entries.push_back(e);
                }
            } else {
                const gpu::RingSlice slice = gpu.Ring(n * sizeof(conduit::draw_indexed_indirect_command), 16);
                if (!slice.data) {
                    for (size_t k = i; k < j; ++k)
                        retain(k);
                    i = j;
                    continue;
                }
                auto* cmds = reinterpret_cast<uint32_t*>(slice.data);
                for (size_t k = i; k < j; k++)
                    command(draws[k], cmds + (k - i) * 5);
                merged.indirect = slice.buffer;
                merged.indirectOffset = slice.offset;
            }
            draws[written++] = std::move(merged);
            i = j;
        }
        draws.resize(written);
    }

    void RenderContext_rhi::RecordUiCull(conduit::command_list& list) {
        if (uiCull.entries.empty())
            return;
        const uint64_t align = std::max<uint64_t>(256, gpu.Caps().limits.storage_buffer_alignment);
        const uint64_t bytes = uiCull.entries.size() * sizeof(UiCullEntry);
        const gpu::RingSlice slice = gpu.Ring(bytes, align);
        if (!slice.data) {
            uiCull.entries.clear();
            return;
        }
        std::memcpy(slice.data, uiCull.entries.data(), bytes);
        conduit::bind_group_entry entries[2] = {};
        entries[0].binding = 0;
        entries[0].buffer = {slice.buffer, slice.offset, bytes};
        entries[1].binding = 1;
        entries[1].buffer = {uiCull.output, 0, 0};
        conduit::bind_group_desc bg;
        bg.layout = uiCull.bindLayout;
        bg.entries = entries;
        bg.per_frame = true;
        bg.name = "ui cull group";
        const conduit::bind_group_handle group = gpu.Dev().create_bind_group(bg);
        if (group) {
            struct {
                float planes[6][4];
                uint32_t count, pad[3];
            } push{};
            const Frustum f = Frustum::FromViewProjection(glm::make_mat4(frame.viewProjection));
            std::memcpy(push.planes, f.planes, sizeof(push.planes));
            push.count = static_cast<uint32_t>(uiCull.entries.size());
            list.barrier(conduit::buffer_barrier{uiCull.output, conduit::state::indirect_argument,
                                                 conduit::state::shader_write});
            list.set_pipeline(uiCull.pipeline);
            list.set_bind_group(0, group);
            list.push_constants(&push, sizeof push);
            list.dispatch((push.count + 63) / 64, 1, 1);
            list.barrier(conduit::buffer_barrier{uiCull.output, conduit::state::shader_write,
                                                 conduit::state::indirect_argument});
        }
        uiCull.entries.clear();
    }

    void RenderContext_rhi::Submit(View view, const DrawState& state, const Source& vertices,
                                   const Source* indices, conduit::index_type indexType, uint32_t first,
                                   uint32_t count, const conduit::rect* scissor) {
        DrawCall dc;
        if (count && vertices.buffer && (!indices || indices->buffer) && Prepare(view, state, dc))
            Push(view, dc, vertices, indices, indexType, first, count, scissor);
        ResetBindings();
    }

    void RenderContext_rhi::Replay(conduit::command_list& list, std::span<const DrawCall> draws) {
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle textures;
        conduit::buffer_handle vb, ib, instB;
        uint64_t vbo = 0, ibo = 0, instO = 0;
        conduit::index_type it = conduit::index_type::u32;
        uint32_t chunk = ~0u;
        uint32_t boundOffset = ~0u;
        bool scissored = false;
        conduit::rect lastScissor{};
        const auto sameRect = [](const conduit::rect& a, const conduit::rect& b) {
            return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
        };
        const bool counted = gpu.Caps().features.draw_indirect_count && CountedIndirect();
        const uint32_t indirectLimit = gpu.Caps().limits.max_indirect_draw_count;
        // Built-in shaders do not consume draw ID. Runtime shader packs may do so.
        const bool merge = !javaActive && !packActive && !PackRunning() && !counted && UseMultiDraw() &&
                           !PERLIN_ENV("PERLIN_NO_INDIRECT_MERGE") && !diagnostics::Profile().views;
        static const char* skipPipe = std::getenv("PERLIN_SKIP_PIPE");
        const auto api = gpu.Api();
        const bool normalizeOffsets = !PERLIN_ENV("PERLIN_NO_DIRECT_DRAW_OFFSETS") &&
                                      (api == conduit::api::d3d12 || api == conduit::api::vulkan);
        for (size_t i = 0; i < draws.size(); ++i) {
            const DrawCall& dc = draws[i];
            if (skipPipe && std::strcmp(gpu.PipelineName(dc.pipeline), skipPipe) == 0)
                continue;
            uint32_t drawCount = dc.indirectDraws;
            if (merge && drawCount && !dc.countBuffer && dc.indices) {
                conduit::indexed_draw_range range{dc.indirect, dc.indirectOffset, drawCount};
                while (i + 1 < draws.size()) {
                    const auto& n = draws[i + 1];
                    if (n.countBuffer || n.pipeline != dc.pipeline || n.uniformChunk != dc.uniformChunk ||
                        n.uniformOffset != dc.uniformOffset || n.textures != dc.textures ||
                        n.vertices != dc.vertices || n.vertexOffset != dc.vertexOffset ||
                        n.indices != dc.indices || n.indexOffset != dc.indexOffset ||
                        n.indexType != dc.indexType || n.instances != dc.instances ||
                        n.instanceOffset != dc.instanceOffset || n.scissor != dc.scissor ||
                        (n.scissor && !sameRect(n.rect, dc.rect)) ||
                        !conduit::merge_indexed_draw_ranges(
                            range, {n.indirect, n.indirectOffset, n.indirectDraws}, indirectLimit))
                        break;
                    ++i;
                }
                drawCount = range.count;
            }
            const bool normalize = normalizeOffsets && dc.builtinUiOffsets && dc.indices &&
                                   !drawCount && !dc.compactParticles;
            const auto direct =
                normalize
                    ? gpu::NormalizeDirectDraw(dc.vertexOffset, sizeof(UiVertex), dc.indexOffset,
                                               dc.indexType == conduit::index_type::u16 ? 2u : 4u, dc.first,
                                               dc.count, dc.instances ? dc.instanceOffset : 0,
                                               dc.instances ? sizeof(gpu::UiInstance) : 0, dc.instanceCount)
                    : gpu::DirectDrawOffsets{};
            const uint64_t vertexOffset = direct.valid ? 0 : dc.vertexOffset;
            const uint64_t indexOffset = direct.valid ? 0 : dc.indexOffset;
            const uint64_t instanceOffset = direct.valid ? 0 : dc.instanceOffset;
            bool pipelineChanged = false;
            if (dc.pipeline != pipeline) {
                static const bool pipeMarks = diagnostics::Profile().views;
                if (pipeMarks)
                    features.Mark(list, gpu.PipelineName(dc.pipeline));
                list.set_pipeline(dc.pipeline);
                pipeline = dc.pipeline;
                pipelineChanged = true;
            }
            if (pipelineChanged || dc.uniformChunk != chunk || dc.uniformOffset != boundOffset) {
                const uint32_t offset = dc.uniformOffset;
                list.set_bind_group(0, gpu.UniformGroup(dc.uniformChunk),
                                    std::span<const uint32_t>(&offset, 1));
                chunk = dc.uniformChunk;
                boundOffset = offset;
            }
            if (pipelineChanged || dc.textures != textures) {
                list.set_bind_group(1, dc.textures);
                textures = dc.textures;
            }
            if (dc.vertices != vb || vertexOffset != vbo) {
                list.set_vertex_buffer(0, dc.vertices, vertexOffset);
                vb = dc.vertices;
                vbo = vertexOffset;
            }
            if (dc.instances && (dc.instances != instB || instanceOffset != instO)) {
                list.set_vertex_buffer(1, dc.instances, instanceOffset);
                instB = dc.instances;
                instO = instanceOffset;
            }
            if (dc.indices) {
                if (dc.indices != ib || indexOffset != ibo || dc.indexType != it) {
                    list.set_index_buffer(dc.indices, dc.indexType, indexOffset);
                    ib = dc.indices;
                    ibo = indexOffset;
                    it = dc.indexType;
                }
            }
            if (dc.scissor) {
                if (!scissored || !sameRect(lastScissor, dc.rect))
                    list.set_scissor(dc.rect);
                lastScissor = dc.rect;
                scissored = true;
            } else if (scissored) {
                list.set_scissor({0, 0, gpu.TargetWidth(), gpu.TargetHeight()});
                scissored = false;
            }
            if (drawCount && dc.countBuffer)
                list.draw_indexed_indirect_count(dc.indirect, dc.indirectOffset, dc.countBuffer,
                                                 dc.countOffset, drawCount,
                                                 sizeof(conduit::draw_indexed_indirect_command));
            else if (drawCount > 1 && counted && drawCount <= indirectLimit) {
                const gpu::RingSlice slice = gpu.Ring(sizeof(uint32_t), 4);
                if (slice.data) {
                    std::memcpy(slice.data, &drawCount, sizeof(uint32_t));
                    list.draw_indexed_indirect_count(dc.indirect, dc.indirectOffset, slice.buffer,
                                                     slice.offset, drawCount,
                                                     sizeof(conduit::draw_indexed_indirect_command));
                } else {
                    list.draw_indexed_indirect(dc.indirect, dc.indirectOffset, drawCount,
                                               sizeof(conduit::draw_indexed_indirect_command));
                }
            } else if (drawCount)
                list.draw_indexed_indirect(dc.indirect, dc.indirectOffset, drawCount,
                                           sizeof(conduit::draw_indexed_indirect_command));
            else if (dc.indices)
                list.draw_indexed(dc.count, dc.instanceCount, direct.valid ? direct.firstIndex : dc.first,
                                  direct.valid ? direct.baseVertex : 0,
                                  direct.valid ? direct.firstInstance : 0);
            else
                list.draw(dc.count, dc.instanceCount, dc.first, 0);
        }
        (void)chunk;
    }

    glm::mat4 RenderContext_rhi::ReverseDepth(const glm::mat4& m) {
        glm::mat4 r = m;
        for (int col = 0; col < 4; col++)
            r[col][2] = m[col][3] - m[col][2];
        return r;
    }

    conduit::compare_op RenderContext_rhi::ReverseOp(conduit::compare_op op) {
        switch (op) {
        case conduit::compare_op::less:
            return conduit::compare_op::greater;
        case conduit::compare_op::less_equal:
            return conduit::compare_op::greater_equal;
        case conduit::compare_op::greater:
            return conduit::compare_op::less;
        case conduit::compare_op::greater_equal:
            return conduit::compare_op::less_equal;
        default:
            return op;
        }
    }

    bool RenderContext_rhi::StageReversed(const Stage& stage) {
        for (View v : stage.views)
            if (v == View::ShadowBuild || v == View::ShadowGlass || v == View::ShadowEntity)
                return false;
        return true;
    }

    void RenderContext_rhi::ConvertDepth(const float in[16], float out[16]) const {
        const glm::mat4 r = ReverseDepth(glm::make_mat4(in));
        std::memcpy(out, glm::value_ptr(r), sizeof(float) * 16);
    }

    void RenderContext_rhi::PlanViews(const FrameParams& params) {
        for (ViewData& v : views) {
            v.draws.clear();
            v.x = v.y = 0;
            v.w = static_cast<uint32_t>(width);
            v.h = static_cast<uint32_t>(height);
            v.view = glm::mat4(1.0f);
            v.proj = glm::mat4(1.0f);
            v.reversedZ = true;
            v.colorFormat = gpu.TargetFormat();
            v.depthFormat = conduit::format::d32_float;
        }
        for (View v : {View::ShadowBuild, View::ShadowGlass, View::ShadowEntity})
            views[static_cast<size_t>(v)].reversedZ = false;
        const glm::mat4 worldProj = ReverseDepth(glm::make_mat4(params.viewProjection));
        for (View v : {View::World, View::WorldLate, View::Entity, View::Late}) {
            views[static_cast<size_t>(v)].proj = worldProj;
        }
        views[static_cast<size_t>(View::Hand)].proj = ReverseDepth(glm::make_mat4(params.handProjection));
        const glm::mat4 ortho = ReverseDepth(glm::orthoRH_ZO(
            0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, -1000.0f, 1000.0f));
        for (View v : {View::HudDoll, View::Debug, View::Gui, View::Doll, View::Top, View::ExportUi})
            views[static_cast<size_t>(v)].proj = ortho;
    }

    void RenderContext_rhi::SetFrameUniforms(const FrameParams& params) {
        uni.Set("u_camera", params.cameraPosition, 3);
        uni.Set("u_fogColor", params.fogColor, 4);
        const float env[4] = {params.environmentalFogStart, params.environmentalFogEnd,
                              params.renderDistanceFogStart, params.renderDistanceFogEnd};
        uni.Set("u_fogEnv", env, 4);
        const auto invFog = [](float start, float end) {
            const float span = end - start;
            return span >= 0.00001f && std::isfinite(span) ? 1.0f / span : 0.0f;
        };
        const float fogSky[4] = {params.skyFogEnd, params.cloudFogEnd, invFog(env[0], env[1]),
                                 invFog(env[2], env[3])};
        uni.Set("u_fogSky", fogSky, 4);
        const auto tile = static_cast<unsigned>(std::max(1, tileSize));
        // Only power-of-two mip grids are nested. Zero is the conservative
        // fallback for NPOT tiles or older render/shader combinations.
        const float texInfo[4] = {1.0f / static_cast<float>(tile), params.rgss ? 1.0f : 0.0f,
                                  std::has_single_bit(tile) ? static_cast<float>(std::bit_width(tile)) : 0.0f,
                                  0.0f};
        uni.Set("u_textureInfo", texInfo, 4);
        const float sunY = std::cos(params.sky.sunAngle);
        const float sun[4] = {-std::sin(params.sky.sunAngle), sunY, 0.0f,
                              std::clamp((sunY + 0.1f) / 0.35f, 0.0f, 1.0f)};
        uni.Set("u_sunDir", sun, 4);
        const float time[4] = {params.timeSeconds, params.sky.rainBrightness, params.sky.starBrightness,
                               0.0f};
        uni.Set("u_time", time, 4);
        const float skyParams[4] = {params.cloud.height, std::floor(static_cast<float>(params.sky.moonPhase)),
                                    params.sky.enabled ? 1.0f : 0.0f,
                                    static_cast<float>(params.cameraMedium)};
        uni.Set("u_skyParams", skyParams, 4);
        const float held[4] = {params.heldLight, 0.0f, 0.0f, 0.0f};
        uni.Set("u_heldLight", held, 4);
        const int dynCount = params.dynMode ? std::clamp(params.dynCount, 0, 8) : 0;
        const float dyn[4] = {static_cast<float>(params.dynMode), static_cast<float>(dynCount),
                              params.waterSurfaceAbove, gpu::DynamicLightUpperBytes(params.dynLights, dynCount)};
        uni.Set("u_dynParams", dyn, 4);
        uni.Set("u_dynLights", &params.dynLights[0][0], 32);
        uni.Set("u_packSettings", &params.packSettings[0], 32);
        {
            const auto smooth = [](float e0, float e1, float x) {
                const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            const auto mixf = [](float a, float b, float t) { return a + (b - a) * t; };
            const float h = sunY;
            const float sSun = params.packSettings[3], sAmbient = params.packSettings[4],
                        sNight = params.packSettings[27];
            const float rain = std::clamp((1.0f - params.sky.rainBrightness) * 2.0f, 0.0f, 1.0f);
            float mainLight[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (h >= 0.0f) {
                const float airmass = 1.0f / (std::max(h, 0.0f) + 0.075f);
                const float k = 2.7f * smooth(-0.04f, 0.10f, h) * sSun;
                const float ext[3] = {0.19f, 0.46f, 1.05f};
                const float warm[3] = {1.0f, 0.97f, 0.91f};
                for (int i = 0; i < 3; i++)
                    mainLight[i] = std::exp(-ext[i] * airmass * 0.17f) * k * warm[i];
            } else {
                const float moon[3] = {0.42f, 0.55f, 0.95f};
                const float k = 0.80f * smooth(-0.02f, 0.12f, -h) * sSun * sNight;
                for (int i = 0; i < 3; i++)
                    mainLight[i] = moon[i] * k;
            }
            for (int i = 0; i < 3; i++)
                mainLight[i] *= mixf(1.0f, 0.18f, rain);
            uni.Set("u_lightMain", mainLight, 4);
            const float day = smooth(-0.18f, 0.12f, h);
            const float twilight = smooth(-0.24f, 0.0f, h) * (1.0f - smooth(0.02f, 0.40f, h));
            const float noon[3] = {0.50f * 1.45f, 0.61f * 1.45f, 0.80f * 1.45f};
            const float dusk[3] = {0.66f * 0.72f, 0.48f * 0.72f, 0.58f * 0.72f};
            const float night[3] = {0.135f * sNight, 0.170f * sNight, 0.265f * sNight};
            float sky[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int i = 0; i < 3; i++)
                sky[i] = mixf(mixf(night[i], noon[i], day), dusk[i], twilight * 0.75f);
            const float luma = sky[0] * 0.2126f + sky[1] * 0.7152f + sky[2] * 0.0722f;
            const float grey[3] = {luma * 0.88f * 0.8f, luma * 0.92f * 0.8f, luma * 1.0f * 0.8f};
            for (int i = 0; i < 3; i++)
                sky[i] = mixf(sky[i], grey[i], rain) * sAmbient;
            uni.Set("u_lightSky", sky, 4);
        }
        const float tiles[4] = {params.waterTile, params.lavaTile, params.waterFlowTile, params.lavaFlowTile};
        uni.Set("u_tiles", tiles, 4);
        uni.Vec4("u_chunk", 1.0f, 0.0f, 0.0f, 0.0f);
        if (javaActive)
            FeedJavaUniforms(params);
    }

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
        features.GpuBegin(dev, *list, gpu.FrameSlot(), gpu.Frames(), occlusionSample, terrainTimingSample, tunerSample);
        if (const auto timing = features.TakeTunerTiming(); timing.sample && tuner.Observe(timing.sample, timing.ms)) {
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
                        std::ranges::any_of(candidate.views,
                                            [](View v) { return v == View::Hand || v == View::Gui; }))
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
                std::ranges::any_of(stage.views, [](View v) { return v == View::Hand || v == View::Gui; })) {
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

    void RenderContext_rhi::UploadLightmap(const uint8_t* pixels) {
        if (lightmapValid && std::memcmp(lastLightmap, pixels, kLightmapBytes) == 0)
            return;
        std::memcpy(lastLightmap, pixels, kLightmapBytes);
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

    void RenderContext_rhi::ResolveCapture(conduit::command_list& list, const Target& target) {
        std::vector<CaptureSink> sinks;
        std::vector<std::string> shots;
        {
            std::lock_guard lock(captureMutex);
            sinks.assign(std::make_move_iterator(pendingSinks.begin()),
                         std::make_move_iterator(pendingSinks.end()));
            pendingSinks.clear();
            shots.swap(pendingShots);
        }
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
        const auto reusable =
            std::ranges::find_if(capturePool, [&](const CaptureBuffer& b) { return b.bytes == bd.size; });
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
                    for (uint32_t y = 0; y < r.h; y++)
                        for (uint32_t x = 0; x < r.w; x++)
                            std::swap(swapped[static_cast<size_t>(y) * r.pitch + x * 4],
                                      swapped[static_cast<size_t>(y) * r.pitch + x * 4 + 2]);
                    bgra = swapped.data();
                }
                for (CaptureSink& sink : r.sinks)
                    sink(r.w, r.h, r.pitch, bgra, false);
                for (const std::string& path : r.paths)
                    SaveBmp(path, r.w, r.h, r.pitch, bgra);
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

    bool RenderContext_rhi::RequestRendererSwitch(const std::string& id) {
#ifdef __EMSCRIPTEN__
        // A browser canvas cannot change context type, and synchronous GPU
        // readback for migrating resources is not supported. Settings already
        // persist the renderer preference for the next page load.
        (void)id;
        return false;
#endif
        if (!initialized || offscreen)
            return false;
        std::lock_guard lock(switchMutex);
        requestedSwitch = id;
        return true;
    }

    bool RenderContext_rhi::RendererSwitchPending() const {
        std::lock_guard lock(switchMutex);
        return !requestedSwitch.empty();
    }

    conduit::api RenderContext_rhi::AutoApi() {
#if defined(_WIN32)
        constexpr bool kWindows = true;
#elif defined(__APPLE__)
        constexpr bool kWindows = false;
#else
        constexpr bool kWindows = false;
#endif
        const bool debugger = gfxdebug::Attached() != nullptr;
        conduit::probe_options probeOptions;
        probeOptions.read_caps = !debugger;
        if (debugger && kWindows)
            probeOptions.apis = {conduit::api::d3d12, conduit::api::d3d11};
        const conduit::probe probe = conduit::probe_system(probeOptions);
        conduit::user_choice user;
#ifdef PERLIN_UWP
        user.api = conduit::api::d3d12;
#endif
        user.workload = conduit::workload::draw_heavy;
        user.output_width = static_cast<uint32_t>(std::max(1, width));
        user.output_height = static_cast<uint32_t>(std::max(1, height));
        return conduit::choose_profile(probe, user,
                                       debugger ? std::vector<conduit::known_failure>{} : ReadFailures(),
                                       conduit::query_system())
            .api;
    }

    void RenderContext_rhi::ApplySwitchTo(const std::string& id) {
        const conduit::api target = id == "auto" ? AutoApi() : conduit::api_from_id(id);
        if (target == conduit::api::none || target == gpu.Api()) {
            Log("render", "staying on {}", rendererName);
            return;
        }
        RebuildDevice(conduit::api_id(target));
    }

    bool RenderContext_rhi::RebuildDevice(const std::string& id) {
        if (!initialized || frameOpen)
            return false;
        const conduit::api target = conduit::api_from_id(id);
        const conduit::api previous = gpu.Api();
        if (target == conduit::api::none)
            return false;
        const std::vector<uint8_t>& pack = packData;
        if (pack.empty()) {
            Log("render", "cannot switch: the shader pack is missing");
            return false;
        }
        Log("render", "switching {} to {}", rendererName, conduit::api_name(target));

        if (cloudJobRunning) {
            cloudJob.wait();
            cloudJobRunning = false;
        }
        gpu.Dev().wait_idle();
        FinishReadbacks();
        ClearCapturePool();
        ReleaseFrameMeshes();

        const bool hadPack = jpack != nullptr;
        {
            std::unique_lock jpackLock(jpackMutex);
            jpack.reset();
        }
        jpackReady = false;

        const std::vector<gpu::PipelineKey> warmKeys = gpu.PipelineKeys();
        gpu::ChunkMeshStore::Backup chunkBackup = meshes.Save();
        std::vector<gpu::Gpu::BufferSource> uiSources;
        for (UiPage& p : uiPages) {
            if (!p.live)
                continue;
            uiSources.push_back({p.vb.Buffer(), p.vb.BarrierState(), p.vb.Bytes()});
            uiSources.push_back({p.ib.Buffer(), p.ib.BarrierState(), p.ib.Bytes()});
        }
        std::vector<std::vector<uint8_t>> uiBlobs = gpu.ReadBuffers(uiSources);

        std::vector<TexRec> uiSaved;
        uiSaved.reserve(uiTextures.size());
        for (const TexRec& t : uiTextures)
            uiSaved.push_back(t.Describe());
        {
            std::vector<conduit::texture_handle> handles;
            for (const TexRec& t : uiTextures)
                handles.push_back(t.used ? t.handle : conduit::texture_handle{});
            std::vector<std::vector<uint8_t>> pixels = gpu.ReadTextures(handles);
            for (size_t i = 0; i < uiSaved.size() && i < pixels.size(); i++)
                uiSaved[i].backup = std::move(pixels[i]);
        }
        std::vector<uint8_t> flagsSaved = tileFlagData;
        std::vector<uint8_t> atlasSaved = std::move(atlasSource);
        const int atlasTilesSaved = atlasTiles, tilePxSaved = tileSize;
        const Texture sunSaved = sunSource, moonSaved = moonSource, cloudSaved = cloudSource,
                      iconSaved = iconSource, endSkySaved = endSkySource;
        uint8_t lightmapSaved[kLightmapBytes];
        std::memcpy(lightmapSaved, lastLightmap, kLightmapBytes);
        const bool lightmapWas = lightmapValid;

        for (TexRec& t : uiTextures)
            if (t.used)
                FreeTexture(t);
        DestroyStaticResources();
        meshes.ReleaseGpu();
        for (UiPage& p : uiPages)
            for (gpu::Arena* a : {&p.vb, &p.ib}) {
                if (a->Buffer()) {
                    gpu.ForgetBuffer(a->Buffer());
                    gpu.Dev().destroy(a->Buffer());
                }
                a->Detach();
            }
        if (modGpu)
            modGpu->Shutdown();
        modGpu.reset();
        gpu.Shutdown();
        initialized = false;
        uniformCache.clear();
        emptyUniform = {};
        bound = {};
        lightmapValid = false;
        atlasTiles = 0;

        const auto bringUp = [&](const std::string& api) {
            if (!offscreen && surface) {
                surface->RenewRenderSurface();
                const NativeWindowInfo native = surface->GetNativeWindowInfo();
                settings.window = {native.window, native.display, native.wayland};
                settings.windowLifetime = native.lifetime;
                nativeWindow = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.window));
                nativeDisplay = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(native.display));
                int fw = 0, fh = 0;
                surface->GetFramebufferSize(fw, fh);
                if (fw > 0 && fh > 0) {
                    width = fw;
                    height = fh;
                    settings.width = static_cast<uint32_t>(fw);
                    settings.height = static_cast<uint32_t>(fh);
                }
            }
            if (offscreen && width > 0 && height > 0) {

                settings.width = static_cast<uint32_t>(width);
                settings.height = static_cast<uint32_t>(height);
            }
            settings.api = conduit::api_from_id(api);
            const bool started = offscreen ? gpu.Init(settings, pack, nullptr) : StartDevice(api, pack, true);
            if (!started) {
                gpu.Shutdown();
                return false;
            }
            initialized = true;
            presentApplied = -1;
            features.Init(gpu.Caps().adapter, gpu.Caps().features, paths::DataDir());
            meshes.Init(gpu);
            if (!CreateStaticResources()) {
                gpu.Shutdown();
                initialized = false;
                return false;
            }
            return true;
        };
        bool ok = bringUp(id);
        if (!ok) {
            Log("render", "{} failed; returning to {}", conduit::api_name(target),
                conduit::api_name(previous));
            ok = bringUp(conduit::api_id(previous));
        }
        if (!ok) {
            Log("render", "no renderer could be restored");
            return false;
        }

        adapterName = gpu.Caps().adapter.name;
        rendererName = conduit::api_name(gpu.Api());

        cam = CameraHistory{};
        frameOpen = false;
        for (const gpu::PipelineKey& key : warmKeys)
            gpu.Pipeline(key);
        meshes.Load(std::move(chunkBackup));
        size_t blob = 0;
        for (UiPage& p : uiPages) {
            if (!p.live)
                continue;
            for (gpu::Arena* a : {&p.vb, &p.ib}) {
                if (a->Rebuild(gpu.Dev()) && blob < uiBlobs.size() && !uiBlobs[blob].empty())
                    gpu.WriteBuffer(*a, 0, uiBlobs[blob].data(), uiBlobs[blob].size());
                blob++;
            }
        }
        for (size_t i = 0; i < uiSaved.size() && i < uiTextures.size(); i++) {
            const TexRec& s = uiSaved[i];
            if (!s.used || s.backup.empty() ||
                s.backup.size() != gpu::ui_texture::PackedBytes(s.w, s.h, s.mips))
                continue;
            if (MakeTexture(uiTextures[i], s.w, s.h, 1, s.mips, s.format, s.sampler, "ui texture")) {
                size_t offset = 0;
                for (uint32_t mip = 0; mip < s.mips; ++mip) {
                    const auto w = gpu::ui_texture::MipExtent(s.w, mip),
                               h = gpu::ui_texture::MipExtent(s.h, mip);
                    gpu.WriteTexture(uiTextures[i].handle, 0, 0, 0, w, h, s.backup.data() + offset, 0, mip);
                    offset += static_cast<size_t>(w) * h * 4;
                }
            }
        }
        if (!atlasSaved.empty())
            UploadAtlas(atlasSaved.data(), tilePxSaved, atlasTilesSaved);
        if (sunSaved.width > 0 || cloudSaved.width > 0)
            UploadSkyTextures(sunSaved, moonSaved, cloudSaved);
        if (endSkySaved.width > 0)
            UploadEndSkyTexture(endSkySaved);
        if (!flagsSaved.empty())
            UploadTileFlags(flagsSaved);
        if (iconSaved.width > 0)
            UploadCrosshair(iconSaved);
        if (lightmapWas)
            UploadLightmap(lightmapSaved);
        if (hadPack && !jpackPath.empty()) {
            auto pack = std::make_unique<gpu::JavaPack>(gpu, meshes);
            gpu::JavaPack::Config config;
            config.path = jpackPath;
            for (const auto& kv : jpackOptions)
                config.options[kv.first] = kv.second;
            config.dimension = jpackDimension;
            config.blockName = blockNames;
            config.blockEmission = blockEmission;
            config.shadowResolutionLimit = PackShadowLimit();
            config.shadowInterval = PackShadowInterval();
            config.shadowCache = !PERLIN_ENV("PERLIN_PACK_NO_SHADOW_CACHE");
            std::string why;
            if (pack->Load(config, why)) {
                pack->SetAtlas(atlasSource.data(), tileSize, atlasTiles);
                {
                    std::unique_lock jpackLock(jpackMutex);
                    jpack = std::move(pack);
                }
                AttachJavaPack();
            } else {
                jpackError = why;
                Log("javapack", "not available on {}: {}", conduit::api_name(gpu.Api()), why);
            }
        }
        Log("render", "now on {} ({})", rendererName, adapterName);
        return true;
    }
}
