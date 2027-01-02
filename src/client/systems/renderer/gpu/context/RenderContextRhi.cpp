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

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
// clang-format off
EM_JS(int, perlin_web_renderer_override, (), {
    return Module['perlinRendererOverride'] === 'webgpu' ? 1 :
           Module['perlinRendererOverride'] === 'gles' ? 2 : 0;
});

#endif
namespace perlin {
    namespace {
        void SelectDesktopProbes(conduit::probe_options& opts, conduit::api requested) {
#if defined(_WIN32) && !defined(PERLIN_UWP)
            // Probe native WGL without implicitly loading ANGLE's EGL libraries.
            if (opts.apis.empty() && requested != conduit::api::gles) {
                opts.apis = conduit::compiled_apis();
                std::erase(opts.apis, conduit::api::gles);
            }
#else
            (void)opts;
            (void)requested;
#endif
        }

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
            {"weather_sheets", nullptr, gpu::VertexLayout::ParticleInstanced},
            {"framegen_motion", nullptr, gpu::VertexLayout::Position},
            {"terrain_depth", "vv_terrain_depth", gpu::VertexLayout::Terrain},
            {"terrain_visibility", nullptr, gpu::VertexLayout::Terrain},
            {"terrain_visibility_cutout", nullptr, gpu::VertexLayout::Terrain},
            {"terrain_surface", nullptr, gpu::VertexLayout::Terrain},
            {"terrain_surface_cutout", nullptr, gpu::VertexLayout::Terrain},
            {"terrain_surface_shade", nullptr, gpu::VertexLayout::Position},
            {"terrain_surface_bake", nullptr, gpu::VertexLayout::Position},
            {"terrain_surface_copy", nullptr, gpu::VertexLayout::Position},
            {"ui_effect", nullptr, gpu::VertexLayout::UiInstanced},
            {"mod_grade", nullptr, gpu::VertexLayout::Position},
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

        int RecentResets() {
            const char* reset = PERLIN_ENV("PERLIN_GPU_RESET");
            return reset && *reset && std::strcmp(reset, "0") != 0 ? 0 : gpu::CountedResets(paths::DataDir());
        }

        void WriteFailures(const std::vector<conduit::known_failure>& failures) {
            std::ofstream out(FailureFile(), std::ios::trunc);
            out << conduit::serialize_failures(failures);
        }

