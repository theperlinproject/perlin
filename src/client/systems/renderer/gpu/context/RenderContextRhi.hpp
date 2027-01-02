#pragma once
#include "client/systems/renderer/gpu/device/StartupFrameRecovery.hpp"
#include "client/systems/renderer/gpu/passes/RecentSkinJobs.hpp"
#include "client/systems/renderer/SoftwareRayQuality.hpp"
#include "client/systems/renderer/gpu/passes/SkinWorkPolicy.hpp"
#include "client/systems/renderer/gpu/passes/ShadowMath.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/gfx/SkyGeometry.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainReplay.hpp"
#include "client/systems/renderer/gpu/terrain/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/terrain/GpuChunkCull.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainGather.hpp"
#include "client/systems/renderer/gpu/device/GpuFeatures.hpp"
#include "client/systems/renderer/gpu/pack/JavaPack.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/mods/ModGpu.hpp"
#include "client/systems/renderer/gpu/transfer/UniformStore.hpp"
#include "client/systems/renderer/gpu/passes/ViewProjectionCache.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasMipCache.hpp"
#include <conduit/render_profile.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "client/systems/renderer/gpu/passes/Programs.hpp"
namespace perlin {
    struct RendererChoice {
        conduit::api api = conduit::api::vulkan;
        uint32_t adapter = 0;
    };

    class RenderContext_rhi : public RenderContext {
    public:
        RenderContext_rhi();
        ~RenderContext_rhi() override;

        bool Initialize(RenderSurface& surface, const Options& options) override;
        void Shutdown() override;
        bool GpuMemoryUsage(uint64_t& dedicated, uint64_t& shared) override;
        std::string RendererName() const override {
            return rendererName;
        }
        std::string ShaderStatus() const override {
            if (javaActive || PackRunning())
                return {};
            if (!packActive && !softwareRayRequested)
                return {};
            if (softwareRayRequested && !softwareRayTracing)
                return "RTX unavailable (fallback)";
            if (softwareRayTracing)
                return std::string("RTX software: ") +
                       (rayVolumeReadyThisFrame ? "world rays ready, Q" + std::to_string(lastRayQuality)
                                                : "awaiting world rays");
            return std::string("Vibrant Visuals: shadows ") +
                   (shadow.active ? "active" : (shadow.enabled ? "building" : "off"));
        }
        std::string GpuVendor() const override;
        std::string GpuDescription() const override;
        void SetVsync(bool enabled) override;
        bool ReloadShaders() override;
        bool WantsRayVolume() const override {
            return packActive && softwareRayTracing && frameOpen && frame.sky.enabled && !PackRunning() &&
                   !javaActive;
        }
        void SetRayMaterials(uint64_t library, int count, std::span<const uint8_t> bytes) override;
        void SetRayVolume(const std::array<int, 3>& origin, uint64_t revision,
                          std::span<const uint8_t> pixels,
                          const rayvolume::Changes* changes = nullptr) override;
        bool PackShadowsActive() const override {
            return packActive || javaActive || (PackRunning() && jpack->ShadowsEnabled());
        }
        bool SetJavaShaderPack(const std::string& path, const std::map<std::string, std::string>& options,
                               std::string& error) override;
        void ClearJavaShaderPack() override;
        bool BeginShaderSwitch() override;
        bool ShaderSwitchCaptured() const override {
            return !shaderHold.requested;
        }
        void ShaderSwitchApplied(bool expectJavaPack) override;
        bool ShaderSwitchHolding() const override {
            return shaderHold.active;
        }
        bool ShaderSwitchRendererReady() const override;
        void EndShaderSwitch() override;
        bool PipelinesPending() const override {
            return gpu.PipelinesPending();
        }
        bool JavaShaderPackActive() const override {
            return javaActive || jpack != nullptr;
        }
        bool JavaPackDrawing() const override {
            return PackRunning();
        }
        bool SupportsModPostEffect() const override {
            return !javaActive && !PackRunning() && !post.failed && ProgramIndex(Program::Post) >= 0;
        }
        void PrepareChunkMesh(Tessellator& tess) override {
            std::shared_lock lock(jpackMutex);
            if (!jpack || meshes.ExtensionBytes() == 0)
                return;
            // An atlas refresh racing conversion must never label vertices
            // computed with the old UV grid as current.
            const auto stamp = jpackStamp.load();
            thread_local std::vector<uint8_t> converted;
            jpack->Convert(tess, converted);
            const auto& vertices = tess.Vertices();
            const auto count = static_cast<uint32_t>(vertices.size());
            const size_t bytes = count ? converted.size() / count : 0;
            const uint32_t stride = meshes.VertexStride();
            const auto indices = [&](RenderLayer layer) {
                return std::span<const uint32_t>(tess.Indices(layer));
            };
            gpu::OrderTerrainQuads(tess.packVertices, bytes, indices, [&](uint8_t* out, auto quads) {
                gpu::GatherTerrainBytes(out, converted.data(), count, quads, bytes, bytes);
            });
            gpu::OrderTerrainQuads(tess.orderedVertices, stride, indices, [&](uint8_t* out, auto quads) {
                gpu::GatherTerrainVertices(out, vertices, quads, stride, false);
            });
            tess.orderedStride = stride;
            tess.packStamp = stamp;
        }
        JavaPackLoad JavaShaderPackLoad() const override {
            JavaPackLoad l;
            if (!jpack || jpackReady || !jpackError.empty())
                return l;
            const gpu::JavaPack::WarmProgress p = jpack->Progress();
            l.active = true;
            l.done = p.done;
            l.total = p.total;
            l.current = p.current;
            return l;
        }
        std::vector<JavaPackOption> JavaShaderPackOptions() const override;
        std::shared_ptr<jshader::ShaderPackInstance> JavaShaderPackInstance() const override {
            return jpack ? jpack->Instance() : nullptr;
        }
        bool JavaPackReady() const {
            return PackRunning();
        }
        std::string JavaShaderPackError() const override {
            return jpackError;
        }
        void SetJavaShaderPackDimension(const std::string& folder) override;
        void SetBlockEmissionLookup(std::function<int(uint16_t)> lookup) override {
            blockEmission = std::move(lookup);
        }
        void SetBlockNameLookup(std::function<std::string(uint16_t)> lookup) override {
            blockNames = std::move(lookup);
        }

        bool FrameSlotReady() override;
        void WaitForInputSlot() override {
            if (initialized)
                gpu.WaitForInputSlot();
        }
        void BeginFrame(const FrameParams& params) override;
        void SetReplayEditorPreview(int x, int y, int w, int h) override {
            editorPreviewRect = {x, y, w, h};
        }
        bool EndFrame() override;
        double TakeLogGpuMs() override {
            return features.TakeLogGpuMs();
        }
        double LastGpuMs() const override {
            return features.LastGpuMs();
        }
        double TakeGeneratedGpuMs(bool repeat = false) override {
            return generatedFeatures.TakeGpuSample(repeat);
        }
        GpuWork LastGpuWork() const override {
            return lastGpuWork;
        }
        DriverWork TotalDriverWork() const override;
        bool PresentGenerated(int index, int total, double phase) override;
        bool CanGenerateFrames() const override {
            return initialized && !offscreen && !fgenBlocked && ProgramIndex(Program::FrameGen) >= 0;
        }
        bool CanPresentGenerated() const override {
            return fgen.valid;
        }
        bool GeneratedFrameSlotReady() override;
        void RequestScreenshot(const std::string& path) override;
        bool SetExportTarget(bool enabled) override {
            offscreen = gpu.SetExportTarget(enabled, static_cast<uint32_t>(std::max(0, forcedW)),
                                            static_cast<uint32_t>(std::max(0, forcedH)));
            return offscreen;
        }
        void SetForcedSize(int w, int h) override {
            forcedW = w;
            forcedH = h;
        }
        void RequestFrameCapture(CaptureSink sink) override;
        void RequestStageCapture(CaptureSink sink, bool withHud) override;
        void RequestWorldCapture(CaptureSink sink) override;
        bool QueryNativeHandles(NativeHandleInfo& out) const override;

