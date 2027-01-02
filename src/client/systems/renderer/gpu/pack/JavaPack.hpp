#pragma once
#include "client/systems/renderer/gpu/pack/PackBlockCache.hpp"
#include "client/systems/renderer/gpu/pack/PackMipPolicy.hpp"
#include "client/systems/renderer/gpu/pack/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasMipCache.hpp"
#include "client/systems/renderer/gpu/terrain/GpuChunkCull.hpp"
#include "client/systems/renderer/gpu/terrain/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/pack/PackGeometryProbe.hpp"
#include "client/systems/renderer/gpu/pack/PackVisibilityPolicy.hpp"
#include "client/systems/renderer/gpu/pack/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/pack/TextureSet.hpp"
#include "client/systems/renderer/gpu/pack/StorageBarriers.hpp"
#include <chrono>
#include <span>
#include "client/systems/javashaders/BlockStates.hpp"
#include "client/systems/javashaders/FrameTracker.hpp"
#include "client/systems/javashaders/PipelineConfig.hpp"
#include "client/systems/javashaders/ProgramSet.hpp"
#include "client/systems/javashaders/RhiBackend.hpp"
#include "client/systems/javashaders/ShaderUsage.hpp"
#include "client/systems/javashaders/UniformTable.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/gpu/terrain/ChunkMeshStore.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/pack/PackVertex.hpp"

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <initializer_list>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin::gpu {

    constexpr uint32_t kImageSlots = 16, kSsboSlots = 16;

    class JavaPack {
    public:
        const std::shared_ptr<jshader::ShaderPackInstance>& Instance() const {
            return loading.valid() ? previousInstance : instance;
        }
        bool VanillaClouds() const {
            return config.clouds != "off";
        }
        struct Config {
            std::string path;
            jshader::OptionValues options;
            std::string dimension = "world0";
            std::function<std::string(uint16_t)> blockName;
            std::function<int(uint16_t)> blockEmission;
            int shadowResolutionLimit = 0;
            int shadowInterval = 1;
            bool shadowCache = true;
        };

        struct Output {
            conduit::texture_handle color;
            conduit::format colorFormat = conduit::format::bgra8_unorm;
            conduit::texture_handle depth;
            uint32_t width = 0, height = 0;
            float scale = 1.0f;
            conduit::texture_handle lightmap;
            conduit::texture_handle sun, moon, endSky;
        };

        JavaPack(Gpu& gpu, ChunkMeshStore& meshes);
        void DrawRunList(conduit::command_list& list, const std::vector<ChunkMeshStore::Run>& runList,
                         RenderLayer layer);
        ~JavaPack();
        JavaPack(const JavaPack&) = delete;
        JavaPack& operator=(const JavaPack&) = delete;

        bool Load(const Config& config, std::string& error);
        const std::string& Name() const {
            return name;
        }
        const std::string& Error() const {
            return lastError;
        }

        bool TessellationFailed() const {
            return tessellationFailed;
        }
        bool PipelinePending() const {
            return pipelinePending;
        }

        // Takes what does not depend on the dimension. The rest loads on the workers and WarmUp finishes it.
        void LoadDimension(const Config& config, JavaPack& previous);
        void SetAtlas(const uint8_t* rgba, int tilePx, int tiles);
        bool AppendTiles(const uint8_t* rgba, int tilePx, int first, int tiles);
        void UpdateTile(int tile, const uint8_t* rgba, const uint64_t* animationKey = nullptr);
        bool HasAtlas() const {
            return static_cast<bool>(atlas);
        }

        int WarmUp();
        bool WaitingForPipelines() const;

        bool TerrainUsable();

        void GatherGeometry(const GpuChunkCull* cull = nullptr, GpuTerrain* culled = nullptr);
        bool GpuTerrainEligible() const {
            return gpuTerrainEligible;
        }
        // occlusion.culling, as in Iris. Terrain programs with side effects need every section.
        bool CaveCulling() const {
            return caveCullingEligible;
        }
        // Faces that point away are skipped only if the pack leaves them out as well.
        bool FaceCulling() const {
            return config.backFaceSolid && config.backFaceCutout;
        }
        // Whether the pack's terrain is where the camera matrices put it, and which way up its depth is.
        PackGeometry Geometry() const {
            return geometry;
        }
        uint32_t DepthWidth() const {
            return width;
        }
        uint32_t DepthHeight() const {
            return height;
        }
        bool FrustumCulling() const {
            return config.frustumCulling;
        }
        void SetViewFrustum(const Frustum& f, int radius) {
            viewFrustum = f;
            terrainCullRadius = radius;
            haveViewFrustum = true;
        }

        bool Record(conduit::command_list& list, const FrameParams& params, const Output& out);

        void Convert(const Tessellator& tess, std::vector<uint8_t>& out);
        void ClearGeometry();

        static constexpr uint32_t AttribMask();

        struct ExternalDraw {
            enum class Kind : uint8_t {
                Entity,
                EntityTranslucent,
                Eyes,
                Hand,
                HandTranslucent,
                Particle,
                ParticleTranslucent,
                Weather,
                Cracks,
                Block,
                BlockTranslucent,
                Glint,
                HandGlint,
                Clouds,
                Lightning,
                Line,
                ModMesh,
                Glowing
            };
            Kind kind = Kind::Entity;
            bool OfBlocks() const {
                return kind == Kind::Block || kind == Kind::BlockTranslucent;
            }
            std::vector<uint8_t> vertices;
            uint32_t count = 0;
            conduit::texture_handle texture;
            bool depthTest = true, depthWrite = true;
            conduit::compare_op depthOp = conduit::compare_op::less_equal;
            conduit::color_mask colorMask = conduit::color_mask::all;
            conduit::cull_mode cull = conduit::cull_mode::none;
            bool customBlend = false, premultiplied = false;
            conduit::blend_factor blendSrc = conduit::blend_factor::src_alpha;
            conduit::blend_factor blendDst = conduit::blend_factor::inv_src_alpha;
            float glintStrength = 1.0f;
            // Adjacent enchantment draws may share the already converted base geometry.
            uint32_t sourceMesh = 0;
            std::array<float, 16> sourceModel{};
            int sourceBlockLight = -1, sourceSkyLight = -1;
            size_t geometrySource = size_t(-1);
            // A mesh that gets its vertices when the frame is recorded. Until then the count is an estimate.
            std::shared_ptr<const std::vector<UiVertex>> meshVertices;
            std::shared_ptr<const std::vector<uint32_t>> meshIndices;
            std::vector<int8_t> vertexLight;
            bool blend = false, additive = false;
            float entityColor[4] = {0, 0, 0, 0};
            bool castsShadow = false;
            bool shadowOnly = false;
            bool player = false;

            int entityId = 0, blockEntityId = 0, itemId = 0;

            float alphaRef = -1.0f;

            float textureMatrix[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            bool glintBlend = false;
            conduit::buffer_handle buffer;
            // Vertex {first, count} runs to draw, ascending; empty draws [0, count).
            std::vector<std::pair<uint32_t, uint32_t>> ranges;
            bool hasOffset = false;
            float offset[3] = {0, 0, 0};
            mutable RingSlice ring;
            mutable int ringStamp = -1;
        };

        static void BuildVertices(const UiVertex* vertices, size_t vertexCount, const uint32_t* indices,
                                  size_t indexCount, const float model[16], int blockLight, int skyLight,
                                  std::vector<uint8_t>& out, const int8_t* vertexLight = nullptr,
                                  const float* faceToward = nullptr, bool noSkyLight = false);
        void QueueDraw(ExternalDraw draw) {
            queued.push_back(std::move(draw));
        }
        bool ReusePreviousGeometry(ExternalDraw& draw) const {
            if (!draw.sourceMesh || queued.empty())
                return false;
            const ExternalDraw& last = queued.back();
            if (last.glintBlend || !last.meshVertices || last.sourceMesh != draw.sourceMesh ||
                last.sourceModel != draw.sourceModel || last.sourceBlockLight != draw.sourceBlockLight ||
                last.sourceSkyLight != draw.sourceSkyLight)
                return false;
            draw.geometrySource = queued.size() - 1;
            draw.count = last.count;
            return true;
        }

        void SetFluidTiles(int water, int waterFlow, int lava, int lavaFlow) {
            fluidTiles[0] = water;
            fluidTiles[1] = waterFlow;
            fluidTiles[2] = lava;
            fluidTiles[3] = lavaFlow;
        }
        void DropQueued() {
            if (queued.empty())
                return;
            for (ExternalDraw& d : keptBlocks)
                RecycleVertices(d.vertices);
            keptBlocks.clear();
            for (ExternalDraw& d : queued) {
                if (d.OfBlocks() && d.meshVertices && !d.vertices.empty() &&
                    keptBlocks.size() < kMaxKeptBlocks)
                    keptBlocks.push_back(std::move(d));
                else
                    RecycleVertices(d.vertices);
            }
            queued.clear();
        }
        std::vector<uint8_t> TakeVertexBuffer() {
            if (spareVertices.empty())
                return {};
            std::vector<uint8_t> v = std::move(spareVertices.back());
            spareVertices.pop_back();
            return v;
        }
        bool WriteEngineDepth(conduit::command_list& list, const Output& out) {
            return engineDepthReady = DepthToEngine(list, out);
        }
        bool EngineDepthReady() const {
            return engineDepthReady;
        }

        struct WarmProgress {
            int done = 0, total = 0;
            std::string current;
        };
        WarmProgress Progress() const;
        bool ShadowsEnabled() const {
            return config.shadowEnabled && shadowDepth;
        }

        const std::string& CloudSetting() const {
            return config.clouds;
        }

    private:
        // How the first use of the alternate texture in a frame treats its old contents.
        enum class AlternateUse : uint8_t { None, Visible, Overwritten };
        struct Buffer {
            conduit::texture_handle tex[2];
            int cur = 0;
            bool used = false;
            bool asImage = false;
            bool needsAlternate = false;
            AlternateUse alternateUse = AlternateUse::None;
            std::array<float, 4> clearColor{};
            uint32_t w = 0, h = 0;
        };
        enum class Kind {
            Dummy,
            Color,
            Depth,
            ShadowDepth,
            ShadowColor,
            Noise,
            Atlas,
            Lightmap,
            Normals,
            Specular,
            Overlay,
            Custom,
            Image
        };
        struct CustomTexture {
            conduit::texture_handle texture;
            int sampler = 0;
            std::optional<conduit::texture_dim> dim;
        };
        struct SamplerBind {
            int slot = 0;
            Kind kind = Kind::Dummy;
            int index = 0;
            bool shadow = false;
            std::string name;
            const CustomTexture* custom = nullptr;
        };

        struct Image {
            jshader::CustomImage info;
            conduit::texture_handle tex;
            conduit::format format = conduit::format::unknown;
            conduit::texture_dim dim = conduit::texture_dim::tex2d;
            uint32_t w = 1, h = 1, d = 1;
            bool integer = false;
            bool clearAsTarget = false;
            int colorBuffer = -1;
        };
        struct UniformSlot {
            jshader::UniformDecl decl;
            bool known = false;
            jshader::UniformTable::RegisterBinding binding;
        };
        // Programs declare mostly the same uniforms, so each is evaluated once per frame.
        struct FrameUniform {
            jshader::UniformDecl decl;
            jshader::UniformTable::RegisterBinding binding;
            size_t values = 0;
        };
        // Neighbouring uniforms in the shared values and in the registers of a program, in floats.
        struct FrameRun {
            size_t values = 0, target = 0, count = 0;
        };
        struct Program {
            conduit::shader_handle vs, fs, tc, te, gs;
            uint32_t patchControlPoints = 0;
            int regs = 0;
            std::vector<SamplerBind> samplers;
            PackSamplerSlots<kTextureSlots> samplerSlots;
            std::vector<FrameRun> frameRuns;
            std::vector<UniformSlot> drawSlots;
            std::vector<int> attachments;
            uint32_t silentMask = 0;
            uint32_t fullOutputs = 0;
            conduit::pipeline_handle drawnPipeline;
            conduit::pipeline_handle discardPipeline;
            uint32_t discardMask = 0;
            std::shared_ptr<jshader::ProgramSource> source;
            std::vector<float> drawRegs;
            int frameStamp = -1;
            jshader::PackDrawState lastDraw;
            bool haveDraw = false;
            uint64_t uniformFrame = 0;
            uint32_t uniformChunk = 0, uniformOffset = 0;
            bool uniformReady = false;
            struct UniformLocation {
                uint32_t chunk = 0, offset = 0;
            };
            using UniformReuse = PackUniformReuse<UniformLocation>;
            std::unique_ptr<UniformReuse> uniformReuse;
            PackDrawRegisters dynamicRegisters;
            bool samplesAtlas = false;
            bool anyPerDraw = false;
            bool valid = false;
            float alphaRef = 0.0f;
            bool debugCopy = false;

            std::vector<int> imageSlots;
            bool mayUseBuffers = true;
            bool mayWriteDepth = true;
            uint32_t imageMask = 0;

            bool compute = false;
            conduit::shader_handle cs;
            conduit::pipeline_handle computePipeline;
            // The converted source and reflection tables die with Converted.
            struct Dispatch {
                uint32_t localSize[2] = {1, 1};
                uint32_t workGroups[3] = {1, 1, 1};
                float workGroupsRender[2] = {1.f, 1.f};
                bool fixedGroups = false;
            } dispatch;
            uint32_t bufferMask = ~0u;
        };
        struct Converted {
            bool ok = false;
            std::string error;
            jshader::ProgramResult transform;
            jshader::RhiProgram program;
            bool isCompute = false;
            jshader::ComputeResult computeTransform;
            jshader::RhiCompute computeProgram;
        };
        struct PipeState {
            bool compactLight = false;
            bool scene = true;
            std::array<conduit::format, 8> colors{};
            uint32_t colorCount = 0;
            conduit::format depth = conduit::format::unknown;
            bool depthTest = false, depthWrite = false;
            conduit::cull_mode cull = conduit::cull_mode::none;
            conduit::compare_op depthOp = conduit::compare_op::less_equal;
            bool blend = false;
            conduit::blend_factor src = conduit::blend_factor::one, dst = conduit::blend_factor::zero,
                                  srcA = conduit::blend_factor::one, dstA = conduit::blend_factor::zero;
            conduit::color_mask mask = conduit::color_mask::all;
            bool firstTargetOnly = false, glintFallback = false;
        };
        using PackSet = pack_detail::TextureSet<kTextureSlots>;
        struct PackSetHash {
            size_t operator()(const PackSet& s) const;
        };

        class Pool {
        public:
            void Start(int n);
            void Stop() {
                workers.reset();
            }
            void DropWaitingJobs();
            std::shared_future<std::shared_ptr<Converted>>
            Submit(std::function<std::shared_ptr<Converted>()> fn);

        private:
            struct Workers {
                ~Workers();
                void Loop();
                std::vector<std::thread> threads;
                std::deque<std::function<void()>> jobs;
                std::mutex m;
                std::condition_variable cv;
                bool quit = false;
            };
            std::unique_ptr<Workers> workers;
        };
        // The files that CreateStatic reads.
        struct StaticFiles {
            int noiseResolution = 0;
            std::string noise;
            std::vector<jshader::CustomTexture> textures;
            bool operator==(const StaticFiles&) const = default;
        };

        std::vector<std::string> ExtraFeatures() const;

        void ScanUsage();
        void CreateStatic();
        bool CreateLayouts();
        bool CreateTargets(uint32_t w, uint32_t h);
        uint32_t ColorMipCount(size_t index) const;
        bool CreateColorTexture(size_t index, int slot);
        conduit::texture_handle ColorTexture(size_t index);
        std::array<bool, jshader::kMaxColorTex> ColorBuffersInUse() const;
        void DestroyTargets();
        void DestroyPrograms();
        void DestroyStatic();
        void ReleaseAll();
        conduit::texture_handle MakeTexture(uint32_t w, uint32_t h, conduit::format format,
                                            conduit::texture_usage usage, const char* name,
                                            uint32_t mips = 1);
        conduit::sampler_handle SamplerFor(int id);
        void BuildBlockMap();
        PackBlock ResolveBlock(uint16_t palette);

        int PackEntityId(const std::string& bedrockType);
        int PackItemId(const std::string& bedrockItem);
        int PackBlockIdByName(const std::string& bedrockName);

    public:
        int EntityIdFor(const std::string& bedrockType) {
            return PackEntityId(bedrockType);
        }
        int ItemIdFor(const std::string& bedrockItem) {
            return PackItemId(bedrockItem);
        }
        int BlockIdFor(const std::string& bedrockName) {
            return PackBlockIdByName(bedrockName);
        }

    private:
        std::string KeyFor(const std::string& name, bool toBackbuffer) const;
        Program* GetProgram(const std::string& name, bool toBackbuffer,
                            const jshader::ExpandedSource* vs = nullptr,
                            const jshader::ExpandedSource* fs = nullptr,
                            conduit::format backFormat = conduit::format::unknown,
                            const std::string& alpha = {});

        const std::string& AlphaFor(const std::string& progName, float defaultRef) const;
        std::string ComputeAlpha(const std::string& progName, float defaultRef) const;
        mutable std::unordered_map<std::string, std::map<float, std::string>> alphaCache;
        const jshader::ProgramConfig* BlendConfigFor(const std::string& progName) const;
        Program* Finish(const std::string& key, const std::string& name, const Converted& c,
                        std::shared_ptr<jshader::ProgramSource> source);
        SamplerBind ResolveSampler(const jshader::RhiSampler& s);
        std::vector<SamplerBind> ResolveAll(const std::string& progName,
                                            const std::vector<jshader::RhiSampler>& samplerList);
        int ChooseSampler(const SamplerBind& s, const jshader::ProgramSource* source = nullptr) const;
        std::string MergeHlslSamplers(const std::string& src, const std::vector<SamplerBind>& binds,
                                      const jshader::ProgramSource* source) const;
        conduit::pipeline_handle PipelineFor(Program& p, const PipeState& state);
        void RequestPassPipelines(const Output& out);
        bool passPipelinesRequested = false;
        void AddFrameUniform(Program& p, const jshader::UniformDecl& decl);
        void EvaluateFrameUniforms();
        void FillDrawUniforms(Program& p, const jshader::PackDrawState& draw);
        bool BindUniforms(conduit::command_list& list, Program& p, const jshader::PackDrawState& draw,
                          bool bind = true);
        enum class DepthSampling { Pack, BaseOnly };
        conduit::bind_group_handle Textures(conduit::command_list& list, Program& p,
                                            const std::vector<conduit::texture_handle>& attached,
                                            conduit::texture_handle readOnlyDepth = {},
                                            DepthSampling depthSampling = DepthSampling::Pack);
        conduit::bind_group_handle GroupFor(const PackSet& set);

        bool CreateStorage();
        void ClearImages(conduit::command_list& list, bool all);
        conduit::bind_group_handle ImageGroup(uint32_t mask);
        void BindStorage(conduit::command_list& list, const Program& p);
        void StorageBarrier(conduit::command_list& list, const Program& p);
        Program* GetCompute(const std::string& name, size_t index);
        Program* FinishCompute(const std::string& key, const std::string& name, const Converted& c);

        bool RunCompute(conduit::command_list& list, const std::string& name, uint32_t renderW,
                        uint32_t renderH);
        void FillProgramResources(Program& p, const std::string& name,
                                  const std::vector<jshader::RhiSampler>& samplerList,
                                  const std::vector<std::string>& imageNames,
                                  const std::vector<jshader::UniformDecl>& uniforms, int regs,
                                  jshader::ComputeBindings bindings = {});

        void BuildFrame(const FrameParams& params, const Output& out);
        static size_t BuildTriangles(const UiVertex* vertices, size_t vertexCount, const uint32_t* indices,
                                     size_t indexCount, const float model[16], int blockLight, int skyLight,
                                     uint8_t* out, const int8_t* vertexLight, const float* faceToward,
                                     bool noSkyLight);
        void BuildQueuedVertices(ThreadPool* workers);
        bool TakeKeptVertices(ExternalDraw& draw);
        void RecycleVertices(std::vector<uint8_t>& vertices) {
            if (!vertices.capacity() || spareVertices.size() >= 1024)
                return;
            vertices.clear();
            spareVertices.push_back(std::move(vertices));
        }
        void GatherShadowGeometry(float camX, float camZ);
        jshader::PackDrawState TerrainDraw() const;
        bool SceneAttachments(const Program& program, bool shadow,
                              std::vector<conduit::texture_handle>& colors, const char* name);
        enum class DepthAccess { Writable, ReadOnly, Overwrite };
        void BeginPass(conduit::command_list& list, const std::vector<conduit::texture_handle>& colors,
                       conduit::texture_handle depth, uint32_t w, uint32_t h, const char* name,
                       uint32_t discardMask = 0, DepthAccess access = DepthAccess::Writable);
        void ClearNow(conduit::command_list& list, std::span<const PackClear> clears);
        void DeferClear(const PackClear& clear);
        void SettleClear(conduit::command_list& list, conduit::texture_handle texture);
        // Scene draws leave their pass open. Every other command ends it first.
        void FinishPass(conduit::command_list& list);
        bool RunPass(conduit::command_list& list, const std::string& name, bool toBackbuffer,
                     const Output& out);
        bool RunChain(conduit::command_list& list, const char* base);
        void FlipBuffer(size_t index);
        bool GeneratePackMips(conduit::command_list& list, conduit::texture_handle tex);
        bool GenerateMipSet(conduit::command_list& list, std::span<const conduit::texture_handle> inputs);
        bool PreparePassMips(conduit::command_list& list, const jshader::ProgramSource* source);
        void ClearBuffers(conduit::command_list& list, const FrameParams& params);
        void DrawShadows(conduit::command_list& list);
        std::set<std::string> UsageProgramNames() const;
        jshader::ShaderUsage CollectUsage();
        void ApplyUsage(const jshader::ShaderUsage& usage);
        void CreateImplicitImages();
        conduit::texture_handle UploadStaticTexture(const char* name, uint32_t w, uint32_t h,
                                                    const uint8_t* rgba);
        conduit::texture_handle LoadPackTexture(const std::string& file);
        conduit::texture_handle LoadRawTexture(const jshader::CustomTexture& ct, conduit::texture_dim& dim);
        int SamplerForPackTexture(const std::string& file);
        bool Fail(std::string& error, std::string message);
        void UseWorld(const Config& cfg);
        bool OpenInstance(const Config& cfg, std::string& error);
        // Reads the pack without touching the graphics card.
        bool ReadPack(const Config& cfg, std::string& error);
        bool FinishLoading();
        void ResetShadowState(const Config& cfg);
        void RegisterConfiguredImages();
        bool EnsurePlaceholderImage(const std::string& name, const std::string& type,
                                    const std::string& format);
        void PlaceholdersForUndeclaredImages(const std::string& text);
        void DrawSky(conduit::command_list& list);
        bool PrepareFrame(const FrameParams& params, const Output& out);
        bool SetupProgramsCompiled();
        bool RunSetupOnce(conduit::command_list& list);
        bool RecordScene(conduit::command_list& list, const Output& out);
        bool CopyColorToOutput(conduit::command_list& list, const Output& out, const char* debugTex);
        void DrawEndSky(conduit::command_list& list, const float* rotation);
        void DrawOverworldSky(conduit::command_list& list, const float* rotation);
        void EnsureStarBuffer();
        struct SkyLayer {
            const char* program;
            int stage;
            const float* modelView;
            conduit::texture_handle texture;
            bool additive = false;
            const float* colorModulator = nullptr;
        };
        void DrawSkyMesh(conduit::command_list& list, const PackMesh& mesh, const SkyLayer& layer);
        void DrawSkyObjects(conduit::command_list& list, const char* program, int stage,
                            conduit::buffer_handle vb, uint32_t first, uint32_t count,
                            conduit::buffer_handle ring, uint64_t ringOffset, const float* modelView,
                            conduit::texture_handle texture, bool additive,
                            const float* colorModulator = nullptr);
        void DrawTranslucent(conduit::command_list& list);
        void DrawTerrain(conduit::command_list& list);
        bool DrawLayers(conduit::command_list& list, const char* program,
                        std::initializer_list<RenderLayer> layers, bool translucent, bool shadow, int stage,
                        float alphaRef);
        bool DepthToEngine(conduit::command_list& list, const Output& out);
        bool engineDepthReady = false;
        struct AttachmentCopy {
            conduit::texture_handle source, destination;
        };
        void CopyAttachments(conduit::command_list& list, std::span<const AttachmentCopy> copies);
        void CopyAttachment(conduit::command_list& list, conduit::texture_handle src,
                            conduit::texture_handle dst);

        Gpu& gpu;
        ChunkMeshStore& meshes;
        std::shared_ptr<jshader::ShaderPackInstance> instance, previousInstance;
        jshader::PipelineConfig config;
        int shadowResPatch = 0;
        int prepassState = -1;
        conduit::shader_handle fragmentOverride;
        bool DepthPrepass(conduit::command_list& list, Program& p, const jshader::PackDrawState& draw,
                          conduit::bind_group_handle textures, conduit::texture_handle depthTarget,
                          uint32_t w, uint32_t h);
        Frustum viewFrustum{};
        bool haveViewFrustum = false;
        size_t shadowCulled = 0, shadowKeptChunks = 0;
        std::vector<conduit::texture_handle> staticTextures;
        bool sharedDepthSnapshot = false;
        bool depthTexUsed[3] = {true, true, true};
        int shadowInterval = 1;
        int shadowSkipState = -1;
        bool shadowReuse = false;
        bool shadowProgrammable = false;
        bool shadowCacheOn = true, shadowPartial = false, shadowCacheValid = false;
        uint64_t shadowCacheGeneration = 0;
        int shadowCacheAge = 0;
        conduit::texture_handle shadowCacheDepth, shadowCacheColor[2];
        bool EnsureShadowCache();
        jshader::UniformTable table;
        jshader::FrameTracker tracker;
        jshader::CustomUniforms custom;
        jshader::FrameState frameState;
        std::vector<FrameUniform> frameUniforms;
        std::vector<float> frameUniformValues;
        size_t frameUniformsReady = 0;
        std::string name;
        std::string lastError;
        bool tessellationFailed = false;
        std::string path;
        std::function<std::string(uint16_t)> blockName;
        std::function<int(uint16_t)> blockEmission;
        jshader::BlockIdMatcher blockMatcher;
        std::unordered_map<std::string, int> entityIdMap, itemIdMap, entityIdCache, itemIdCache, blockIdCache;
        int fluidIds[2] = {-1, -1};
        PackBlockCache paletteMap;

        Pool pool;
        std::unordered_map<std::string, std::shared_future<std::shared_ptr<Converted>>> pending;
        std::shared_future<std::shared_ptr<Converted>> loading;
        StaticFiles staticFiles;
        bool handedOver = false;
        std::unordered_map<std::string, std::unique_ptr<Program>> programs;
        std::set<std::string> loggedMissing;
        struct PipeKey {
            const void* program = nullptr;
            std::array<uint8_t, 24> bytes{};
            bool operator==(const PipeKey&) const = default;
        };
        struct PipeKeyHash {
            size_t operator()(const PipeKey& k) const {
                uint64_t h = 1469598103934665603ull ^ reinterpret_cast<uintptr_t>(k.program);
                for (uint8_t c : k.bytes)
                    h = (h ^ c) * 1099511628211ull;
                return static_cast<size_t>(h);
            }
        };
        std::unordered_map<PipeKey, conduit::pipeline_handle, PipeKeyHash> pipelines;
        PackRecent<PipeKey, conduit::pipeline_handle> recentPipelines;
        std::unordered_map<PackSet, conduit::bind_group_handle, PackSetHash> groups;
        PackRecent<pack_detail::TextureSetRef<PackSet>, conduit::bind_group_handle> recentGroups;

        conduit::bind_layout_handle textureLayout, imageLayout, bufferLayout;
        std::vector<Image> images;
        std::map<std::string, int> imageSlotOf, imageSamplerOf;
        conduit::texture_handle dummyStorage;
        std::array<conduit::buffer_handle, 16> ssbo{};
        conduit::buffer_handle dummySsbo, zeroBuffer;
        uint64_t zeroBytes = 0;
        bool storageFresh = true, storageInitialized = false;
        conduit::bind_group_handle bufferGroup;
        std::unordered_map<uint32_t, conduit::bind_group_handle> imageGroups;
        bool setupDone = false;
        bool frameIncomplete = false;
        bool pipelinePending = false;
        bool resetPackHistory = false;
        std::vector<ExternalDraw> queued;
        // A whole draw, or a part of its triangles that knows its place in the vertices.
        struct VertexJob {
            ExternalDraw* draw = nullptr;
            size_t first = 0, count = 0;
        };
        std::vector<VertexJob> vertexJobs;
        std::array<std::vector<size_t>, static_cast<size_t>(ExternalDraw::Kind::Glowing) + 1> externalByKind;
        std::vector<std::vector<uint8_t>> spareVertices;
        // The batches of block entities of the last frame, one for each texture.
        static constexpr size_t kMaxKeptBlocks = 64;
        std::vector<ExternalDraw> keptBlocks;

        std::array<std::atomic<int>, 4> fluidTiles{-1, -1, -1, -1};
        void DrawExternal(conduit::command_list& list, std::initializer_list<ExternalDraw::Kind> kinds,
                          bool shadowPass);
        conduit::pipeline_layout_handle pipelineLayout;
        std::array<conduit::sampler_handle, 16> samplers{};
        conduit::buffer_handle quad;
        conduit::buffer_handle skyStatic;
        uint32_t starVertexCount = 0;
        PackMesh skyDome;
        conduit::texture_handle textureOverride, skySunTex, skyMoonTex, skyEndTex;

        bool noSkyLight = false, separateAo = false, oldLighting = false;
        bool overrideRepeat = false;
        bool resolvingFullscreen = false;
        PackMipValidity mipValidity;
        PackPendingClears pendingClears;
        pack_detail::PendingImageWrites<kImageSlots> pendingImageWrites;
        uint32_t statPasses = 0, statCopies = 0;
        static constexpr uint32_t kTimerMarks = 96;
        struct GpuTiming {
            bool on = false;
            conduit::query_set_handle queries;
            std::vector<conduit::buffer_handle> readback;
            std::vector<std::vector<std::string>> names;
            uint32_t slot = 0;
            std::map<std::string, double> sum;
            int frames = 0;
            double cpuMs = 0;
            std::map<std::string, double> cpuSum;
            std::chrono::steady_clock::time_point cpuLast;
        } timing;
        void GpuTimesBegin(conduit::command_list& list);
        void GpuMark(conduit::command_list& list, const std::string& name);
        void GpuTimesEnd(conduit::command_list& list);
        static bool IsFullscreenPass(const std::string& progName);

        std::array<Buffer, jshader::kMaxColorTex> bufs;
        conduit::texture_handle depth[3];
        conduit::texture_handle shadowDepth;
        conduit::texture_handle shadowDepthNoTranslucents;
        bool shadowCleared = false;
        bool resolvingWaterShadow = false;

        struct Feedback {
            conduit::texture_handle tex, source;
            uint64_t serial = 0;
            uint32_t width = 0, height = 0;
            conduit::format format = conduit::format::unknown;
            uint32_t mips = 1;
            bool canClear = false;
        };
        std::vector<Feedback> feedback;
        uint64_t passSerial = 1;
        std::optional<conduit::rendering_desc> openPass;
        conduit::texture_handle FeedbackCopy(conduit::command_list& list, conduit::texture_handle src);
        mutable std::mutex progressMutex;
        WarmProgress warmProgress;
        conduit::texture_handle shadowColor[2];
        conduit::texture_handle shadowColorAlt[2];
        bool shadowColorFlipped[2] = {};
        bool shadowCompositeTargets = false;
        bool shadowColorUsed[2] = {false, false};
        bool shadowUsed = false;
        bool shadowTex1Used = false;
        bool shadowReadsHistory = true;
        bool sharedShadowSnapshot = false;
        conduit::texture_handle white, flatNormal, blackTex, noise;
        std::map<std::string, CustomTexture> customTextures;
        std::map<std::string, std::string> customTypedKeys;
        std::set<std::string> customAtlasKeys;
        std::string resolvingProgram;
        int noiseSampler = 2;
        std::string resolvingStage;
        std::map<std::string, std::array<bool, jshader::kMaxColorTex>> stageTextureOverridesRetired;
        std::vector<conduit::texture_handle> owned;
        uint32_t width = 0, height = 0;
        int frameStamp = 0;
        uint32_t completedFrames = 0;

        conduit::texture_handle atlas;
        // Java's alpha-weighted filter differs from the native terrain filter.
        AnimatedMipCache animationMips{8u << 20};
        std::mutex atlasLayoutMutex;
        int atlasTilePx = 16, atlasTiles = 0, gridCols = 1, gridRows = 1, atlasWidth = 0, atlasLevels = 1;
        int atlasCapacity = 0;

        float shadowView[16] = {}, shadowProjection[16] = {}, shadowDrawView[16] = {};
        float handProjection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        FrameParams frame{};
        conduit::texture_handle lightmapTex;
        bool gpuTerrainEligible = false, caveCullingEligible = false;
        const GpuChunkCull* terrainCull = nullptr;
        GpuTerrain* gpuTerrain = nullptr;
        bool lateTerrain = false;
        std::vector<GpuTerrain::Draw> gpuDraws;
        PackGeometry geometry = PackGeometry::Unknown;
        conduit::texture_handle probeDepth;
        conduit::buffer_handle probeReadback;
        glm::mat4 probeProjection{1.0f};
        uint64_t probeFrame = 0;
        int probeAttempts = 0;
        void ProbeGeometry(conduit::command_list& list, Program& p, const jshader::PackDrawState& draw,
                           conduit::bind_group_handle textures);
        void ReadGeometryProbe();
        void ReleaseGeometryProbe();
        int terrainCullRadius = 0;
        bool PrepareGpuRuns(RenderLayer layer);
        void DrawGpuRuns(conduit::command_list& list, RenderLayer layer);
        std::array<std::vector<ChunkMeshStore::Run>, kRenderLayerCount> layerRuns;
        std::array<std::vector<ChunkMeshStore::Run>, kRenderLayerCount> shadowRuns, previousShadowRuns;
        std::optional<PackShadowSelection> shadowRunCache;
        struct ShadowColumn {
            int page, cx, cz, size;
            float minY, maxY;
            // Alive while columnEpoch matches the mesh epoch.
            const ChunkMeshStore::Chunk* mesh;
        };
        std::vector<ShadowColumn> shadowColumns;
        uint64_t columnEpoch = 0;
        float columnX = 0, columnZ = 0, columnReach = -1;
        struct CachedIndirectRuns {
            uint64_t frame = ~0ull;
            uint64_t runRevision = 0;
            uint32_t instances = 0;
            RingSlice slice;
            std::vector<PackPageSpan> spans;
            size_t commandCount = 0;
            void ResetSlice() {
                frame = ~0ull;
                slice = {};
            }
            void ResetPlan() {
                spans.clear();
                commandCount = 0;
            }
            void Reset() {
                ResetSlice();
                ResetPlan();
                runRevision = 0;
            }
        };
        std::array<CachedIndirectRuns, kRenderLayerCount> layerIndirect, shadowIndirect;
        bool trace = false;
    };

    constexpr uint32_t JavaPack::AttribMask() {
        return jshader::AttribBit(jshader::kAttribPosition) | jshader::AttribBit(jshader::kAttribColor0) |
               jshader::AttribBit(jshader::kAttribTexCoord0) | jshader::AttribBit(jshader::kAttribTexCoord5) |
               jshader::AttribBit(jshader::kAttribNormal) | jshader::AttribBit(jshader::kAttribTexCoord2) |
               jshader::AttribBit(jshader::kAttribTexCoord3) | jshader::AttribBit(jshader::kAttribTexCoord4) |
               jshader::AttribBit(jshader::kAttribTangent);
    }
}
