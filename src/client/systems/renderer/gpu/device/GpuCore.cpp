#include "client/systems/renderer/gpu/transfer/UploadRegions.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "render/UiPrimitives.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"
#include "client/systems/renderer/gpu/device/PipelineList.hpp"
#if defined(__APPLE__) && !defined(PERLIN_IOS)
#include "client/systems/renderer/gpu/device/MetalPresentation.hpp"
#endif
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/device/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/transfer/StagingCopyRuns.hpp"
#include <filesystem>

#include "util/FileIo.hpp"
#include "util/Log.hpp"
#include "util/Env.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <numeric>
#include <limits>
#include <thread>
#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_GLES)
#if !defined(CONDUIT_WEBGL_INDEX_BUFFER_ABI) || CONDUIT_WEBGL_INDEX_BUFFER_ABI < 2
#error                                                                                                       \
    "WebGL needs the corrected Conduit index-buffer backend. Set PERLIN_CONDUIT_DIR to the updated Conduit checkout."
#endif
#endif

namespace perlin::gpu {
    using namespace conduit;

    namespace {
        template <class Options> void ApplyPipelineWorkers(Options& options, uint32_t count) {
            // Newer Conduit versions accept an explicit worker budget; retain
            // compatibility with older separate checkouts.
            if constexpr (requires { options.pipeline_threads = count; })
                options.pipeline_threads = count;
        }
        void Mix(size_t& h, uint64_t v) {
            h ^= static_cast<size_t>(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        }

        const VertexLayoutInfo kLayouts[static_cast<size_t>(VertexLayout::Count)] = {

            {48,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {5, 0, format::rgba8_unorm, 24},
               {1, 0, format::rgba8_unorm, 28},
               {8, 0, format::r32_float, 32},
               {9, 0, format::rg32_float, 36},
               {10, 0, format::r32_float, 44}}},
             8},
            {12, {{{0, 0, format::rgb32_float, 0}}}, 1},
            {16, {{{0, 0, format::rgb32_float, 0}, {2, 0, format::rgba8_unorm, 12}}}, 2},
            {20, {{{0, 0, format::rgb32_float, 0}, {4, 0, format::rg32_float, 12}}}, 2},
            {24,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16}}},
             3},
            {24,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {8, 1, format::rgba32_float, 0},
               {9, 1, format::rgba32_float, 16},
               {10, 1, format::rgba32_float, 32},
               {11, 1, format::rgba32_float, 48},
               {12, 1, format::rgba32_float, 64},
               {13, 1, format::rgba32_float, 80},
               {14, 1, format::rgba32_float, 96},
               {15, 1, format::rgba32_float, 112}}},
             11,
             sizeof(UiInstance)},
            {kCompactVertexBytes,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg32_float, 16},
               {5, 0, format::rgba8_unorm, 24}}},
             4},
            {kHalfUvVertexBytes,
             {{{0, 0, format::rgb32_float, 0},
               {2, 0, format::rgba8_unorm, 12},
               {4, 0, format::rg16_float, 16},
               {5, 0, format::rgba8_unorm, 20}}},
             4},
            {12,
             {{{0, 0, format::rgb32_float, 0},
               {2, 1, format::rgba8_unorm, 48},
               {4, 1, format::rgba32_float, 52},
               {8, 1, format::rgb32_float, 0},
               {9, 1, format::rgb32_float, 12},
               {10, 1, format::rgb32_float, 24},
               {11, 1, format::rgb32_float, 36}}},
             7,
             sizeof(ParticleInstance)},
            {kHalfPositionVertexBytes,
             {{{0, 0, format::rgba16_float, 0},
               {2, 0, format::rgba8_unorm, 8},
               {4, 0, format::rg16_float, 12},
               {5, 0, format::rgba8_unorm, 16}}},
             4},
        };
    }
    using namespace upload;
    const VertexLayoutInfo& LayoutInfo(VertexLayout layout) {
        return kLayouts[static_cast<size_t>(layout)];
    }

    uint32_t FormatBytes(conduit::format format) {
        return get_format_info(format).bytes_per_block;
    }

    std::array<uint64_t, 4> PipelineKey::Pack() const {
        const auto u = [](auto v) {
            return static_cast<uint64_t>(static_cast<uint32_t>(v));
        };
        std::array<uint64_t, 4> out{};
        out[0] = u(program) | (u(layout) << 16) | (u(cull) << 24) | (u(front) << 28) | (u(depthTest) << 32) |
                 (u(depthWrite) << 33) | (u(blend) << 34) | (u(alphaToCoverage) << 35) | (u(depthOp) << 36) |
                 (u(mask) << 40) | (u(color) << 48);
        out[1] = u(srcColor) | (u(dstColor) << 8) | (u(srcAlpha) << 16) | (u(dstAlpha) << 24) |
                 (u(depth) << 32) | (static_cast<uint64_t>(static_cast<uint16_t>(biasConstant)) << 48);
        out[2] = static_cast<uint64_t>(static_cast<uint16_t>(biasSlope)) | (u(alphaOp) << 16) |
                 (u(colorCount) << 24) | (u(color1) << 32);
        out[3] = u(color2);
        return out;
    }

    size_t PipelineKeyHash::operator()(const PipelineKey& k) const {
        size_t h = 0;
        for (uint64_t v : k.Pack())
            Mix(h, v);
        return h;
    }

    size_t TextureSetHash::operator()(const TextureSet& s) const {
        size_t h = s.indexedAtlas ? 1 : 0;
        for (size_t i = 0; i < kTextureSlots; i++) {
            if (!s.texture[i] && s.sampler[i] == SamplerKind{})
                continue;
            Mix(h, i);
            Mix(h, s.texture[i].value);
            Mix(h, static_cast<uint64_t>(s.sampler[i]));
        }
        return h;
    }

    bool Arena::Create(conduit::device& device, uint32_t elements, uint32_t bytes, buffer_usage usage,
                       const char* name) {
        buffer_desc bd;
        bd.size = static_cast<uint64_t>(elements) * bytes;
        bd.usage = usage | buffer_usage::copy_dst | buffer_usage::copy_src;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        buffer = device.create_buffer(bd);
        if (!buffer)
            return false;
        this->usage = usage;
        this->name = name;
        elementBytes = bytes;
        state = has(usage, buffer_usage::index) ? state::index_buffer : state::vertex_buffer;
        ranges.Reset(elements);
        return true;
    }

    bool Arena::Rebuild(conduit::device& device) {
        buffer_desc bd;
        bd.size = Bytes();
        bd.usage = usage | buffer_usage::copy_dst | buffer_usage::copy_src;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        buffer = device.create_buffer(bd);
        return static_cast<bool>(buffer);
    }

    void Arena::Destroy(conduit::device& device) {
        if (buffer)
            device.destroy(buffer);
        buffer = {};
        ranges.Reset(0);
    }

    Gpu::~Gpu() {
        Shutdown();
    }

    bool Gpu::Init(const GpuSettings& s, std::span<const uint8_t> shaderPack, std::string* error) {
        const auto fail = [&](const std::string& why) {
            if (error)
                *error = why;
            return false;
        };
        settings = s;
#if defined(_WIN32) && !defined(PERLIN_UWP)
        firstNativePresent = true;
#endif
        settings.indexedAtlas = s.indexedAtlas && SafeModeLevel().load() == 0;
        indexedAtlasEnabled = false;
        ringStorage = !SeparateIndexBuffers();
#ifdef __EMSCRIPTEN__
        if (SeparateIndexBuffers())
            Log("gpu", "WebGL index-buffer contract v2: dedicated transient index ring");
#endif
        instance_options io;
        io.app_name = "Perlin";
        io.validation = s.validation;
        io.crash_diagnostics = CrashDiagnostics().load();
        io.hooks = s.hooks;
        const bool allowVendor = !s.offscreen && !s.validation && !gfxdebug::Attached() &&
                                 SafeModeLevel().load() == 0 && (s.api == api::d3d12 || s.api == api::vulkan);
        const char* multi = PERLIN_ENV("PERLIN_MULTI_GPU");
        const bool dual = multi && std::string_view(multi) == "1";
        if (allowVendor && s.reflex && !dual)
            latency.Prepare(s.api, io.hooks);
        instance = create_instance(s.api, io);
        if (!instance || instance->adapters().empty())
            return fail(std::string(api_name(s.api)) + " is not available on this machine");

        device_options dop;
        dop.adapter_index = s.adapterIndex;
        const auto* split = PERLIN_ENV("PERLIN_SPLIT_FRAME");
        dop.split_frame = dual && allowVendor && s.api == api::vulkan && s.parallelSceneRecording &&
                          (!split || std::string_view(split) == "1") &&
                          s.adapterIndex < instance->adapters().size() &&
                          instance->adapters()[s.adapterIndex].dedicated_vram >= (6ull << 30);
        dop.validation = s.validation;
        dop.state_validation = s.validation;
        dop.frames_in_flight = std::max(1u, s.framesInFlight);
        dop.hooks = io.hooks;
        // The adapter identity must come from this instance, not the earlier probe.
        std::vector<uint8_t> persisted;
        pipelineCacheKey = "perlin-pipeline-v2/" + std::to_string(submission::Digest(shaderPack));
        savedCacheDigest = 0;
        savedCacheSize = 0;
        if (!s.pipelineCachePath.empty() && s.adapterIndex < instance->adapters().size() &&
            !gfxdebug::Attached()) {
            persisted = conduit::load_pipeline_cache(s.pipelineCachePath,
                                                     instance->adapters()[s.adapterIndex], pipelineCacheKey);
            savedCacheSize = persisted.size();
            savedCacheDigest = submission::Digest(persisted);
        }
        dop.pipeline_cache_data = persisted.empty() ? s.pipelineCache : std::span<const uint8_t>(persisted);
#ifndef __EMSCRIPTEN__
        dop.cache_gles_program_binaries = !s.pipelineCachePath.empty() && !gfxdebug::Attached();
#endif
        // Runtime shader packs can use draw IDs, so do not enable global driver-side merging.
        dop.merge_adjacent_indirect_draws = false;
        dop.async_pipelines = s.asyncPipelines && !s.offscreen && !gfxdebug::Attached();
        dop.allow_async_compute = s.allowAsyncCompute;
#ifdef __ANDROID__
        dop.sample_gpu_time = true;
#endif
        ApplyPipelineWorkers(dop, s.pipelineThreads);
        settings.ringChunkBytes = std::clamp<uint64_t>(s.ringChunkBytes, 1ull << 20, 16ull << 20);
        if (allowVendor && s.adapterIndex < instance->adapters().size() &&
            instance->adapters()[s.adapterIndex].vendor_id == conduit::vendor_id::nvidia)
            latency.PrepareDiagnostics(s.api);
        if (allowVendor && s.api == api::d3d12 && s.adapterIndex < instance->adapters().size() &&
            instance->adapters()[s.adapterIndex].vendor_id == conduit::vendor_id::amd)
            FrameLatency::ConfigureRadeon(dop);
        device = instance->create_device(dop);
        if (!device)
            return fail("could not create a " + std::string(api_name(s.api)) + " device");
        settings.framesInFlight = dop.frames_in_flight;
        // Cache bytes are borrowed only during create_device.
        settings.pipelineCache = {};
        const auto& caps = device->caps();
        const bool queueSafe = !s.validation && !gfxdebug::Attached() && SafeModeLevel().load() == 0 &&
                               (s.api == api::none || caps.adapter.type != adapter_type::cpu);
        settings.asyncFreshUploads = (s.asyncFreshUploads || s.asyncLiveUploads) && queueSafe &&
                                     caps.features.dedicated_copy_queue && caps.features.gpu_queue_waits &&
                                     (s.api == api::vulkan || s.api == api::d3d12 || s.api == api::none);
        settings.parallelUploads =
            s.parallelUploads && settings.asyncFreshUploads && (s.api == api::vulkan || s.api == api::none);
        settings.parallelSceneRecording = s.parallelSceneRecording && queueSafe && s.recordingWorkers >= 2 &&
                                          caps.adapter.type == adapter_type::discrete &&
                                          caps.adapter.dedicated_vram >= (6ull << 30) &&
                                          (s.api == api::vulkan || s.api == api::d3d12);
        if (settings.asyncFreshUploads) {
            transferFence = device->create_fence();
            settings.asyncFreshUploads = static_cast<bool>(transferFence);
            transferSlots.resize(settings.framesInFlight);
            settings.parallelUploads &= settings.asyncFreshUploads;
        }

        settings.asyncLiveUploads = s.asyncLiveUploads && settings.asyncFreshUploads;
        if (settings.asyncLiveUploads) {
            transferReleaseFence = device->create_fence();
            settings.asyncLiveUploads = static_cast<bool>(transferReleaseFence);
        }
        // Vulkan uses concurrent sharing. DX12 uses explicit intra-list barriers
        // and queue fences for cross_queue buffers, without shared CPU state tracking.
        settings.asyncTerrainCompute = s.asyncTerrainCompute && s.allowAsyncCompute && queueSafe &&
                                       (s.api == api::vulkan || s.api == api::d3d12 || s.api == api::none) &&
                                       computeChain.init(*device);

        packBytes.assign(shaderPack.begin(), shaderPack.end());
        std::string packError;
        if (!library.load(packBytes, &packError))
            return fail("shader pack: " + packError);
        target = shader_library::target_for(s.api);
        if (s.api == conduit::api::none) {
            const auto& all = library.programs();
            const auto has = [&](shader_target t) {
                for (const auto& p : all)
                    for (shader_stage st :
                         {shader_stage::vertex, shader_stage::fragment, shader_stage::compute})
                        if (!library.code(p, st, t).empty())
                            return true;
                return false;
            };
            if (!has(target))
                for (int t = 0; t < static_cast<int>(shader_target::count); t++)
                    if (has(static_cast<shader_target>(t))) {
                        target = static_cast<shader_target>(t);
                        break;
                    }
        }

        const bool indexedSupported =
            IndexedAtlasSupported(Api(), Caps(), library.texture_slots().size(), settings.indexedAtlas);
        const auto& programs = library.programs();
        const bool allowGather = UseDepthGather();
        vertexShaders.assign(programs.size(), {});
        fragmentShaders.assign(programs.size(), {});
        for (size_t i = 0; i < programs.size(); i++) {
            if (programs[i].name == "atlas_secondary")
                continue;
            if (programs[i].name.ends_with(kAtlasVariantSuffix) && !indexedSupported)
                continue;
            // GLES also consumes SPIR-V, including on devices without gather.
            if (!allowGather && programs[i].name.ends_with("_depth_gather"))
                continue;
            uniformRangeBytes =
                std::max(uniformRangeBytes, static_cast<uint32_t>(AlignUp(programs[i].uniform_bytes, 256)));
            for (shader_stage stage : {shader_stage::vertex, shader_stage::fragment}) {
                const auto code = library.code(programs[i], stage, target);
                if (code.empty())
                    continue;
                shader_desc sd;
                sd.stage = stage;
                sd.format = shader_library::format_for(target);
                sd.code = code;
                sd.entry = shader_library::entry_for(stage, target);
                sd.name = programs[i].name.c_str();
                (stage == shader_stage::vertex ? vertexShaders : fragmentShaders)[i] =
                    device->create_shader(sd);
            }
        }
        if (library.texture_slots().size() > kTextureSlots ||
            std::ranges::any_of(library.texture_slots(), [](const auto& slot) {
                return slot.slot >= kTextureSlots;
            }))
            return fail("shader pack has more texture slots than the renderer binds");
        if (!BuildLayouts())
            return fail("could not create the bind layouts");
        BuildSamplers();

        {
            const uint32_t pixel[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
            texture_desc td;
            td.format = format::rgba8_unorm;
            td.width = td.height = 1;
            td.usage = texture_usage::sampled | texture_usage::copy_dst;
            td.name = "white";
            white2d = CreateSampled(td);
            WriteTexture(white2d, 0, 0, 0, 1, 1, pixel);
            td.dim = texture_dim::tex2d_array;
            td.depth_or_layers = 2;
            td.name = "whiteArray";
            whiteArray = CreateSampled(td);
            WriteTexture(whiteArray, 0, 0, 0, 1, 1, pixel);
            WriteTexture(whiteArray, 1, 0, 0, 1, 1, pixel);
            if (indexedPipelineLayout && std::ranges::any_of(indexedVariants, [](int id) {
                    return id >= 0;
                })) {
                indexedAtlasTable = std::make_unique<IndexedAtlasTable>();
                if (!indexedAtlasTable->Init(whiteArray)) {
                    indexedAtlasTable.reset();
                    indexedVariants.clear();
                }
            }
            SetIndexedAtlasEnabled(settings.indexedAtlas);
            Log("gpu", "terrain atlas: {}",
                indexedAtlasEnabled ? "indexed descriptors (automatic)" : "compatibility bindings");
        }

        rings.assign(settings.framesInFlight, {});
        ringGroups.assign(settings.framesInFlight, {});
        ringCursor.assign(settings.framesInFlight, 0);
        indexRingCursor.assign(settings.framesInFlight, 0);

        surfaceResize = {};
        targetWidth = std::max(1u, s.width);
        targetHeight = std::max(1u, s.height);
        if (s.offscreen) {
            targetFormat = format::rgba8_unorm;
            texture_desc td;
            td.format = targetFormat;
            td.width = targetWidth;
            td.height = targetHeight;
            td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
            td.name = "offscreen target";
            offscreen = device->create_texture(td);
        } else {
            swapchain_desc sc;
            sc.window = s.window;
            sc.width = targetWidth;
            sc.height = targetHeight;
            sc.image_count = SwapchainImages(s.api, s.present, settings.framesInFlight);
            sc.present = s.present;
            sc.hdr = s.hdr;
            sc.allow_sampling = true;
#if defined(__APPLE__) && !defined(PERLIN_IOS)
            MetalPresentation::Configure(sc);
#endif
            swapchainLifetime = settings.windowLifetime;
            swapchain = device->create_swapchain(sc);
            if (!swapchain)
                return fail("could not create the swapchain");
#if defined(__ANDROID__)
            if (settings.api == api::gles)
                swapCompletion = device->create_fence();
#endif
            RefreshSurfaceExtent();
            LogSwapchain(sc.width, sc.height);
        }
        if (allowVendor)
            latency.Attach(*device);
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
        // The driver keeps the thread that draws for 0.2 to 0.5 ms in a submission and a present.
        if (queueSafe && !latency.Measures() && std::thread::hardware_concurrency() >= 4 &&
            (s.api == api::d3d12 || s.api == api::vulkan) && !PERLIN_ENV("PERLIN_NO_SUBMIT_THREAD") &&
            device->set_submit_thread(true))
            Log("gpu", "submissions and presents run on a thread of their own");
#endif
        if (caps.features.split_frame)
            Log("gpu", "Linked Vulkan split frame enabled for offscreen world rendering");
        if (dual && !caps.features.split_frame && queueSafe && !s.offscreen &&
            (s.api == api::d3d12 || s.api == api::vulkan)) {
            auto probe = std::make_unique<SecondaryProbe>();
            if (probe->Init(*instance, caps.adapter, library)) {
                Log("gpu", "Terrain workload estimates on second adapter {}", probe->Adapter().name);
                if (probe->Atlas())
                    Log("gpu", "Secondary atlas graphics pipeline enabled");
                secondary = std::move(probe);
            } else {
                Log("gpu", "No usable secondary compute adapter, retaining single GPU");
            }
        }
        const char* mode = PERLIN_ENV("PERLIN_GPU_GREEDY");
        const bool useGreedy =
            mode ? std::string_view(mode) == "1"
                 : caps.adapter.type == adapter_type::discrete && caps.adapter.dedicated_vram >= (8ull << 30);
        if (allowVendor && queueSafe && useGreedy && caps.features.compute_dispatch &&
            caps.features.gpu_queue_waits) {
            auto planner = std::make_unique<GreedyCompute>();
            if (secondary && planner->Init(secondary->Device(), library, true)) {
                greedy = std::move(planner);
                Log("gpu", "Greedy terrain compute on second adapter {}", secondary->Adapter().name);
            } else {
                if (secondary)
                    planner = std::make_unique<GreedyCompute>();
                if (planner->Init(*device, library)) {
                    greedy = std::move(planner);
                    Log("gpu", "Asynchronous terrain rectangle planning enabled");
                }
            }
        }
        surfaceResize.Complete({std::max(1u, s.width), std::max(1u, s.height)}, true);
        ReadPipelineList();
        return true;
    }

    void Gpu::ReadPipelineList() {
        pipelinesToWarm.clear();
        savedPipelineList.clear();
        if (settings.asyncPipelines || settings.pipelineCachePath.empty() || gfxdebug::Attached())
            return;
        savedPipelineList = file::Read(settings.pipelineCachePath + ".list");
        for (const ListedPipeline& entry : pipeline_list::Read(savedPipelineList))
            if (const int program = Program(entry.program); program >= 0) {
                PipelineKey key = entry.key;
                key.program = static_cast<uint16_t>(program);
                pipelinesToWarm.push_back(key);
            }
        // Taken from the back.
        std::ranges::reverse(pipelinesToWarm);
    }

    void Gpu::SavePipelineList() {
        if (settings.asyncPipelines || settings.pipelineCachePath.empty() || gfxdebug::Attached())
            return;
        std::vector<ListedPipeline> list;
        const auto add = [&](const PipelineKey& key) {
            if (key.program < library.programs().size())
                list.push_back({library.programs()[key.program].name, key});
        };
        for (const auto& [key, handle] : pipelines)
            if (handle)
                add(key);
        for (const PipelineKey& key : pipelinesToWarm)
            if (!pipelines.contains(key))
                add(key);
        std::ranges::sort(list, {}, [](const ListedPipeline& entry) {
            return std::pair(entry.program, entry.key.Pack());
        });
        std::string text = pipeline_list::Write(list);
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(settings.pipelineCachePath).parent_path(),
                                            ec);
        if (text != savedPipelineList && file::Write(settings.pipelineCachePath + ".list", text))
            savedPipelineList = std::move(text);
    }

    void Gpu::WarmPipelines(double budgetMs) {
        if (pipelinesToWarm.empty())
            return;
        const auto start = std::chrono::steady_clock::now();
        do {
            const PipelineKey key = pipelinesToWarm.back();
            pipelinesToWarm.pop_back();
            Pipeline(key);
        } while (!pipelinesToWarm.empty() &&
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() <
                     budgetMs);
        if (pipelinesToWarm.empty())
            Log("gpu", "{} pipelines of the last session are ready", pipelines.size());
    }

    void Gpu::SavePipelineCache() {
        if (device)
            SavePipelineList();
        if (!device || settings.pipelineCachePath.empty() || !device->caps().features.pipeline_cache_blob ||
            gfxdebug::Attached())
            return;
        const auto blob = device->serialize_pipeline_cache();
        if (blob.empty())
            return;
        const uint64_t digest = submission::Digest(blob);
        if (savedCacheSize == blob.size() && savedCacheDigest == digest)
            return;
        std::error_code ec;
        const auto parent = std::filesystem::path(settings.pipelineCachePath).parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, ec);
        if (conduit::save_pipeline_cache_blob(settings.pipelineCachePath, device->caps().adapter,
                                              pipelineCacheKey, blob)) {
            savedCacheSize = blob.size();
            savedCacheDigest = digest;
        }
    }

    void Gpu::Shutdown() {
        greedy.reset();
        secondary.reset();
        if (!device) {
            latency.Shutdown();
            instance.reset();
            latency.Release();
            return;
        }
        // A pending, unsubmitted list cannot outlive the device. Frame-start
        // normally consumes it before any frame graphics work is recorded.
        deferredTerrainCompute = nullptr;
        device->wait_idle();
        latency.Shutdown();
#if defined(__ANDROID__)
        if (swapCompletion)
            device->destroy(swapCompletion);
        swapCompletion = {};
        queuedFrames = 0;
#endif
        computeChain.shutdown();
        uploadRecorder.reset();
        for (auto& slot : transferSlots)
            if (slot.buffer)
                device->destroy(slot.buffer);
        transferSlots.clear();
        if (transferFence)
            device->destroy(transferFence);
        if (transferReleaseFence)
            device->destroy(transferReleaseFence);
        transferFence = {};
        transferReleaseFence = {};
        transferValue = transferReleaseValue = 0;
        freshBuffers.clear();
        DestroyScatterPipeline();
        if (expand.pipeline)
            device->destroy(expand.pipeline);
        if (expand.layout)
            device->destroy(expand.layout);
        if (expand.bindLayout)
            device->destroy(expand.bindLayout);
        if (expand.shader)
            device->destroy(expand.shader);
        expand = {};
        ClearPipelines();
        for (auto& [set, cached] : textureGroups)
            device->destroy(cached.group);
        textureGroups.clear();
        forgottenTextures.clear();
        recentTextureGroups.Clear();
        for (const bind_group_handle& g : retiredGroups)
            device->destroy(g);
        retiredGroups.clear();
        ReleaseRings();
        for (sampler_handle& s : samplers)
            if (s)
                device->destroy(s);
        samplers = {};
        for (auto* list : {&vertexShaders, &fragmentShaders}) {
            for (shader_handle h : *list)
                if (h)
                    device->destroy(h);
            list->clear();
        }
        for (texture_handle* t : {&white2d, &whiteArray, &offscreen})
            if (*t) {
                device->destroy(*t);
                *t = {};
            }
        if (indexedPipelineLayout)
            device->destroy(indexedPipelineLayout);
        if (indexedTextureLayout)
            device->destroy(indexedTextureLayout);
        indexedPipelineLayout = {};
        indexedTextureLayout = {};
        indexedVariants.clear();
        indexedAtlasTable.reset();
        indexedAtlasEnabled = false;
        if (pipelineLayout)
            device->destroy(pipelineLayout);
        if (uniformLayout)
            device->destroy(uniformLayout);
        if (textureLayout)
            device->destroy(textureLayout);
        pipelineLayout = {};
        uniformLayout = textureLayout = {};
        swapchain.reset();
        swapchainLifetime.reset();
        settings.windowLifetime.reset();
        webGpuSurfaceImage = {};
        device->wait_idle();
        device.reset();
        instance.reset();
        latency.Release();
        textureStates.Clear();
        bufferStates.clear();
        decltype(pendingBytes)().swap(pendingBytes);
        pendingPeak = 0;
        pendingLowFrames = 0;
        bufferWrites.clear();
        imageWrites.clear();
        scatterWrites.clear();
        scatterTexels.clear();
        scatterStaged.clear();
        frameOpen = false;
        liveUploadWindow = false;
    }

    bool Gpu::BuildLayouts() {
        std::vector<bind_layout_entry> uniformEntries{
            {0, binding_type::uniform_buffer_dynamic, shader_stage::all, 1, texture_dim::tex2d}};
        std::vector<bind_layout_entry> textureEntries;
        for (const texture_slot& s : library.texture_slots()) {
            textureEntries.push_back(
                {s.slot * 2, binding_type::sampled_texture, shader_stage::fragment | shader_stage::vertex, 1,
                 s.array ? texture_dim::tex2d_array : texture_dim::tex2d, !s.unfilterable});
            textureEntries.push_back({s.slot * 2 + 1, binding_type::sampler,
                                      shader_stage::fragment | shader_stage::vertex, 1, texture_dim::tex2d,
                                      !s.unfilterable});
        }
        bind_layout_desc uld;
        uld.entries = uniformEntries;
        uld.name = "uniforms";
        bind_layout_desc tld;
        tld.entries = textureEntries;
        tld.name = "textures";
        uniformLayout = device->create_bind_layout(uld);
        textureLayout = device->create_bind_layout(tld);
        pipeline_layout_desc pld;
        pld.sets[0] = uniformLayout;
        pld.sets[1] = textureLayout;
        pld.name = "standard";
        pipelineLayout = device->create_pipeline_layout(pld);
        if (!uniformLayout || !textureLayout || !pipelineLayout)
            return false;
        if (!IndexedAtlasSupported(Api(), Caps(), library.texture_slots().size(), settings.indexedAtlas))
            return true;
        if (!std::ranges::any_of(library.programs(), [&](const auto& program) {
                const size_t i = &program - library.programs().data();
                return program.name.ends_with(kAtlasVariantSuffix) && vertexShaders[i] && fragmentShaders[i];
            }))
            return true;
        // A separate layout avoids adding descriptors or changing compatibility
        // for non-terrain programs and legacy/custom shader packs.
        for (size_t i = 0; i < kAtlasSlots.size(); ++i) {
            const auto* slot = library.find_texture(kAtlasNames[i]);
            if (!slot || slot->slot != kAtlasSlots[i] || !slot->array || slot->unfilterable)
                return true;
        }
        auto indexedEntries = textureEntries;
        std::erase_if(indexedEntries, [](const auto& e) {
            return IsAtlasSlot(e.binding / 2) && e.binding != 1;
        });
        indexedEntries.push_back({kAtlasTableBinding, binding_type::sampled_texture,
                                  shader_stage::fragment | shader_stage::vertex, kAtlasTableCount,
                                  texture_dim::tex2d_array});
        indexedTextureLayout = device->create_bind_layout({indexedEntries, "indexed terrain textures"});
        if (!indexedTextureLayout)
            return true;
        pld.sets[1] = indexedTextureLayout;
        pld.name = "indexed terrain";
        indexedPipelineLayout = device->create_pipeline_layout(pld);
        if (!indexedPipelineLayout)
            return true;
        indexedVariants.assign(library.programs().size(), -1);
        for (size_t i = 0; i < library.programs().size(); ++i) {
            const auto& name = library.programs()[i].name;
            if (name.ends_with(kAtlasVariantSuffix))
                continue;
            const int variant = Program(name + std::string(kAtlasVariantSuffix));
            if (variant >= 0 && vertexShaders[variant] && fragmentShaders[variant])
                indexedVariants[i] = variant;
        }
        return true;
    }

    bool Gpu::UseDepthGather() const {
        return (Api() == api::vulkan || Api() == api::d3d12 || Api() == api::d3d11) &&
               SafeModeLevel().load() == 0 &&
               has(Caps().format_support(format::d32_float), format_use::sampled);
    }

    void Gpu::BuildSamplers() {
        const auto make = [&](filter f, address_mode a, bool mips) {
            sampler_desc sd;
            sd.min = sd.mag = f;
            sd.mip = mips ? filter::linear : filter::nearest;
            sd.u = sd.v = sd.w = a;
            sd.max_lod = mips ? 1000.0f : 0.0f;
            return device->create_sampler(sd);
        };
        samplers[static_cast<size_t>(SamplerKind::PointClamp)] =
            make(filter::nearest, address_mode::clamp, false);
        samplers[static_cast<size_t>(SamplerKind::PointRepeat)] =
            make(filter::nearest, address_mode::repeat, false);
        samplers[static_cast<size_t>(SamplerKind::LinearClamp)] =
            make(filter::linear, address_mode::clamp, false);
        samplers[static_cast<size_t>(SamplerKind::LinearRepeat)] =
            make(filter::linear, address_mode::repeat, false);
        samplers[static_cast<size_t>(SamplerKind::LinearMipRepeat)] =
            make(filter::linear, address_mode::repeat, true);
        samplers[static_cast<size_t>(SamplerKind::LinearMipClamp)] =
            make(filter::linear, address_mode::clamp, true);
        {
            sampler_desc sd;
            sd.min = sd.mag = filter::nearest;
            sd.mip = filter::linear;
            sd.u = sd.v = sd.w = address_mode::clamp;
            samplers[static_cast<size_t>(SamplerKind::PointMipClamp)] = device->create_sampler(sd);
            sd.u = sd.v = address_mode::repeat;
            samplers[static_cast<size_t>(SamplerKind::PointMipRepeat)] = device->create_sampler(sd);
        }
    }

    int Gpu::Program(std::string_view name) const {
        const auto* program = library.find(name);
        return program ? static_cast<int>(program - library.programs().data()) : -1;
    }

    std::vector<PipelineKey> Gpu::PipelineKeys() const {
        std::vector<PipelineKey> keys;
        keys.reserve(pipelines.size());
        for (const auto& [key, handle] : pipelines)
            if (handle.value != 0)
                keys.push_back(key);
        return keys;
    }

    bool Gpu::PipelinesPending() const {
        for (const auto& [key, handle] : pipelines)
            if (handle.value != 0 && device->get_pipeline_status(handle) == pipeline_status::pending)
                return true;
        return false;
    }

    bool Gpu::PipelineReady(const PipelineKey& key) {
        return device->get_pipeline_status(Pipeline(key)) == pipeline_status::ready;
    }

    pipeline_handle Gpu::Pipeline(const PipelineKey& key) {
        const auto packed = key.Pack();
        if (const auto recent = recentPipelines.Find(packed))
            return recent;
        if (const auto it = pipelines.find(key); it != pipelines.end()) {
            recentPipelines.Remember(packed, it->second);
            return it->second;
        }
        pipeline_handle handle;
        const size_t program = key.program;
        if (program < vertexShaders.size() && vertexShaders[program] && fragmentShaders[program]) {
            graphics_pipeline_desc gd;
            gd.vertex = vertexShaders[program];
            gd.fragment = fragmentShaders[program];
            gd.layout = library.programs()[program].name.ends_with(kAtlasVariantSuffix)
                            ? indexedPipelineLayout
                            : pipelineLayout;
            if (!gd.layout)
                return {};
            const VertexLayoutInfo& layout = LayoutInfo(key.layout);
            gd.streams[0] = {layout.stride, vertex_step::vertex};
            gd.stream_count = 1;
            if (layout.instanceStride) {
                gd.streams[1] = {layout.instanceStride, vertex_step::instance};
                gd.stream_count = 2;
            }
            for (uint32_t i = 0; i < layout.attributeCount; i++)
                gd.attributes[i] = layout.attributes[i];
            gd.attribute_count = layout.attributeCount;
            gd.raster.cull = key.cull;
            gd.raster.front_face = key.front;
            gd.raster.depth_bias_constant = key.biasConstant / 100.0f;
            gd.raster.depth_bias_slope = key.biasSlope / 100.0f;
            gd.depth_stencil.depth_test = key.depthTest;
            gd.depth_stencil.depth_write = key.depthWrite;
            gd.depth_stencil.depth_compare = key.depthOp;
            gd.blend.alpha_to_coverage = key.alphaToCoverage;
            blend_target& bt = gd.blend.targets[0];
            bt.enable = key.blend;
            bt.src_color = key.srcColor;
            bt.dst_color = key.dstColor;
            bt.src_alpha = key.srcAlpha;
            bt.dst_alpha = key.dstAlpha;
            bt.alpha_op = key.alphaOp;
            bt.write_mask = key.mask;
            if (key.color != format::unknown) {
                gd.color_formats[0] = key.color;
                gd.color_count = 1;
            }

            if (key.colorCount > 1 && key.color1 != format::unknown) {
                gd.color_formats[1] = key.color1;
                gd.color_count = 2;
            }
            if (key.colorCount > 2 && key.color2 != format::unknown) {
                gd.color_formats[2] = key.color2;
                gd.color_count = 3;
            }
            if (library.programs()[program].name == "java_gbuffers_water")
                gd.blend.targets[1] = bt;
            gd.depth_format = key.depth;
            gd.name = library.programs()[program].name.c_str();

            if (std::getenv("PERLIN_JAVA_DBG") && !std::strncmp(gd.name, "java_", 5))
                std::fprintf(stderr, "[gpu] pipeline %s colors=%u\n", gd.name, gd.color_count);
            {
                const frame::NoteScope note("shader compile");
                handle = device->create_graphics_pipeline(gd);
            }
            driverWork.AddPipeline(library.programs()[program].name);
            if (handle)
                pipelineNames[handle.value] = gd.name;
        }
        pipelines.emplace(key, handle);
        recentPipelines.Remember(packed, handle);
        return handle;
    }

    void Gpu::ClearPipelines() {
        if (!device)
            return;
        for (auto& [key, handle] : pipelines)
            if (handle)
                device->destroy(handle);
        pipelines.clear();
        pipelineNames.clear();
        recentPipelines.Clear();
    }

}