        void UploadCrosshair(const Texture& image) override;
        void DrawHudCursor(const ui::CursorLayers& layers) override;
        void UploadSkyTextures(const Texture& sun, const Texture& moon, const Texture& clouds) override;
        void UploadEndSkyTexture(const Texture& endSky) override;
        void ResizeCustomSky(size_t count) override;
        void UploadCustomSkyTexture(size_t index, const std::vector<Texture>& levels) override;
        void DrawCustomSky(const glm::mat4& view, const glm::mat4& celestial, bool afterTerrain = false);
        void DrawEndSky(const glm::mat4& view);
        void UploadAtlas(const uint8_t* rgba, int tilePx, int tiles) override;
        void UploadAtlasPrefix(const uint8_t* rgba, int tilePx, int count, int total) override;
        bool AppendAtlasTiles(const uint8_t* rgba, int tilePx, int first, int tiles) override;
        void UploadTileFlags(const std::vector<uint8_t>& flags) override;
        int MaxAtlasTiles(int tilePx) const override;
        // Zero follows the device. Tests lower it to get the layout of a phone with few layers.
        void LimitAtlasLayers(int layers) {
            atlasLayerLimit = layers;
        }
        int VanillaTilePixels() const override;
        bool DrawsAtlasTile(int tile) const override;
        void UpdateAtlasRegion(int tile, const uint8_t* rgba) override;
        void UpdateAtlasRegions(std::span<const AtlasUpdate> updates, ThreadPool& workers) override;

        uint32_t UiCreateTextureMipped(int width, int height,
                                       const std::vector<const uint8_t*>& levels) override;
        uint32_t UiCreateTexture(int w, int h, const uint8_t* rgba, bool linear,
                                 bool repeat = false) override;
        UiTextureStatus UiTextureState(uint32_t texture) override;
        void UiDestroyTexture(uint32_t texture) override;
        bool UiUpdateTexture(uint32_t texture, int x, int y, int w, int h, const uint8_t* rgba,
                             int rowBytes) override;
        uint32_t UiCreateMesh(const UiVertex* vertices, uint32_t vertexCount, const uint32_t* indices,
                              uint32_t indexCount) override;
        uint32_t UiCreateFrameMesh(const UiVertex* vertices, uint32_t vertexCount, const uint32_t* indices,
                                   uint32_t indexCount) override;
        uint32_t UiCreateFrameQuadMesh(const UiVertex* vertices, uint32_t vertexCount,
                                       MeshSphere* sphere = nullptr) override;
        bool UiUpdateMesh(uint32_t mesh, const UiVertex* vertices, uint32_t vertexCount,
                          const uint32_t* indices, uint32_t indexCount) override;
        void UiDestroyMesh(uint32_t mesh) override;
        bool UiPreferCpuSkin(uint32_t vertexCount) override;
        void UiReportCpuSkin(uint32_t vertexCount, uint64_t ns) override;
        uint32_t UiCreateSkin(const SkinVertex* vertices, uint32_t vertexCount) override;
        void UiDestroySkin(uint32_t skin) override;
        bool UiSkinValid(uint32_t skin) const override;
        uint32_t UiCreateSkinnedFrameMesh(uint32_t skin, const SkinDraw& draw) override;
        uint32_t UiLiveMeshes() const override {
            return staticUiMeshes;
        }
        void UiSubmit(UiLayer layer, const UiDraw& draw) override;
        void SetDollOpacity(float opacity) override {
            dollOpacity = opacity;
        }
        bool UiSubmitParticleQuads(UiLayer, const UiDraw&, std::span<const ParticleQuadInstance>) override;
        bool UiSubmitSheets(UiLayer, const UiDraw&, std::span<const UiVertex>,
                            std::span<const SheetPiece>) override;
        void FramebufferSize(int& w, int& h) const override {
            w = width;
            h = height;
        }

        bool UpdateChunkMesh(int cx, int cz, const Tessellator& tess, uint64_t version) override;
        void RemoveChunkMesh(int cx, int cz) override;
        void ClearChunkMeshes() override;
        void UnloadLevelResources() override;
        void DrawChunkMeshes(const Frustum& frustum, float camX, float camZ) override;
        void SetChunkCullRadius(int chunks) override {
            chunkCullRadius = chunks;
        }
        bool TerrainUnderPressure() const override {
            return meshes.UnderMemoryPressure();
        }
        void TrimChunkCaches() override;
        uint64_t MeshFormatEpoch() const override {
            return meshes.FormatEpoch();
        }
        bool SectionReached(int sx, int sy, int sz) const override {
            return meshes.SectionReached(sx, sy, sz, caveCulling);
        }
        void SetHiddenSections(std::span<const glm::ivec3> cells) override {
            meshes.SetHiddenSections(cells);
        }
        void
        VisitTerrainSections(int cx, int cz, int radius,
                             const std::function<void(const glm::ivec3&, bool, bool)>& visit) const override {
            meshes.VisitSections(sectionView, cx, cz, radius, visit);
        }

        bool RequestRendererSwitch(const std::string& id) override;
        bool RendererSwitchPending() const override;
        bool RebuildDevice(const std::string& id);
        std::string ActiveRendererId() const override {
            return initialized ? conduit::api_id(gpu.Api()) : std::string();
        }
        bool InitializeOffscreen(const gpu::GpuSettings& settings, std::span<const uint8_t> pack,
                                 std::string* error = nullptr);
        bool ReadBackFrame(std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h);

        gpu::Gpu& Gpu() {
            return gpu;
        }
        const gpu::GpuTerrain& Terrain() const {
            return terrain;
        }
        uint64_t CpuOpaqueIndices();
        // Diagnostic for native pixel regressions; true only when a prepared
        // draw used the indexed pipeline and matching descriptor group.
        bool IndexedAtlasPrepared() const {
            return indexedAtlasPrepared;
        }