        // A laptop that plays on the wrong one of its two cards is slow for no visible reason.
        void LogUnusedCards(const conduit::probe& probe, const conduit::render_profile& profile) {
            std::map<std::string, std::string> cards;
            for (const conduit::candidate& c : probe.candidates) {
                if (c.adapter.type == conduit::adapter_type::cpu || c.adapter.name == profile.adapter_name)
                    continue;
                std::string& apis = cards[c.adapter.name];
                apis.append(apis.empty() ? "" : "; ").append(conduit::api_name(c.adapter.api));
                const auto ranked = std::ranges::find_if(profile.fallbacks, [&](const conduit::candidate& f) {
                    return f.adapter.api == c.adapter.api && f.adapter.index == c.adapter.index;
                });
                if (ranked == profile.fallbacks.end())
                    apis.append(": ").append(c.adapter.unusable_reason.empty() ? "not usable"
                                                                               : c.adapter.unusable_reason);
                else
                    for (const std::string& note : ranked->notes)
                        apis.append(": ").append(note);
            }
            for (const auto& [name, apis] : cards)
                Log("gpu", "not used: {} ({})", name, apis);
            if (cards.empty())
                Log("gpu", "no other graphics card found");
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

    RenderContext::DriverWork RenderContext_rhi::TotalDriverWork() const {
        if (!initialized)
            return {};
        const auto work = [](const auto& s) {
            DriverWork out{.draws = s.draws,
                           .submits = s.submits,
                           .pipelineBinds = s.pipeline_binds,
                           .groupBinds = s.bind_group_binds,
                           .bufferBytes = s.buffer_bytes,
                           .textureBytes = s.texture_bytes};
            // Xbox builds against the newest conduit, which may not have the frame timings.
            if constexpr (requires { s.driver_thread_ns; }) {
                out.threadNs = s.driver_thread_ns;
                out.presentNs = s.present_ns;
                out.gpuNs = s.gpu_time_ns;
                out.gpuFrames = s.gpu_time_frames;
            }
            return out;
        };
        return work(const_cast<gpu::Gpu&>(gpu).Dev().stats());
    }

    bool RenderContext_rhi::Initialize(RenderSurface& p, const Options& options) {
        surface = &p;
#if defined(_WIN32) && !defined(PERLIN_UWP)
        startupFrameRecovery = {};
#endif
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
        rendererName = gpu::RendererLabel(gpu.Api(), gpu.Caps());
        caveCulling = caveCullingEnabled = !PERLIN_ENV("PERLIN_NO_CAVECULL");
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
        PrepareUiCull();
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
        // The API choice is a workload decision, not an OS-specific hard override.
        // In particular Android can have faster Vulkan or GLES drivers.
#ifdef PERLIN_UWP
        user.api = conduit::api::d3d12;
#endif
        if constexpr (platform::kAndroidArm32) {
            // Also handles a saved Vulkan preference from a previous ARM64 install.
            user.api = conduit::api::gles;
        }
        if constexpr (platform::kOs == platform::Os::Android) {
            // Android defaults to OpenGL ES. Vulkan is only used when chosen explicitly in
            // the renderer setting, or as the fallback if GLES cannot start.
            if (user.api == conduit::api::none)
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
        const int resets = RecentResets();
        gpu::SafeModeLevel().store(resets);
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
        SelectDesktopProbes(probeOptions, user.api);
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
        const auto selection = gpu::RecoveryFailures(failures, paths::DataDir(), debugger ? 0 : resets);
        const conduit::render_profile profile = conduit::choose_profile(probe, user, selection, system);
        if (diagnostics::Profile().enabled)
            Log("gpu", "renderer profile:\n{}", profile.explain());
        for (const std::string& reason : profile.reasons)
            Log("gpu", "{}", reason);
        LogUnusedCards(probe, profile);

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
            order.emplace_back(conduit::api::gles, 0);
            if constexpr (!platform::kAndroidArm32)
                order.emplace_back(conduit::api::vulkan, 0);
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
                                      : conduit::choose_profile(candidateProbe, user, selection, system);
            gpu::GpuSettings s;
            s.api = api;
            s.adapterIndex = adapter;
            s.validation = PERLIN_ENV("PERLIN_GPU_VALIDATION") != nullptr;
            const char* reflex = PERLIN_ENV("PERLIN_REFLEX");
            s.reflex = reflex && std::string_view(reflex) == "1" && !candidateProbe.candidates.empty() &&
                       candidateProbe.candidates.front().adapter.vendor_id == conduit::vendor_id::nvidia;

            s.offscreen = surface->IsHeadless() || PERLIN_ENV("PERLIN_OFFSCREEN") != nullptr;
            s.window = {native.window, native.display, native.wayland};
            s.windowLifetime = native.lifetime;
            s.width = static_cast<uint32_t>(std::max(1, width));
            s.height = static_cast<uint32_t>(std::max(1, height));
            const bool recovering = gpu::ConservativeD3D12(api, resets);
            const auto presentation = gpu::InitialWindowPresentation(vsync, selected, recovering);
            s.present = presentation.mode;
#ifdef __EMSCRIPTEN__
            s.present = conduit::present_mode::fifo;
#endif
            s.framesInFlight = presentation.framesInFlight;
            // A short mailbox queue keeps uncapped Metal rendering fed without
            // changing the queue depth for FIFO or conservative recovery modes.
            if (api == conduit::api::metal && !vsync && !s.offscreen && !debugger &&
                !s.validation && gpu::SafeModeLevel().load() == 0)
                s.framesInFlight = std::max(s.framesInFlight, 4u);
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
            // Reserve two helpers for substantial scenes on high-tier desktop adapters.
            const uint32_t fast = system.performance_cores ? system.performance_cores : system.logical_cores;
            s.recordingWorkers = fast >= 8 ? 3u : fast >= 4 && system.logical_cores >= 6 ? 2u : 1u;
            s.parallelSceneRecording = advancedQueues && selected.tier >= conduit::tier::high &&
                                       system.logical_cores >= 6 && !system.mobile() && !system.browser() &&
                                       !PERLIN_ENV("PERLIN_NO_PARALLEL_SCENE");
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
        rendererName = gpu::RendererLabel(gpu.Api(), gpu.Caps());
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
        if (!gpu.Dev().lost()) {
            SavePipelineCache();
            FinishReadbacks();
        }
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

    // Its pipeline compiles synchronously: do not wait for the first crowd.
    void RenderContext_rhi::PrepareUiCull() {
        if (!offscreen && !CpuEntityFallback() && features.On(gpu::GpuFeatures::EntityCull) &&
            features.On(gpu::GpuFeatures::GpuUi) && UseMultiDraw() &&
            gpu.Caps().features.draw_indirect_first_instance && gpu.RingStorage())
            EnsureUiCull();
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
        uiBindings.fill({});
        emptyUniform = {};
        softwareRayTracing = packActive && softwareRayRequested && !javaActive;
        if (softwareRayTracing) {
            for (const char* program : {"pt_terrain_solid", "pt_terrain_cutout", "pt_terrain_translucent",
                                        "pt_sky", "pt_shadow", "pt_shadow_cutout", "pt_shadow_glass"}) {
                if (!gpu.GraphicsProgramAvailable(gpu.Program(program))) {
                    Log("shaders", "independent path tracer unavailable: {}. Using vanilla, not Vibrant Visuals", program);
                    softwareRayTracing = false;
                    packActive = false;
                    break;
                }
            }
        }
        // Packed corners need a GPU that hands all three of them to the pixel shader.
        packedTerrain = gpu::ReadsTriangleCorners(gpu.Caps().features) && !packActive && !javaActive &&
                        !PERLIN_ENV("PERLIN_NO_PACKED_TERRAIN") &&
                        std::ranges::all_of(
                            std::array{"terrain_solid_packed", "terrain_cutout_packed",
                                       "terrain_translucent_packed"},
                            [&](const char* name) {
                                return gpu.GraphicsProgramAvailable(gpu.Program(name));
                            });
        const auto terrainProgram = [&](const char* layer, const char* variant) {
            return std::string(layer) + (packedTerrain ? "_packed" : "") + variant;
        };
        for (size_t i = 0; i < programIds.size(); i++) {
            const ProgramName& n = kPrograms[i];

            const char* name = javaActive && n.java ? n.java : (packActive && n.pack ? n.pack : n.builtin);
            if (softwareRayTracing && !javaActive && packActive) {
                if (i == static_cast<size_t>(Program::TerrainSolid))
                    name = "pt_terrain_solid";
                else if (i == static_cast<size_t>(Program::TerrainCutout))
                    name = "pt_terrain_cutout";
                else if (i == static_cast<size_t>(Program::TerrainTranslucent))
                    name = "pt_terrain_translucent";
                else if (i == static_cast<size_t>(Program::Sky))
                    name = "pt_sky";
                else if (i == static_cast<size_t>(Program::Shadow)) name = "pt_shadow";
                else if (i == static_cast<size_t>(Program::ShadowCutout)) name = "pt_shadow_cutout";
                else if (i == static_cast<size_t>(Program::ShadowGlass)) name = "pt_shadow_glass";
                else name = n.builtin;
            }
            if (packedTerrain && i <= static_cast<size_t>(Program::TerrainTranslucent))
                programIds[i] = gpu.Program(terrainProgram(name, "").c_str());
            else
                programIds[i] = name ? gpu.Program(name) : -1;
            builtinPrograms[i] = name && name == n.builtin;
            programLayouts[i] = n.layout;
        }
        for (Program required : {Program::TerrainSolid, Program::Ui, Program::Sky}) {
            const int id = programIds[static_cast<size_t>(required)];
            if (id < 0) {
                Log("render", "the shader pack lacks a required program");
                return false;
            }
        }
        const auto gatherProgram = [&](Program base, const char* name) {
            if (!builtinPrograms[static_cast<size_t>(base)])
                return -1;
            const int id = gpu.Program(name);
            return gpu.GraphicsProgramAvailable(id) ? id : -1;
        };
        postGatherProgram = gatherProgram(Program::Post, "post_depth_gather");
        temporalGatherProgram = gatherProgram(Program::Temporal, "taa_depth_gather");
        const auto nativeMipProgram = [&](const char* gradients, const char* implicit) {
            // Unwrapped UVs and a flat layer let the sampler derive the
            // footprint directly. Packed grids still need explicit gradients.
            if (gpu.Api() == conduit::api::metal || gpu.Api() == conduit::api::d3d12) {
                const int program = gpu.Program(implicit);
                if (gpu.GraphicsProgramAvailable(program))
                    return program;
            }
            return gpu.Program(gradients);
        };
        terrainHardwareLodPrograms = {
            nativeMipProgram(terrainProgram("terrain_solid", "_hardware_lod").c_str(), "terrain_solid_implicit_lod"),
            nativeMipProgram(terrainProgram("terrain_cutout", "_hardware_lod").c_str(), "terrain_cutout_implicit_lod"),
            nativeMipProgram(terrainProgram("terrain_translucent", "_hardware_lod").c_str(), "terrain_translucent_implicit_lod"),
        };
        terrainCellLodPrograms = {gpu.Program(terrainProgram("terrain_solid", "_hardware_lod_cells").c_str()),
                                   gpu.Program(terrainProgram("terrain_cutout", "_hardware_lod_cells").c_str()),
                                   gpu.Program(terrainProgram("terrain_translucent", "_hardware_lod_cells").c_str())};
        // Intel's compiler loops over the pixels of a group when each may pick its own texture.
        const auto& adapter = gpu.Caps().adapter;
        const bool indexed = gpu.IndexedAtlasProgram(gpu.Program(terrainProgram("terrain_solid", "").c_str())) >= 0;
        const bool pages = PERLIN_ENV("PERLIN_ATLAS_PAGES") ||
                           (!PERLIN_ENV("PERLIN_ATLAS_INDEX") &&
                            (!indexed || (adapter.vendor_id == conduit::vendor_id::intel &&
                                          adapter.type == conduit::adapter_type::integrated)));
        terrainPagedLodPrograms.fill(-1);
        if (pages)
            terrainPagedLodPrograms = {gpu.Program(terrainProgram("terrain_solid", "_paged_lod").c_str()),
                                       gpu.Program(terrainProgram("terrain_cutout", "_paged_lod").c_str()),
                                       gpu.Program(terrainProgram("terrain_translucent", "_paged_lod").c_str())};
        if (packActive && !javaActive) {
            for (Program required : {Program::TerrainSolid, Program::TerrainCutout, Program::TerrainTranslucent, Program::Sky}) {
                if (!gpu.GraphicsProgramAvailable(programIds[static_cast<size_t>(required)])) {
                    Log("shaders", "built-in shader is missing a native terrain stage");
                    return false;
                }
            }
            Log("shaders", "active native pipeline: {}", softwareRayTracing ? "RTX software" : "Vibrant Visuals");
        }
        UpdateTerrainFormat();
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
        if (switchingApi || !requestedSwitch.empty())
            return false;
        requestedSwitch = id;
        return true;
    }

    bool RenderContext_rhi::RendererSwitchPending() const {
        std::lock_guard lock(switchMutex);
        return switchingApi || !requestedSwitch.empty();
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
        SelectDesktopProbes(probeOptions, conduit::api::none);
        const conduit::probe probe = conduit::probe_system(probeOptions);
        conduit::user_choice user;
#ifdef PERLIN_UWP
        user.api = conduit::api::d3d12;
#endif
        user.workload = conduit::workload::draw_heavy;
        user.output_width = static_cast<uint32_t>(std::max(1, width));
        user.output_height = static_cast<uint32_t>(std::max(1, height));
        return conduit::choose_profile(probe, user,
                                       debugger ? std::vector<conduit::known_failure>{} : gpu::RecoveryFailures(ReadFailures(), paths::DataDir(), RecentResets()),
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
        jpackRetryFrames = 0;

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
        uiBindings.fill({});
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
            InitDeviceTuner();
            meshes.Init(gpu);
            if (!CreateStaticResources()) {
                gpu.Shutdown();
                initialized = false;
                return false;
            }
            PrepareUiCull();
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
        rendererName = gpu::RendererLabel(gpu.Api(), gpu.Caps());

        cam = CameraHistory{};
        frameOpen = false;
        // Pipeline() creates on demand. Old keys include transient screens
        // and passes the new adapter may never draw.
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
                uiTextures[i].binaryAlpha = s.binaryAlpha;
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
            std::string why;
            if (pack->Load(JavaPackConfig(), why)) {
                pack->SetAtlas(atlasSource.data(), tileSize, atlasTiles);
                {
                    std::unique_lock jpackLock(jpackMutex);
                    jpack = std::move(pack);
                    AttachJavaPack();
                }
            } else {
                jpackError = why;
                Log("javapack", "not available on {}: {}", conduit::api_name(gpu.Api()), why);
            }
        }
        Log("render", "now on {} ({})", rendererName, adapterName);
        return true;
    }

}
