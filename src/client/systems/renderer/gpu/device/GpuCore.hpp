#pragma once
#include "client/systems/renderer/gpu/device/GreedyCompute.hpp"
#include "client/systems/renderer/gpu/device/FrameLatency.hpp"
#include "client/systems/renderer/gpu/device/SecondaryProbe.hpp"
#include "client/systems/renderer/gpu/device/RecentMaterialGroups.hpp"
#include <functional>
#include <algorithm>
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>
#include <conduit/submission.hpp>
#include <unordered_set>
#include "client/systems/renderer/RangeAllocator.hpp"
#include "client/systems/renderer/gpu/device/SurfaceResizeState.hpp"
#include "client/systems/renderer/gpu/device/GpuWork.hpp"
#include "client/systems/renderer/gpu/device/IndexedAtlas.hpp"
#include "client/systems/renderer/gpu/device/TextureStates.hpp"
#include "client/systems/renderer/gpu/transfer/TextureScatter.hpp"

#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace perlin::gpu {

    inline std::function<void()>& GpuLostHandler() {
        static std::function<void()> handler;
        return handler;
    }

    enum class VertexLayout : uint8_t {
        Terrain,
        Position,
        Color,
        Texture,
        Ui,
        UiInstanced,
        TerrainCompact,
        TerrainCompactHalfUv,
        ParticleInstanced,
        TerrainCompactHalfPosition,
        Count
    };
    constexpr uint32_t kCompactVertexBytes = 28;
    constexpr uint32_t kHalfUvVertexBytes = 24;
    constexpr uint32_t kHalfPositionVertexBytes = 20;

    struct VertexLayoutInfo {
        uint32_t stride;
        std::array<conduit::vertex_attribute_desc, 16> attributes;
        uint32_t attributeCount;
        uint32_t instanceStride = 0;
    };

    struct UiInstance {
        float modelRows[4][4];
        float params[4];
        float overlay[4];
        float glint[4];
        float material[4];
    };
    static_assert(sizeof(UiInstance) == 128, "Eight vec4 vertex attributes");
    const VertexLayoutInfo& LayoutInfo(VertexLayout layout);

    struct PipelineKey {
        uint16_t program = 0;
        VertexLayout layout = VertexLayout::Terrain;
        conduit::cull_mode cull = conduit::cull_mode::none;
        conduit::front_face front = conduit::front_face::clockwise;
        bool depthTest = false;
        bool depthWrite = false;
        conduit::compare_op depthOp = conduit::compare_op::less_equal;
        bool blend = false;
        conduit::blend_factor srcColor = conduit::blend_factor::one, dstColor = conduit::blend_factor::zero;
        conduit::blend_factor srcAlpha = conduit::blend_factor::one, dstAlpha = conduit::blend_factor::zero;
        conduit::color_mask mask = conduit::color_mask::all;

        conduit::blend_op alphaOp = conduit::blend_op::add;
        bool alphaToCoverage = false;
        conduit::format color = conduit::format::rgba8_unorm;
        conduit::format depth = conduit::format::d32_float;

        uint8_t colorCount = 1;
        conduit::format color1 = conduit::format::rgba8_unorm;
        conduit::format color2 = conduit::format::rgba8_unorm;

        int16_t biasConstant = 0;
        int16_t biasSlope = 0;

        std::array<uint64_t, 4> Pack() const {
            const auto u = [](auto v) {
                return static_cast<uint64_t>(static_cast<uint32_t>(v));
            };
            std::array<uint64_t, 4> out{};
            out[0] = u(program) | (u(layout) << 16) | (u(cull) << 24) | (u(front) << 28) |
                     (u(depthTest) << 32) | (u(depthWrite) << 33) | (u(blend) << 34) |
                     (u(alphaToCoverage) << 35) | (u(depthOp) << 36) | (u(mask) << 40) | (u(color) << 48);
            out[1] = u(srcColor) | (u(dstColor) << 8) | (u(srcAlpha) << 16) | (u(dstAlpha) << 24) |
                     (u(depth) << 32) | (static_cast<uint64_t>(static_cast<uint16_t>(biasConstant)) << 48);
            out[2] = static_cast<uint64_t>(static_cast<uint16_t>(biasSlope)) | (u(alphaOp) << 16) |
                     (u(colorCount) << 24) | (u(color1) << 32);
            out[3] = u(color2);
            return out;
        }
        bool operator==(const PipelineKey& o) const {
            return Pack() == o.Pack();
        }
    };

    struct PipelineKeyHash {
        size_t operator()(const PipelineKey& k) const;
    };

    enum class SamplerKind : uint8_t {
        PointClamp,
        PointRepeat,
        LinearClamp,
        LinearRepeat,
        LinearMipRepeat,
        PointMipClamp,
        LinearMipClamp,
        PointMipRepeat,
        Count
    };

    constexpr uint32_t kTextureSlots = 48;

    struct TextureSet {
        std::array<conduit::texture_handle, kTextureSlots> texture{};
        std::array<SamplerKind, kTextureSlots> sampler{};
        bool indexedAtlas = false;
        bool operator==(const TextureSet& o) const {
            // Fixed-size comparisons inline on mobile. Compare each array separately
            // so that no padding between fields participates in the cache key.
            static_assert(std::has_unique_object_representations_v<conduit::texture_handle>);
            static_assert(kTextureSlots % 16 == 0);
            if (texture[0] != o.texture[0] || indexedAtlas != o.indexedAtlas)
                return false;
            for (size_t i = 0; i < kTextureSlots; i += 16)
                if (std::memcmp(texture.data() + i, o.texture.data() + i, 16 * sizeof(texture[0])) != 0)
                    return false;
            for (size_t i = 0; i < kTextureSlots; i += 16)
                if (std::memcmp(sampler.data() + i, o.sampler.data() + i, 16 * sizeof(sampler[0])) != 0)
                    return false;
            return true;
        }
    };

    struct TextureSetHash {
        size_t operator()(const TextureSet& s) const;
    };

    struct RingSlice {
        conduit::buffer_handle buffer;
        uint32_t chunk = 0;
        uint64_t offset = 0;
        uint8_t* data = nullptr;
    };

    class Arena {
        friend class ChunkMeshStore;
        // A prefetched vertex buffer has no layout or live allocations yet.
        // Its GPU descriptor is byte-addressed, so only the CPU allocator changes.
        void SetUnusedLayout(uint32_t count, uint32_t stride) {
            ranges.Reset(count);
            elementBytes = stride;
        }

    public:
        bool Create(conduit::device& device, uint32_t elements, uint32_t elementBytes,
                    conduit::buffer_usage usage, const char* name);
        void Destroy(conduit::device& device);
        bool Alloc(uint32_t count, uint32_t& first) {
            return ranges.Alloc(count, first);
        }
        void Free(uint32_t first, uint32_t count) {
            ranges.Free(first, count);
        }
        bool Unused() const {
            return ranges.Unused();
        }
        void Reset() {
            ranges.Reset(ranges.Capacity());
        }
        uint32_t Capacity() const {
            return ranges.Capacity();
        }
        uint32_t FreeTotal() const {
            return ranges.FreeTotal();
        }
        uint32_t LargestFree() const {
            return ranges.LargestFree();
        }
        uint32_t BestFitSize(uint32_t n) const {
            return ranges.BestFitSize(n);
        }
        conduit::buffer_handle Buffer() const {
            return buffer;
        }
        uint32_t ElementBytes() const {
            return elementBytes;
        }
        conduit::state BarrierState() const {
            return state;
        }
        uint64_t Bytes() const {
            return static_cast<uint64_t>(ranges.Capacity()) * elementBytes;
        }

        void Detach() {
            buffer = {};
        }

        bool Rebuild(conduit::device& device);

    private:
        conduit::buffer_usage usage = conduit::buffer_usage::none;
        const char* name = nullptr;
        conduit::buffer_handle buffer;
        RangeAllocator ranges;
        uint32_t elementBytes = 0;
        conduit::state state = conduit::state::vertex_buffer;
    };

    struct GpuSettings {
        conduit::api api = conduit::api::vulkan;
        uint32_t adapterIndex = 0;
        bool validation = false;
        conduit::native_window window;
        std::shared_ptr<void> windowLifetime;
        uint32_t width = 0, height = 0;
        conduit::present_mode present = conduit::present_mode::fifo;
        uint32_t framesInFlight = 2;
        bool hdr = false;
        bool asyncPipelines = true;
        uint32_t pipelineThreads = 0;
        bool allowAsyncCompute = true;
        uint64_t ringChunkBytes = 4ull << 20;
        uint64_t terrainPageBytes = 256ull << 20;

        bool offscreen = false;
        conduit::vendor_hooks hooks;
        std::span<const uint8_t> pipelineCache;
        std::string pipelineCachePath;
        bool asyncFreshUploads = true;
        bool asyncLiveUploads = true;
        bool parallelUploads = true;
        bool parallelSceneRecording = true;
        uint32_t recordingWorkers = 3;
        bool asyncTerrainCompute = true;
        bool indexedAtlas = true;
        bool reflex = false;
    };

    class Gpu {
    public:
        ~Gpu();

        bool Init(const GpuSettings& settings, std::span<const uint8_t> shaderPack, std::string* error);
        void Shutdown();

        conduit::device& Dev() {
            return *device;
        }
        const conduit::device_caps& Caps() const {
            return device->caps();
        }
        conduit::api Api() const {
            return settings.api;
        }
        // OpenGL takes several layers of an array texture in one call, and every call costs a phone
        // a tenth of a millisecond.
        bool CopiesManyLayers() const {
            return Api() == conduit::api::gles || Api() == conduit::api::opengl;
        }
        const GpuSettings& Settings() const {
            return settings;
        }
        conduit::swapchain* Chain() {
            return swapchain.get();
        }
        SecondaryProbe* ProbeAdapter() {
            return secondary && secondary->Healthy() ? secondary.get() : nullptr;
        }
        const conduit::shader_library& Library() const {
            return library;
        }
        conduit::shader_target ShaderTarget() const {
            return target;
        }
        uint32_t Frames() const {
            return settings.framesInFlight;
        }

        int Program(std::string_view name) const;
        bool UseDepthGather() const;
        bool GraphicsProgramAvailable(int program) const {
            return program >= 0 && static_cast<size_t>(program) < vertexShaders.size() &&
                   static_cast<size_t>(program) < fragmentShaders.size() && vertexShaders[program] &&
                   fragmentShaders[program];
        }
        int IndexedAtlasProgram(int base) const {
            return indexedAtlasEnabled && base >= 0 && static_cast<size_t>(base) < indexedVariants.size()
                       ? indexedVariants[base]
                       : -1;
        }
        void SetIndexedAtlasEnabled(bool enabled) {
            indexedAtlasEnabled = enabled && indexedAtlasTable && !indexedVariants.empty();
        }
        const conduit::program_info& ProgramInfo(int program) const {
            return library.programs()[static_cast<size_t>(program)];
        }
        bool PipelineReady(const PipelineKey& key);
        // Whether any created graphics pipeline is still compiling (its draws are being skipped).
        bool PipelinesPending() const;
        conduit::pipeline_handle Pipeline(const PipelineKey& key);
        const char* PipelineName(conduit::pipeline_handle h) const {
            const auto it = pipelineNames.find(h.value);
            return it == pipelineNames.end() ? "pipeline" : it->second;
        }

        std::vector<PipelineKey> PipelineKeys() const;

        void ClearPipelines();
        void SavePipelineCache();
        // Builds pipelines that an earlier session used, at least one per call and for about this long. Only
        // for drivers that compile while the frame waits.
        void WarmPipelines(double budgetMs);

        void WaitForInputSlot();
        double deviceBeginMs = 0;
        void BeginFrame();
        void EndFrame();

        bool AcquireImage(conduit::swapchain::image& out);
        void PresentImage();
        bool SetExportTarget(bool enabled, uint32_t width, uint32_t height);

        bool PrepareSurface(uint32_t width, uint32_t height, bool drawable, bool nativeChanged);
        bool SurfaceReadyFor(uint32_t w, uint32_t h) const {
            return surfaceResize.ReadyFor({w, h});
        }
        void InvalidateSurface() {
            surfaceResize.RequireRecreate();
        }
        void SetWindow(const conduit::native_window& window, std::shared_ptr<void> lifetime = {}) {
            settings.window = window;
            settings.windowLifetime = std::move(lifetime);
        }
        void SetPresentMode(conduit::present_mode mode);
        conduit::format TargetFormat() const {
            return targetFormat;
        }
        uint32_t TargetWidth() const {
            return targetWidth;
        }

        uint32_t AcquireFailures() const {
            return surfaceResize.Failures();
        }
        uint32_t TargetHeight() const {
            return targetHeight;
        }
        conduit::texture_handle OffscreenTexture() const {
            return offscreen;
        }

        uint32_t FrameSlot() const {
            return device->frame_slot();
        }

        RingSlice Ring(uint64_t bytes, uint64_t align);
        RingSlice IndexRing(uint64_t bytes, uint64_t align);
        bool SeparateIndexBuffers() const {
#ifdef __EMSCRIPTEN__
            return (settings.api == conduit::api::gles || settings.api == conduit::api::opengl);
#else
            return false;
#endif
        }
        conduit::bind_group_handle UniformGroup(uint32_t chunk) const {
            return ringGroups[FrameSlot()][chunk];
        }
        conduit::buffer_handle RingBuffer(uint32_t chunk) const {
            return rings[FrameSlot()][chunk].buffer;
        }
        uint32_t uniformRange() const {
            return uniformRangeBytes;
        }
        bool RingStorage() const {
            return ringStorage;
        }

        conduit::bind_group_handle TextureGroup(const TextureSet& set);
        void ForgetTexture(conduit::texture_handle texture);
        // Conservatively invalidate persistent bindings when textures are retired.
        uint64_t TextureLifetimeEpoch() const {
            return textureLifetimeEpoch;
        }
        conduit::sampler_handle Sampler(SamplerKind kind) const {
            return samplers[static_cast<size_t>(kind)];
        }
        conduit::pipeline_layout_handle Layout() const {
            return pipelineLayout;
        }
        conduit::bind_layout_handle UniformLayout() const {
            return uniformLayout;
        }
        conduit::texture_handle White2D() const {
            return white2d;
        }
        conduit::texture_handle WhiteArray() const {
            return whiteArray;
        }

        void WriteBuffer(const Arena& arena, uint64_t byteOffset, const void* data, uint64_t bytes) {
            WriteBuffer(arena.Buffer(), arena.BarrierState(), byteOffset, data, bytes);
        }
        void WriteBuffer(conduit::buffer_handle buffer, conduit::state resting, uint64_t byteOffset,
                         const void* data, uint64_t bytes);
        void* StageTerrain(const Arena& arena, uint64_t offset, uint64_t bytes);
        bool StageZero(conduit::buffer_handle buffer, conduit::state resting, uint64_t offset,
                       uint64_t bytes);
        void* StageBuffer(conduit::buffer_handle buffer, conduit::state resting, uint64_t byteOffset,
                          uint64_t bytes);
        void* StageBuffer(const Arena& arena, uint64_t byteOffset, uint64_t bytes) {
            return StageBuffer(arena.Buffer(), arena.BarrierState(), byteOffset, bytes);
        }

        struct ArenaCopy {
            conduit::buffer_handle dst;
            uint64_t dstOffset, srcOffset, bytes;
        };
        // Frame-tail graphics copies between existing vertex arenas. All
        // resources must already be uploaded and in their known resting state.
        bool RecordArenaCopies(conduit::command_list& list, conduit::buffer_handle src,
                               std::span<const ArenaCopy> copies);
        // Call only on newly allocated, not yet used GPU buffers.
        void MarkFreshBuffer(conduit::buffer_handle buffer);
        void ForgetBuffer(conduit::buffer_handle buffer);
        conduit::buffer_handle CreateStatic(const void* data, uint64_t bytes, conduit::buffer_usage usage,
                                            const char* name);
        struct ImageWrite {
            conduit::texture_handle texture;
            uint32_t mip = 0, layer = 0, x = 0, y = 0, width = 0, height = 0;
            uint64_t source = 0;
            uint32_t rowBytes = 0, blockRows = 0;
            conduit::buffer_handle staged{};
            uint64_t ByteSize() const {
                return uint64_t{rowBytes} * blockRows;
            }
        };

        void WriteTexture(conduit::texture_handle texture, uint32_t layer, uint32_t x, uint32_t y,
                          uint32_t width, uint32_t height, const void* data, uint32_t rowBytes = 0,
                          uint32_t mip = 0);
        // Same result as WriteTexture for an RGBA8 array texture created with ScatterUsage(), but
        // all such writes to one mip are recorded as one compute dispatch instead of one copy per
        // subresource. Uses WriteTexture whenever the scatter path cannot keep the write order.
        void ScatterTexture(conduit::texture_handle texture, uint32_t layer, uint32_t x, uint32_t y,
                            uint32_t width, uint32_t height, const void* rgba, uint32_t rowBytes = 0,
                            uint32_t mip = 0);
        // Usage to add to textures that receive ScatterTexture writes; none when unsupported.
        conduit::texture_usage ScatterUsage();

        conduit::texture_handle CreateSampled(conduit::texture_desc desc);
        void DestroyTexture(conduit::texture_handle texture);
        void Flush(conduit::command_list& list);
        // Call only before recording any resource use for the current graphics submission.
        // Previous graphics submissions can still be in flight; GPU fences synchronize them.
        // If completion is supplied, record ownership acquisition in this list
        // and return its copy-queue wait. Submit this list with SubmitFrameGraphics.
        // Otherwise submit the separate acquisition list as before.
        void FlushAtFrameStart(conduit::command_list& list, conduit::fence_op* completion = nullptr);
        // Stable, concurrent-sharing terrain buffers may be processed on a compute
        // queue while unrelated transfers and CPU recording proceed. The next
        // frame graphics submission waits on both independent timelines.
        conduit::command_list* AcquireTerrainCompute(std::span<const conduit::buffer_handle> resources,
                                                     uint32_t workItems);
        bool SubmitTerrainCompute(conduit::command_list& list);
        void SubmitFrameGraphics(conduit::command_list& list, conduit::fence_op copy = {});
        void SubmitFrameGraphics(std::span<conduit::command_list* const> lists, conduit::fence_op copy = {});
        // Independent prefix must not consume terrain compute outputs. This
        // submission leaves the compute dependency pending for the later join.
        bool SubmitIndependentGraphics(std::span<conduit::command_list* const> lists,
                                       conduit::fence_op copy = {});
        // All shared terrain buffer consumers must precede this boundary.
        bool SubmitTerrainReleaseGraphics(std::span<conduit::command_list* const> lists,
                                          conduit::fence_op copy = {});
        std::span<conduit::command_list* const>
        RecordGraphicsJobs(std::span<const conduit::recording_job> jobs);
        void FlushRingWrites();

        void FlushRings();
        bool HasPendingWrites() const {
            return !bufferWrites.empty() || !imageWrites.empty();
        }

        conduit::state StateOf(conduit::texture_handle texture) const;
        bool HasPendingTextureUpload(conduit::texture_handle texture) const;
        void Transition(conduit::command_list& list, conduit::texture_handle texture, conduit::state to);
        struct TextureTransition {
            conduit::texture_handle texture;
            conduit::state to;
            bool force = false;
        };
        // Coalesce distinct resources into a single backend barrier call. Repeated
        // conflicting transitions are split so the original ordering is preserved.
        void TransitionBatch(conduit::command_list& list, std::span<const TextureTransition> transitions);
        // Plan a non-conflicting batch on the submission thread. Workers only
        // record the returned barriers; no access to the mutable texture map.
        void PlanTransitions(std::span<const TextureTransition> transitions,
                             std::vector<conduit::texture_barrier>& barriers);
        void SetState(conduit::texture_handle texture, conduit::state state);

        uint64_t FrameNumber() const {
            return device->frame_number();
        }

        struct BufferSource {
            conduit::buffer_handle buffer;
            conduit::state resting = conduit::state::vertex_buffer;
            uint64_t bytes = 0;
        };

        std::vector<std::vector<uint8_t>> ReadBuffers(std::span<const BufferSource> sources);
        std::vector<std::vector<uint8_t>> ReadTextures(std::span<const conduit::texture_handle> textures);

    private:
        struct RingChunk {
            conduit::buffer_handle buffer;
            uint8_t* data = nullptr;
            uint64_t size = 0;
            uint64_t used = 0;
            uint32_t idle = 0;
            bool indexOnly = false;
            bool sealed = false;
        };
        struct BufferWrite {
            conduit::buffer_handle buffer;
            conduit::state state;
            uint64_t offset, bytes, source;
            conduit::buffer_handle staged{};
            bool zero = false;
            uint32_t quadStride = 0;
        };

        bool RecreateSurface(uint32_t width, uint32_t height);
        void RefreshSurfaceExtent();
        void LogSwapchain(uint32_t width, uint32_t height) const;
        bool CreateRing(uint32_t slot, uint64_t minimum, bool indexOnly);
        RingSlice RingImpl(uint64_t bytes, uint64_t align, bool indexOnly);
        void ReleaseRings();
        void BuildSamplers();
        bool BuildLayouts();

        GpuSettings settings;
        FrameLatency latency;
        std::unique_ptr<conduit::instance> instance;
        std::unique_ptr<conduit::device> device;
        std::unique_ptr<SecondaryProbe> secondary;
        std::unique_ptr<GreedyCompute> greedy;
        // The retired swapchain retains its surface until it has been destroyed.
        std::shared_ptr<void> swapchainLifetime;
        std::unique_ptr<conduit::swapchain> swapchain;
        conduit::shader_library library;
        std::vector<uint8_t> packBytes;
        std::vector<conduit::shader_handle> vertexShaders, fragmentShaders;
        conduit::shader_target target = conduit::shader_target::spirv;

        conduit::bind_layout_handle uniformLayout, textureLayout;
        conduit::pipeline_layout_handle pipelineLayout, indexedPipelineLayout;
        conduit::bind_layout_handle indexedTextureLayout;
        std::vector<int> indexedVariants;
        std::unique_ptr<IndexedAtlasTable> indexedAtlasTable;
        bool indexedAtlasEnabled = false;
        std::unordered_map<uint32_t, const char*> pipelineNames;
        // Draws alternate between a handful of pipelines (entity, mask, glint,
        // items, UI); remember several instead of only the last one.
        RecentMaterialGroups<std::array<uint64_t, 4>, conduit::pipeline_handle, 8> recentPipelines;
        std::array<conduit::sampler_handle, static_cast<size_t>(SamplerKind::Count)> samplers{};
        uint32_t uniformRangeBytes = 4096;
        bool ringStorage = true;

        std::unordered_map<PipelineKey, conduit::pipeline_handle, PipelineKeyHash> pipelines;
        std::vector<PipelineKey> pipelinesToWarm;
        std::string savedPipelineList;
        void ReadPipelineList();
        void SavePipelineList();
        struct CachedTextureGroup {
            conduit::bind_group_handle group;
            uint64_t textures = 0; // one bit per bound texture, several can share a bit
        };
        std::unordered_map<TextureSet, CachedTextureGroup, TextureSetHash> textureGroups;
        RecentMaterialGroups<TextureSet, conduit::bind_group_handle, 8> recentTextureGroups;
        std::vector<conduit::bind_group_entry> textureEntryScratch;
        std::vector<conduit::bind_group_handle> retiredGroups;
        std::vector<uint32_t> forgottenTextures;
        void RetireForgottenGroups();

        std::vector<std::vector<RingChunk>> rings;
        std::vector<std::vector<conduit::bind_group_handle>> ringGroups;
        std::vector<uint32_t> ringCursor, indexRingCursor;

        struct RawByte {
            uint8_t v;
            RawByte() {}
        };
        std::vector<RawByte> pendingBytes;
        uint64_t pendingPeak = 0;
        uint32_t pendingLowFrames = 0;
        void ReclaimUploadMemory();
        void TrackPendingPeak() {
            pendingPeak = std::max<uint64_t>(pendingPeak, pendingBytes.size());
        }
        GpuWork driverWork;
        bool frameOpen = false;
        bool liveUploadWindow = false;
        std::vector<BufferWrite> bufferWrites;
        std::unordered_set<uint32_t> freshBuffers;
        struct TransferSlot {
            conduit::buffer_handle buffer;
            uint8_t* data = nullptr;
            uint64_t size = 0, used = 0;
            uint32_t lowCycles = 0;
        };
        std::vector<TransferSlot> transferSlots;
        // Copy completion and graphics release have independent producers.
        conduit::fence_handle transferFence, transferReleaseFence;
#if defined(__ANDROID__)
        conduit::fence_handle swapCompletion;
        uint64_t queuedFrames = 0;
#endif
        uint64_t transferValue = 0, transferReleaseValue = 0;
        std::unique_ptr<conduit::parallel_recorder> uploadRecorder;
        conduit::frame_compute_chain computeChain;
        conduit::command_list* deferredTerrainCompute = nullptr;
        void SubmitDeferredTerrainCompute();
        void FlushImpl(conduit::command_list& list, conduit::fence_op* completion);
        void FlushFreshUploads(conduit::command_list& list, conduit::fence_op* completion);
        void FlushLiveUploads(conduit::command_list& list, conduit::fence_op* completion);
        std::string pipelineCacheKey;
        uint64_t savedCacheDigest = 0;
        size_t savedCacheSize = 0;
        std::vector<ImageWrite> imageWrites;
        // Pending compute-scatter writes and their packed RGBA8 texels. No two
        // overlap, and none targets a texture that also has pending copies.
        ScatterCoverage scatterCoverage;
        std::vector<ScatterWrite> scatterWrites;
        std::vector<uint8_t> scatterTexels;
        struct ScatterStaged {
            ScatterBatch batch;
            conduit::bind_group_handle group;
        };
        std::vector<ScatterStaged> scatterStaged;
        struct ScatterPipeline {
            conduit::shader_handle shader;
            conduit::bind_layout_handle bindLayout;
            conduit::pipeline_layout_handle layout;
            conduit::pipeline_handle pipeline;
            int supported = -1; // -1 unknown, 0 no, 1 yes
        } scatter, expand;
        bool PrepareQuadExpansion();
        void RecordQuadExpansion(conduit::command_list& list);
        bool ScatterSupported();
        void DestroyScatterPipeline();
        void DemoteScatter(uint32_t texture);
        void DemoteAllScatter();
        bool StageScatter(conduit::command_list& list);
        void RecordScatter(conduit::command_list& list);
        TextureStates textureStates;
        uint64_t textureLifetimeEpoch = 0;
        std::unordered_map<uint32_t, conduit::state> bufferStates;

        conduit::texture_handle white2d, whiteArray;
        conduit::texture_handle offscreen;
        conduit::texture_handle webGpuSurfaceImage;
        conduit::format targetFormat = conduit::format::bgra8_unorm;
        uint32_t targetWidth = 0, targetHeight = 0;
        SurfaceResizeState surfaceResize;
#if defined(_WIN32) && !defined(PERLIN_UWP)
        bool firstNativePresent = true;
#endif
    };

    uint32_t FormatBytes(conduit::format format);
}