    private:
        struct DrawCall {
            conduit::pipeline_handle pipeline;
            uint32_t uniformChunk = 0;
            uint32_t uniformOffset = 0;
            conduit::bind_group_handle textures;
            conduit::buffer_handle vertices, indices, instances;
            uint32_t first = 0;
            uint32_t count = 0;
            int32_t baseVertex = 0;
            uint32_t instanceCount = 1;
            conduit::buffer_handle indirect, countBuffer;
            uint32_t indirectDraws = 0;
            uint64_t vertexOffset = 0;
            uint64_t indexOffset = 0;
            uint64_t instanceOffset = 0;
            uint64_t indirectOffset = 0;
            uint64_t countOffset = 0;
            const char* debugLabel = nullptr;
            uint32_t firstRun = 0, runCount = 0; // direct terrain draws in terrainRuns
            conduit::rect rect;
            float bounds[4] = {};
            conduit::index_type indexType = conduit::index_type::u32;
            bool scissor = false;
            bool usesDepth = false;
            bool compactParticles = false;
            bool builtinInstances = false;
            bool builtinUiOffsets = false;
            bool cullable = false;
            // Opaque, depth-written entity draw whose position among neighbouring
            // opaque draws does not change the image (see GroupOpaqueDraws).
            bool reorderable = false;
            // Other depth-tested entity draw (blended layers, items, glint, eyes,
            // shadows): opaque draws of the same section may move before it.
            bool afterOpaque = false;
        };
        struct TerrainRun {
            uint32_t firstIndex, indexCount;
            int32_t baseVertex;
        };
        std::vector<TerrainRun> terrainRuns;
        void GroupOpaqueDraws(View view);
        void BatchUiDraws(View view, bool cull);
        float dollOpacity = 1.0f;
        void CoalesceUiInstances(View view, bool preserveCull = false);
        void RecordUiCull(conduit::command_list& list);
        bool EnsureUiCull();
        void PrepareUiCull();
        struct UiCullEntry {
            uint32_t command[5];
            uint32_t pad[3];
            float bounds[4];
        };
        struct UiCull {
            conduit::shader_handle shader;
            conduit::bind_layout_handle bindLayout;
            conduit::pipeline_layout_handle layout;
            conduit::pipeline_handle pipeline;
            conduit::buffer_handle output;
            uint32_t capacity = 0, lowFrames = 0;
            std::vector<UiCullEntry> entries;
            bool failed = false;
        } uiCull;
        struct SkinParams {
            float rot[3][4];
            float light[4];
            float tint[4];
            float uv[4];
            uint32_t count, flat, outBase, pad;
        };
        static_assert(sizeof(SkinParams) == 112 && offsetof(SkinParams, light) == 48 &&
                      offsetof(SkinParams, tint) == 64 && offsetof(SkinParams, uv) == 80 &&
                      offsetof(SkinParams, count) == 96 && offsetof(SkinParams, outBase) == 104 &&
                      offsetof(SkinParams, pad) == 108);
        struct SkinJob {
            conduit::buffer_handle skin;
            gpu::RingSlice bones, indices;
            uint64_t bonesBytes = 0;
            uint32_t boneCount = 0, skinToken = 0, firstVertex = 0;
            size_t poseOffset = 0;
            bool recorded = false;
            bool rigidQuads = false;
            SkinParams params{};
        };
        struct SkinGpu {
            conduit::buffer_handle buffer;
            uint32_t count = 0, firstVertex = 0, maxBone = 0;
            uint32_t generation = 0;
            bool used = false;
            bool rigidQuads = false;
            gpu::RecentSkinJobs recent;
        };
        struct Skinning {
            conduit::shader_handle shader;
            conduit::bind_layout_handle bindLayout;
            conduit::pipeline_layout_handle layout;
            conduit::pipeline_handle pipeline;
            conduit::buffer_handle out;
            uint64_t capacity = 0, used = 0, wanted = 0;
            uint32_t lowFrames = 0;
            std::vector<SkinJob> jobs;
            gpu::SkinCpuBudget cpuBudget;
            gpu::RecentBonePalettes<gpu::RingSlice> palettes;
            gpu::SkinPoseBytes poseBytes;
            gpu::SkinResultHistory<SkinParams> history;
            bool historyCommitted = false, historyEnabled = false;
            conduit::shader_handle batchShader;
            conduit::bind_layout_handle batchBindLayout;
            conduit::pipeline_layout_handle batchLayout;
            conduit::pipeline_handle batchPipeline;
            conduit::shader_handle quadShader, batchQuadShader;
            conduit::pipeline_handle quadPipeline, batchQuadPipeline;
            bool batchAttempted = false;
            std::vector<gpu::SkinBatchInput> batchInputs;
            std::vector<uint32_t> batchOrder, batchJobs;
            conduit::buffer_handle skinPool;
            gpu::SkinVertexRanges poolRanges;
            bool poolFailed = false;
            std::vector<conduit::buffer_handle> retiredBuffers;
            std::vector<SkinGpu> skins;
            std::vector<uint32_t> freeSlots;
            std::vector<uint32_t> quadIndices;
            bool failed = false;
            bool uniformParams = false;
        } skinning;
        bool EnsureSkinning();
        bool EnsureSkinBatch();
        void ReleaseRetiredSkinBuffers();
        // Minimal-tier native devices pose and cull entities on the CPU: their
        // compute drivers can leave every entity invisible while the world draws.
        // PERLIN_GPU_ENTITIES=1 keeps the GPU paths.
        bool CpuEntityFallback() const;
        void ResetSkinScratch();
        void BeginSkinFrame();
        void RecordSkins(conduit::command_list& list);
        void CommitSkinFrame();
        void DestroySkinning();
        bool CountedIndirect() const;
        conduit::buffer_handle CpuTerrainLocalIndices();
        void PushTerrainRuns(View view, const DrawCall& templ, conduit::buffer_handle vertexBuffer,
                             conduit::buffer_handle indexBuffer, conduit::buffer_handle localIndices,
                             std::span<const gpu::ChunkMeshStore::Run> runs, bool multi);
        bool UseMultiDraw() const;
        bool UseSmallDirectDraws() const;
        bool NormalizeDirectOffsets() const;
        bool AllowPassFusion() const;
        void SavePipelineCache() override;

        struct DrawState {
            Program program = Program::Ui;
            gpu::VertexLayout layout = gpu::VertexLayout::Ui;
            conduit::cull_mode cull = conduit::cull_mode::none;
            conduit::front_face front = conduit::front_face::clockwise;
            bool depthTest = false;
            bool depthWrite = false;
            conduit::compare_op depthOp = conduit::compare_op::less_equal;
            bool blend = false;
            conduit::blend_factor srcColor = conduit::blend_factor::one,
                                  dstColor = conduit::blend_factor::zero;
            conduit::blend_factor srcAlpha = conduit::blend_factor::one,
                                  dstAlpha = conduit::blend_factor::zero;
            conduit::color_mask mask = conduit::color_mask::all;
            conduit::blend_op alphaOp = conduit::blend_op::add;
            bool alphaToCoverage = false;
            bool operator==(const DrawState&) const = default;
        };

        struct UiBindingKey {
            conduit::texture_handle texture, glint;
            gpu::SamplerKind sampler = gpu::SamplerKind::LinearRepeat;
            gpu::SamplerKind glintSampler = gpu::SamplerKind::LinearRepeat;
            View view = View::Gui;
            DrawState state;
            bool operator==(const UiBindingKey&) const = default;
            size_t Slot() const {
                uint64_t h = uint64_t{texture.value} << 32 | glint.value;
                for (const auto part :
                     {static_cast<uint32_t>(view), static_cast<uint32_t>(state.program),
                      static_cast<uint32_t>(state.cull), static_cast<uint32_t>(state.dstColor),
                      static_cast<uint32_t>(state.depthOp), uint32_t{state.depthWrite}})
                    h = (h ^ part) * 0x9E3779B97F4A7C15ull;
                return h >> 54;
            }
        };
        struct UiBinding {
            UiBindingKey key;
            uint64_t frame = ~0ull, textureEpoch = 0, uniformRevision = 0;
            conduit::pipeline_handle pipeline;
            conduit::bind_group_handle textures;
            uint32_t uniformChunk = 0, uniformOffset = 0;
        };
        std::array<UiBinding, 1024> uiBindings;
        gpu::UiInstance lastHudInstance{};
        gpu::RingSlice lastHudSlice{};
        bool worldTuningFrame = false;
        bool PrepareUi(const UiBindingKey& key, DrawCall& out);

        struct Source {
            conduit::buffer_handle buffer;
            uint64_t offset = 0;
        };

        struct ViewData {
            glm::mat4 view{1.0f};
            glm::mat4 proj{1.0f};
            gpu::ViewProjectionCache<glm::mat4> viewProjection;
            bool reversedZ = true;
            uint32_t x = 0, y = 0, w = 0, h = 0;
            conduit::format colorFormat = conduit::format::bgra8_unorm;
            conduit::format depthFormat = conduit::format::d32_float;
            uint32_t colorCount = 1;
            conduit::format colorFormat1 = conduit::format::rgba8_unorm;
            conduit::format colorFormat2 = conduit::format::rgba8_unorm;
            std::vector<DrawCall> draws;
            void CopyStateFrom(const ViewData& source) {
                view = source.view;
                proj = source.proj;
                reversedZ = source.reversedZ;
                x = source.x;
                y = source.y;
                w = source.w;
                h = source.h;
                colorFormat = source.colorFormat;
                depthFormat = source.depthFormat;
                colorCount = source.colorCount;
                colorFormat1 = source.colorFormat1;
                colorFormat2 = source.colorFormat2;
            }
        };

        struct Target {
            conduit::texture_handle color;
            conduit::texture_handle depth;
            conduit::texture_handle color1;
            conduit::texture_handle color2;
            uint32_t w = 0, h = 0;
            conduit::format colorFormat = conduit::format::rgba8_unorm;
        };

        struct TexRec {
            conduit::texture_handle handle;
            uint32_t w = 0, h = 0, layers = 1, mips = 1;
            conduit::format format = conduit::format::rgba8_unorm;
            gpu::SamplerKind sampler = gpu::SamplerKind::LinearClamp;
            bool used = false;
            bool binaryAlpha = false; // Known opaque or cutout RGBA8 texels.
            std::vector<uint8_t> backup;

            TexRec() = default;
            TexRec(const TexRec&) = delete;
            TexRec& operator=(const TexRec&) = delete;
            TexRec(TexRec&& other) noexcept {
                *this = std::move(other);
            }
            TexRec& operator=(TexRec&& other) noexcept {
                if (this != &other) {
                    Reset();
                    handle = std::exchange(other.handle, {});
                    owner = std::exchange(other.owner, nullptr);
                    w = other.w;
                    h = other.h;
                    layers = other.layers;
                    mips = other.mips;
                    format = other.format;
                    sampler = other.sampler;
                    used = std::exchange(other.used, false);
                    binaryAlpha = std::exchange(other.binaryAlpha, false);
                    backup = std::move(other.backup);
                }
                return *this;
            }
            ~TexRec() {
                Reset();
            }

            void Adopt(gpu::Gpu& gpu, conduit::texture_handle created) {
                owner = &gpu;
                handle = created;
            }
            void Reset() {
                if (owner && handle)
                    owner->DestroyTexture(handle);
                handle = {};
                owner = nullptr;
                w = h = 0;
                layers = mips = 1;
                format = conduit::format::rgba8_unorm;
                sampler = gpu::SamplerKind::LinearClamp;
                used = false;
                binaryAlpha = false;
                backup.clear();
            }
            TexRec Describe() const {
                TexRec copy;
                copy.w = w;
                copy.h = h;
                copy.layers = layers;
                copy.mips = mips;
                copy.format = format;
                copy.sampler = sampler;
                copy.used = used;
                copy.binaryAlpha = binaryAlpha;
                return copy;
            }

        private:
            gpu::Gpu* owner = nullptr;
        };

        struct UiPage {
            gpu::Arena vb, ib;
            bool live = false;
        };
        struct UiMeshGpu {
            std::shared_ptr<std::vector<UiVertex>> cpuVertices;
            std::shared_ptr<std::vector<uint32_t>> cpuIndices;
            int page = -1;
            uint32_t vFirst = 0, vCount = 0, iFirst = 0, iCount = 0;
            uint32_t generation = 0;
            bool used = false;
            bool transient = false;
            bool lazyRing = false;
            bool skinned = false;
            gpu::RingSlice tv, ti;
            float bounds[4] = {0, 0, 0, -1};
        };
        bool RouteToJavaPack(UiLayer layer, const UiDraw& draw, const UiMeshGpu& mesh,
                             conduit::texture_handle texture, bool glint);

        struct Stage {
            enum class Kind : uint8_t { Pass, Copy, Occlusion, ReadVisibility } kind = Kind::Pass;
            Target target;
            bool toScreen = false, useScreenDepth = false;
            std::vector<View> views;
            bool clearColor = false, clearDepth = false;
            float clear[4] = {0, 0, 0, 1};
            // A draw gives this colour to every pixel that nothing opaque covers, instead of the clear.
            bool filled = false;
            conduit::texture_handle copySrc, copyDst;
            bool copyDepth = false;
            bool discardDepth = false;
            bool reuseDepth = false;
            bool overwrite = false;
            uint32_t copyW = 0, copyH = 0;
            uint32_t visibilityPages = 0, visibilityPageWords = 0;
        };
        struct ScenePart {
            size_t stageIndex = 0;
            conduit::command_list* draw = nullptr;
            conduit::command_list* continuation = nullptr;
        };
        size_t PrepareSceneBatch(std::span<const Stage> passes, std::span<ScenePart> parts);
        std::vector<Stage> stages, overlayStageScratch;
        uint64_t lightmapRevision = 0;
        Target terrainVisibilityTarget;
        bool QueueVisibilityProbe(uint32_t w, uint32_t h, bool includeCutout);
        struct SurfaceCache {
            struct Key {
                glm::mat4 clip{1.0f};
                glm::vec3 origin{};
                std::array<float, 5> fog{};
                uint64_t meshes = 0;
                int radius = 0;
                bool cavesEnabled = false;
                bool operator==(const Key&) const = default;
            } key{};
            Target target{};
            conduit::format parameterFormat = conduit::format::rgba16_float;
            uint64_t atlas = 0;
            uint32_t stableFrames = 0;
            bool saved = false;
            conduit::texture_handle bakedColor;
            conduit::format bakeFormat = conduit::format::unknown;
            std::array<float, 3> bakeFog{};
            uint64_t bakeLightmap = 0;
            uint32_t bakeFrames = 0;
            bool baked = false;
        } surfaceCache;
        gpu::TerrainReplay terrainReplay;
        bool replayedTerrain = false;
        gpu::TerrainReplay::Action SelectTerrainReplay(const Frustum& frustum);
        bool PrepareReplayDraw(DrawCall& resolve);
        bool PrepareReplayTarget(const ViewData& world);
        bool CaptureTerrain(size_t first, const DrawCall& resolve);
        void DestroyStationaryTerrainTargets();
        bool CanCacheStockTerrain() const;
        bool DrawCachedTerrainSurface();
        bool PrepareBakedTerrainSurface(const ViewData& world, bool sourceFresh, DrawCall& resolve);
        std::array<int, 4> editorPreviewRect{};
        conduit::texture_handle editorPreviewColor;
        uint32_t editorPreviewW = 0, editorPreviewH = 0;
        conduit::format editorPreviewFormat = conduit::format::unknown;
        bool PrepareEditorPreview(conduit::texture_handle image);
        void InsertEditorPreview(const Target& screen);

        // The picture below a layer of the interface, and smaller copies of it for wide blurs.
        static constexpr int kBackdropLevels = 5;
        std::array<conduit::texture_handle, kBackdropLevels> backdrop{};
        uint32_t backdropW = 0, backdropH = 0;
        int backdropIdle = 0;
        bool EnsureBackdrop();
        void ReleaseBackdrop();
        void PrepareBackdrop();
        void InsertBackdrop(const Target& screen);
        void PrepareModGrade();
        void InsertModGrade(const Target& screen);
        static View BackdropView(View view) {
            return view == View::Gui ? View::GuiOver : view == View::Top ? View::TopOver : view;
        }

        struct CameraHistory {
            glm::dmat4 view{1.0}, proj{1.0}, prevView{1.0}, prevProj{1.0}, prev2View{1.0};
            glm::dmat4 relativeView{1.0}, prevRelativeView{1.0};
            bool firstPerson = true, prevFirstPerson = true;
            bool relativeValid = false, prevRelativeValid = false;
            glm::dvec3 eye{0.0}, prevEye{0.0};
            bool haveCur = false, havePrev = false, havePrev2 = false;
            bool teleported = false;
            int sizeW = 0, sizeH = 0;
            double time = 0.0, prevTime = 0.0;
        } cam;

        struct PostPlan {
            bool active = false;
            int w = 0, h = 0;
            bool scaled = false;
            bool temporal = false;
            bool bloom = false, bloomMasked = false;
            bool blur = false, softened = false;
            bool sceneCopy = false;
            float jitter[2] = {0, 0};
            float jitterUv[2] = {0, 0};
            bool packUpscale = false;
            bool packSharpen = false;
            bool packSpatial = false;
            bool finalAA = false;
            bool fusedSpatial = false;
        } plan;
        struct PostTargets {
            conduit::texture_handle worldColor, worldDepth;
            uint32_t worldW = 0, worldH = 0;
            bool worldSampledDepth = false;
            conduit::format worldFormat = conduit::format::unknown;
            conduit::texture_handle hist[2];
            int read = 0;
            bool histValid = false;
            uint32_t histIdle = 0, bloomIdle = 0, sceneIdle = 0, inactiveFrames = 0;
            float lastTime = 0.0f;
            conduit::texture_handle bloom[4];
            uint32_t bloomW[4] = {}, bloomH[4] = {};
            conduit::texture_handle up[3];
            uint32_t upW = 0, upH = 0;
            int upHistory = 0;
            bool upHistoryValid = false;
            uint32_t frameIndex = 0;
            conduit::texture_handle sceneColor, sceneDepth;
            bool sceneValid = false;
            bool failed = false;
            conduit::texture_handle javaAux;
            conduit::texture_handle javaC1, javaC2, javaC3, javaC4, javaC5, javaC7;
            conduit::texture_handle javaTempA, javaTempB, javaTempC;
            bool javaChainClear = false;
            uint32_t javaChainW = 0, javaChainH = 0;
            conduit::texture_handle packLow, packDepth, javaFinal;
            uint32_t javaFinalW = 0, javaFinalH = 0;
            uint32_t packLowW = 0, packLowH = 0;
            bool packLowValid = false, packWaiting = false;
        } post;
        bool PlanPackUpscale(const FrameParams& params);
        void RecordPackUpscale();
        void RecordTemporalOutput(conduit::texture_handle source);
        void PlanPost(const FrameParams& params);
        bool EnsureWorldTargets(uint32_t w, uint32_t h, bool sampledDepth, bool history);
        bool EnsureBloomTargets();
        bool EnsureUpscaleTargets(uint32_t required);
        bool EnsureSceneTargets();
        void DestroyPostTargets();
        void ReleasePostTexture(conduit::texture_handle& texture);
        void TrimPostTargets(bool blur, bool bloom, bool scene);
        void RecordPost();
        void FullscreenPass(View view, Program program, conduit::format colorFormat, uint32_t w, uint32_t h,
                            bool additive);
        conduit::texture_handle RecordUpscale(conduit::texture_handle source, uint32_t sourceW,
                                              uint32_t sourceH);
        void RecordBloom(float strength);
        void RecordSunRays(float W, float H);
        void RunStage(conduit::command_list& list, const Stage& stage);
        void RecordStageViews(conduit::command_list& list, const Stage& stage);
        bool CanFuseGlesScreen() const;
        size_t TryFuseScreenOverlay(conduit::command_list& list, const gpu::ModGpu::Screen& modScreen,
                                    size_t stageIndex);
        bool EnsureOverlayDepthReset(conduit::format color);
        conduit::pipeline_handle overlayDepthReset;
        conduit::format overlayDepthResetFormat = conduit::format::unknown;
        struct FrameGenState {
            conduit::texture_handle final, hudless, depth, previousColor, previousDepth, flow;
            conduit::texture_handle depthSource;
            uint32_t w = 0, h = 0;
            conduit::format format = conduit::format::unknown;
            bool valid = false, historyValid = false, cameraMoving = false;
            bool packScene = false, blurred = false;
            double captureTime = 0.0, interval = 0.0;
            glm::dmat4 delta{1.0}, proj{1.0}, prevToCur{1.0};
            float jitterUv[2]{}, previousJitter[2]{};
            uint32_t depthW = 0, depthH = 0;
            uint32_t pendingDepthW = 0, pendingDepthH = 0, stableDepthAttempts = 0;
            uint32_t flowW = 0, flowH = 0, flowTile = 4;
            bool flowReady = false;
        } fgen;
        mutable bool fgenBlocked = false;
        int presentApplied = -1;
        void ApplyPresentMode();
        bool EnsureFrameGenTargets(uint32_t w, uint32_t h, conduit::format format);
        void DestroyFrameGenTargets();
        bool FrameGenWanted(conduit::texture_handle image) const;
        void CaptureHudless(conduit::command_list& list, const Target& screen);
        void CaptureFinal(conduit::command_list& list, const Target& screen);
        void CollectStageTransitions(const Stage& stage,
                                     std::vector<gpu::Gpu::TextureTransition>& transitions);
        void ReadyForSampling(conduit::command_list& list, const Target& target);
        void RecordStageDraws(conduit::command_list& list, const Stage& stage);
        bool RecordParallelStages(std::span<const Stage> passes, conduit::command_list*& list,
                                  std::vector<conduit::command_list*>& ordered);
        bool RecordParallelDraws(const Stage& stage, conduit::command_list*& list,
                                 std::vector<conduit::command_list*>& ordered);
        static conduit::rendering_desc StageDesc(const Stage& stage);
        void FuseStages(std::vector<Stage>& passes);
        std::vector<conduit::texture_handle> postTextures;

        struct ShadowMap {
            conduit::texture_handle color, tint;
            float sample[16] = {}, raster[16] = {}, info[4] = {};
        };
        struct ShadowState {
            bool enabled = false, tintEnabled = false, active = false, entities = false, entityFailed = false;
            bool building = false, fading = false, haveKey = false, replaces = false;
            int size = 0;
            float distance = 80.0f;
            conduit::texture_handle buildDepth, entityColor, entityDepth;
            ShadowMap maps[2];
            int front = -1;
            int64_t key[6] = {};
            int framesSince = 0;
            uint32_t entityDepthIdle = 0;
            double lastTime = 0.0, blocksBuiltAt = -100.0;
            float fadeT = 0.0f, fadeWeight = 0.0f;
            glm::vec3 buildRight{1, 0, 0}, buildUp{0, 1, 0}, buildFwd{0, 0, 1};
            float buildCx = 0, buildCy = 0, buildCz = 0;
            std::vector<std::pair<int64_t, uint8_t>> buildList;
            bool gpuCasters = false, stableInputs = false;
            uint64_t buildAtlasRevision = 0, buildMeshEpoch = 0;
            float buildWaterTile = 0, buildWaterFlowTile = 0;
            float casterPlanes[6][4] = {};
            size_t buildCursor = 0;
            int buildSlice = 0, buildSlices = 1;
            float sampleE[16] = {}, rasterE[16] = {}, infoE[4] = {};
        } shadow;
        std::vector<Stage> shadowStages;
        int shadowQualityBuilt = -1, shadowDistanceBuilt = -1;
        bool shadowConfigDirty = true;
        void InitShadows(int quality, int distance);
        void DestroyShadows();
        bool EnsureEntityShadowMap();
        void RenderShadows(float camX, float camY, float camZ);
        void PlanDirectStages(const FrameParams& params);
        void PlanOverlayStages();
        void SplitOverlayStages();
        void PlanDirectFrame(const FrameParams& params);
        void ReleaseBloomTargets();
        void ApplyTemporalJitter();
        void ConfigureWorldViews(conduit::format colorFormat);
        bool EnsureJavaAuxTarget(conduit::format colorFormat);
        void PlanWorldStages(const Target& world, const float clear[4]);
        void PlanBloomStages(conduit::format colorFormat);
        void PlanBlurStage(const Target& world, conduit::format colorFormat);
        void PlanUpscaleStages(const FrameParams& params, bool noUpscale, conduit::format colorFormat);
        void PlanOutputStage();
        struct CasterBatch {
            std::vector<gpu::ChunkMeshStore::Run> runs;
            int pass = -1;
            uint32_t page = 0;
            bool multi = false;
        };
        void StartShadowBuild(const glm::vec3& light, const glm::vec3& cam, const gpu::shadow::Volume& volume,
                              float step, const std::array<int64_t, 6>& key);
        void CollectShadowCasters(const gpu::shadow::Basis& basis, const glm::vec3& centre,
                                  const gpu::shadow::Volume& volume);
        bool PrimeShadowPass(int pass, const ShadowMap& map, DrawCall& templ, uint32_t page);
        void FlushShadowBatch(CasterBatch& batch, DrawCall& templ);
        void RecordCpuShadowCasters(const ShadowMap& map, size_t count, int& primedPass, DrawCall& templ);
        void RecordGpuShadowCasters(const ShadowMap& map, DrawCall& templ);
        void QueueShadowBuildStages(const ShadowMap& map, bool firstSlice);
        void RecordShadowSlice();
        void StepShadowFade(float dt);
        void QueueEntityShadow(const glm::vec3& light, const glm::vec3& cam,
                               const gpu::shadow::Volume& volume);
        void ConfigureShadowViews();
        void BindShadowSampling();

        bool CreateStaticResources();
        void DestroyStaticResources();
        bool CreateScreenTargets();
        void DestroyScreenTargets();
        void ApplySwitchTo(const std::string& id);
        bool StartDevice(const std::string& forced, std::span<const uint8_t> pack, bool strict);

        void PlanViews(const FrameParams& params);
        bool Prepare(View view, const DrawState& state, DrawCall& out);
        DrawCall& Push(View view, const DrawCall& templ, const Source& vertices, const Source* indices,
                       conduit::index_type indexType, uint32_t first, uint32_t count,
                       const conduit::rect* scissor = nullptr);
        void Submit(View view, const DrawState& state, const Source& vertices, const Source* indices,
                    conduit::index_type indexType, uint32_t first, uint32_t count,
                    const conduit::rect* scissor = nullptr);
        void ApplyMaterial(DrawState& state, const char* material) const;
        DrawState Base(Program program, bool depth, bool depthWrite, conduit::compare_op op) const;
        void ApplyUiEffect(DrawState& state, gpu::UiInstance& instance, const UiDraw& draw) const;
        static inline void ApplyUiBlend(DrawState& state, const UiDraw& draw, bool glint);
        static void ApplySkyBlend(DrawState& s, uint8_t blend, float brightness, float modulator[4]);
        void SetTransform(const glm::mat4& model);
        void SetMatrix(const float columnMajor[16]);
        void BindTexture(const char* name, conduit::texture_handle texture, gpu::SamplerKind sampler);
        void ResetBindings();
        int ProgramIndex(Program program) const;
        void SetFrameUniforms(const FrameParams& params);
        bool ExecuteFrame();
        void PresentClearImage(conduit::command_list& list, const conduit::swapchain::image& image);
        void InvalidatePresentedHistory();
        void Replay(conduit::command_list& list, std::span<const DrawCall> draws);
        void FinishReadbacks();
        void ResolveCapture(conduit::command_list& list, const Target& target, bool worldOnly = false);
        static void SaveBmp(const std::string& path, uint32_t w, uint32_t h, uint32_t pitch,
                            const uint8_t* bgra);

        UiMeshGpu* LookupUiMesh(uint32_t id);
        uint32_t StoreUiMesh(const UiMeshGpu& mesh);
        void ReleaseUiMeshSlot(uint32_t slot);
        void ReleaseFrameMeshes();
        bool AllocUiMesh(uint32_t vertices, uint32_t indices, UiMeshGpu& out);
        void DestroyUi();

        bool DrawDepthSkyBackground();
        void FillBelowSky();
        void SetHorizon(bool own);
        void DrawSky(bool afterTerrain = false, bool drawBackground = true);
        View skyView = View::World;
        bool lateSkyFrame = false;
        void DrawClouds();
        void DrawScreenTint();
        void DrawLayer(RenderLayer layer, Program program, View view, bool late = false);
        bool SplitForOcclusion(View early);
        bool OcclusionTarget(uint32_t& w, uint32_t& h) const;
        DrawState PassState(RenderLayer layer) const;
        conduit::cull_mode cullMode = conduit::cull_mode::back;
        conduit::front_face frontFace = conduit::front_face::clockwise;
        std::vector<gpu::ChunkMeshStore::Run> runScratch;
        gpu::GpuTerrain terrain;
        bool gpuCullFrame = false;
        bool cpuTerrainSelected = false;
        gpu::TerrainSectionCount terrainSectionCount;
        gpu::TerrainCrossover terrainCrossover;
        gpu::TerrainTimingSample terrainTimingSample{};
        // Picks between equivalent render paths by measuring them on this device.
        gpu::DeviceTuner tuner;
        gpu::TunerSample tunerSample{};
        bool terrainPrepass = false;
        std::vector<DrawCall> prepassScratch;
        void InitDeviceTuner();
        void SaveDeviceTuner();
        uint32_t untimedFrames = 0;
        bool TimeThisFrameForLog();
        uint64_t TunerSceneKey() const;
        double terrainPreparationMs = 0;
        double deviceBeginMs = 0, imageAcquireMs = 0;
        double beginAcquireMs = 0, selectionMs = 0;
        gpu::GpuChunkCull fixedCull;
        bool fixedCullFrame = false;
        gpu::GpuFeatures features, generatedFeatures;
        GpuWork lastGpuWork{};
        uint32_t parallelDrawPasses = 0;
        uint64_t parallelDrawCommands = 0;
        std::vector<gpu::GpuTerrain::Draw> terrainDraws;
        gpu::PipelineKey KeyFor(const ViewData& view, const DrawState& state) const;

        void ConvertDepth(const float in[16], float out[16]) const;
        static glm::mat4 ReverseDepth(const glm::mat4& clipFromWorld);
        gpu::GpuTerrain::FrameInput PackCullInput(const Frustum& frustum, bool caves) const;
        static conduit::compare_op ReverseOp(conduit::compare_op op);
        static bool StageReversed(const Stage& stage);
        void UploadLightmap(const uint8_t* pixels);
        bool MakeTexture(TexRec& rec, uint32_t w, uint32_t h, uint32_t layers, uint32_t mips,
                         conduit::format format, gpu::SamplerKind sampler, const char* name,
                         conduit::texture_usage extraUsage = conduit::texture_usage::none);
        void FreeTexture(TexRec& rec) {
            rec.Reset();
        }
        TexRec& AtlasPage(int page) {
            return page == 0 ? atlas : atlasMore[static_cast<size_t>(page - 1)];
        }
        int AtlasReserveFor(int tiles, int tilePx) const;
        static bool KeepsAtlas();
        int AtlasLayersFor(int tiles, int tilePx) const;
        bool AllocateAtlasPage(TexRec& rec, int page, int tiles, int tilePx);
        int AtlasPageRoom(const TexRec& page) const {
            return static_cast<int>(page.layers) * atlasGrid * atlasGrid;
        }
        void WriteAtlasTile(const TexRec& page, int index, const gpu::TileMips& mips);
        bool ValidAtlasUpdate(AtlasUpdate update);
        void ApplyAtlasUpdate(AtlasUpdate update, uint64_t key, gpu::TileMips prepared);
        bool MakeAtlasPage(int page, int tiles, int tilePx);
        bool GrowAtlasPage(int page, int tiles);
        void FreeAtlas(int keptPages = 0);
        void BindAtlas();

        gpu::Gpu gpu;
        std::unique_ptr<gpu::ModGpu> modGpu;
        gpu::GpuSettings settings;
        gpu::UniformStore uni;
        static constexpr int kBuiltinCount = 7;
        std::array<int, kBuiltinCount> builtinIds = {-1, -1, -1, -1, -1, -1, -1};
        gpu::ChunkMeshStore meshes;
        RenderSurface* surface = nullptr;
        bool initialized = false;
        bool offscreen = false;
        bool vsync = true;
        std::string rendererName, adapterName;
        uint64_t nativeWindow = 0, nativeDisplay = 0;
        std::string requestedSwitch;
        bool switchingApi = false;
        mutable std::mutex switchMutex;
        conduit::api AutoApi();
        std::vector<uint8_t> packData;

        int width = 0, height = 0;
        int forcedW = 0, forcedH = 0;
        FrameParams frame{};
        float mvp[16] = {};
        bool caveCulling = true, caveCullingEnabled = true;
        unsigned spectatorCullGrace = 0;
        int chunkCullRadius = 0;
        // What the last terrain pass selected with.
        gpu::ChunkMeshStore::SectionView sectionView;
        bool frameOpen = false;
        bool indexedAtlasPrepared = false;
        bool frameSurfaceReady = false, frameAcquireEarly = false, frameImageReady = false;
        bool frameTargetsReady = false;
        bool webFrameDrawable = false, webFrameRendered = false;
        uint32_t webMissedFrames = 0;
#if defined(_WIN32) && !defined(PERLIN_UWP)
        gpu::StartupFrameRecovery startupFrameRecovery;
#endif
        conduit::swapchain::image frameImage{};
        conduit::format frameTargetFormat = conduit::format::unknown;
        bool packActive = false;
        bool softwareRayTracing = false, softwareRayRequested = false, rayVolumeReadyThisFrame = false;
        uint64_t rayVolumeRevision = 0;
        uint64_t rayMaterialLibrary = 0;
        int rayMaterialCount = 0;
        TexRec rayMaterialTex;
        rayvolume::AdaptiveQuality rayQuality;
        int lastRayQuality = -1;
        bool shaderReloadPending = false;
        bool javaActive = false;
        std::string javaPackPath;
        TexRec javaNoise, javaNormalDef, javaSpecDef, javaBlack, javaCloudWater, javaMaterials;
        struct JavaMaterialRule {
            int id = 0;
            std::vector<std::pair<std::string, std::string>> states;
        };
        std::unordered_map<std::string, std::vector<JavaMaterialRule>> javaMaterialRules;
        size_t javaMaterialCount = 0;
        bool SetBakedJavaShaderPack(const std::string& path,
                                    const std::map<std::string, std::string>& options, std::string& error);
        void ClearBakedJavaShaderPack();
        bool EnsureJavaMaterials();
        bool javaTexReady = false;
        bool EnsureJavaSamplers();
        void FeedJavaUniforms(const FrameParams& params);
        void BindJavaExtras();
        bool JavaChainReady() const;
        bool EnsureJavaChainTargets(uint32_t w, uint32_t h);
        void BuildJavaChainStages();
        void RecordJavaChain();
        void JavaChainBinds();

        std::unique_ptr<gpu::JavaPack> jpack;
        mutable std::shared_mutex jpackMutex;
        std::atomic<uint64_t> jpackStamp{1};
        std::string jpackPath, jpackError, jpackDimension = "world0";
        std::map<std::string, std::string> jpackOptions;
        bool jpackReady = false;
        unsigned jpackRetryFrames = 0;
        // The world image shown while a shader switch settles (see BeginShaderSwitch).
        struct ShaderHold {
            conduit::texture_handle image;
            uint32_t w = 0, h = 0;
            conduit::format format{};
            bool requested = false, captured = false, active = false, expectJava = false;
            unsigned requestFrames = 0;   // frames that could not take the snapshot
            unsigned freshPackFrames = 0; // complete shader pack images drawn since the switch
        } shaderHold;
        // At the first hand/HUD pass: take the requested snapshot, or show it over the live world.
        void HoldAtOverlay(conduit::command_list& list, const Target& screen);
        bool jpackGathered = false;
        bool packFixedCullAttempted = false;
        float jpackScale = 1.0f;
        int jpackUpscaler = 0;
        int jpackShadowQuality = 2;
        conduit::tier deviceTier = conduit::tier::medium;
        int PackShadowLimit() const;
        int PackShadowInterval() const;
        std::function<std::string(uint16_t)> blockNames;
        std::function<int(uint16_t)> blockEmission;
        bool PackRunning() const {
            return jpack && jpackReady;
        }
        bool AttachJavaPack();
        gpu::JavaPack::Config JavaPackConfig() const;
        bool ResolvePrograms();
        std::array<int, static_cast<size_t>(Program::Count)> programIds{};
        std::array<bool, static_cast<size_t>(Program::Count)> builtinPrograms{};
        std::array<gpu::VertexLayout, static_cast<size_t>(Program::Count)> programLayouts{};
        gpu::VertexLayout terrainLayout = gpu::VertexLayout::Terrain;
        void UpdateTerrainFormat();

        std::array<ViewData, static_cast<size_t>(View::Count)> views;
        glm::mat4 model{1.0f};
        bool modelIdentity = true;
        gpu::TextureSet bound;
        struct UniformCache {
            uint64_t version = 0;
            uint32_t chunk = 0, offset = 0;
            uint64_t frame = 0;
            bool valid = false;
        };
        std::vector<UniformCache> uniformCache;
        UniformCache emptyUniform;

        conduit::texture_handle screenDepth;
        uint32_t screenDepthW = 0, screenDepthH = 0;

        TexRec atlas, lightmap, sunTex, moonTex, endSkyTex, cloudMapTex, tileFlagsTex, crosshair,
            rayVolumeTex;
        std::array<TexRec, kAtlasMaxPages - 1> atlasMore;
        int atlasGrid = 1, atlasLayerLimit = 0;
        int tileSize = 16;
        gpu::AnimatedMipCache animatedTiles;
        std::unordered_map<int, uint64_t> uploadedAnimationKeys;
        uint8_t lastLightmap[kLightmapBytes] = {};
        bool lightmapValid = false;
        int crosshairPx = 0;
        void DrawCursorLayer(float x, float y, float w, float h, float u, float top, float bottom);
        std::vector<TexRec> uiTextures;
        static constexpr uint32_t kUiTexSlotBits = 20;
        static constexpr uint32_t kUiTexSlotMask = (1u << kUiTexSlotBits) - 1u;
        std::vector<uint32_t> uiTextureGen;
        TexRec* LookupUiTexture(uint32_t id);
        uint32_t StoreUiTexture(TexRec&& rec);
        std::vector<uint8_t> tileFlagData;
        std::vector<uint8_t> atlasSource;
        uint64_t atlasShadowRevision = 0;
        uint64_t atlasCoverageRevision = 0;
        uint64_t surfaceAtlasRevision = 0;
        bool packedTerrain = false;
        std::array<int, 3> terrainHardwareLodPrograms{-1, -1, -1};
        std::array<int, 3> terrainCellLodPrograms{-1, -1, -1};
        // For an atlas of several pages where one index per pixel is slow or not possible.
        std::array<int, 3> terrainPagedLodPrograms{-1, -1, -1};
        int postGatherProgram = -1, temporalGatherProgram = -1;
        std::array<uint16_t, 32> changingCutoutTextures{};
        size_t changingCutoutCount = 0;
        bool changingCutoutOverflow = false;
        int atlasTiles = 0;
        Texture sunSource, moonSource, endSkySource, cloudSource, iconSource;

        conduit::buffer_handle topSky, bottomSky, belowSky, skyBox, skyBoxIdx, screenTri, starVerts, starIdx,
            sunriseVerts, sunriseIdx, sunVerts, moonVerts, quadIdx, fanIdx, customSkyBox, customSkyCube,
            endSkyBox;
        std::vector<TexRec> customSkyTex;
        std::vector<conduit::buffer_handle> customSkyVb;
        void FreeCustomSkyVb();
        void DropQueuedDraws();
        uint32_t starIndexCount = 0, skyFanIndexCount = 0, sunriseIndexCount = 0;

        CloudTexture cloudTexture;
        gpu::Arena cloudVb, cloudIb;
        uint32_t cloudVertexCapacity = 0, cloudIndexCapacity = 0, cloudIndicesWritten = 0,
                 cloudIndexCount = 0;
        CloudMesh cloudCpu;
        CloudFrame cloudBuiltFrame;
        bool cloudBuiltFancy = false;
        int cloudBuiltRange = 0;
        bool cloudBuilt = false;
        gpu::Arena cloudPackVb;
        uint32_t cloudPackCapacity = 0, cloudPackCount = 0, cloudSerial = 0, cloudPackSerial = ~0u;
        std::array<int, 3> cloudPackSide{};
        std::array<float, 4> cloudPackColor{-1.0f, -1.0f, -1.0f, -1.0f};
        float cloudMinY = 0.0f, cloudMaxY = 0.0f;
        std::future<CloudMesh> cloudJob;
        bool cloudJobRunning = false;
        CloudFrame cloudJobFrame;
        bool cloudJobFancy = false;
        int cloudJobRange = 0;
        uint64_t cloudTextureRevision = 0, cloudJobRevision = 0;
        // Built-in clouds draw only the faces of blocks inside the frustum. The
        // compacted index buffer is rebuilt when the visible block set changes.
        std::vector<CloudCell> cloudCells;
        std::vector<CloudBlock> cloudBlocks;
        std::vector<uint8_t> cloudVisible, cloudCulledState;
        std::vector<uint32_t> cloudCulledScratch;
        gpu::Arena cloudCulledIb;
        uint32_t cloudCulledCapacity = 0, cloudCulledCount = 0, cloudCulledSerial = ~0u;
        // Java pack clouds keep the full vertex buffer and draw only the vertex
        // ranges of visible blocks, so culling never re-uploads vertices.
        bool cloudPackFaceAligned = false;
        std::vector<CloudFaceRange> cloudPackFaceRanges;

        static constexpr uint32_t kUiMeshSlotBits = 20;
        static constexpr uint32_t kUiMeshSlotMask = (1u << kUiMeshSlotBits) - 1u;
        std::vector<UiPage> uiPages;
        std::vector<UiMeshGpu> uiMeshes;
        std::vector<uint32_t> freeUiMeshes, frameUiMeshes;
        uint32_t staticUiMeshes = 0;
        uint32_t staticUiMeshWarnAt = 2048;

        struct Readback {
            conduit::buffer_handle buffer;
            uint32_t w = 0, h = 0, pitch = 0;
            bool bgra = true;
            uint64_t frame = 0;
            std::vector<CaptureSink> sinks;
            std::vector<std::string> paths;
        };
        std::mutex captureMutex;
        std::deque<CaptureSink> pendingSinks, worldSinks;
        std::atomic<bool> worldCapturePending{false};
        std::vector<std::string> pendingShots;
        std::array<std::vector<CaptureSink>, 2> pendingStages; // before the hand, before the top layer
        void ResolveStageCapture(conduit::command_list& list, const Target& target, size_t stage);
        void CopyCapture(conduit::command_list& list, const Target& target, std::vector<CaptureSink> sinks,
                         std::vector<std::string> shots);
        std::vector<Readback> readbacks;
        struct CaptureBuffer {
            conduit::buffer_handle handle;
            uint64_t bytes;
        };
        std::vector<CaptureBuffer> capturePool;
        std::vector<uint8_t> captureSwizzle;
#ifndef __EMSCRIPTEN__
        std::future<void> screenshotWrite;
#endif
        void ClearCapturePool();
    };
}
