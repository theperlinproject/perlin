#pragma once
#include <functional>
#include "render/UiPrimitives.hpp"
#include "client/systems/gfx/AtlasGrid.hpp"
#include "client/systems/gfx/QuadIndices.hpp"
#include "client/systems/gfx/RenderStates.hpp"
#include "client/systems/gfx/RenderSurface.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/gfx/SkyGeometry.hpp"
#include "client/systems/gfx/SkinVertex.hpp"
#include "client/systems/bindings/UiArea.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <span>
#include <vector>

namespace perlin {
    namespace ui {
        struct CursorLayers;
    }
    namespace rayvolume {
        struct Changes;
    }
    class Tessellator;
    class ThreadPool;
    struct Options;

    struct SkyFrame {
        bool enabled = false;
        float skyColor[3] = {};
        float sunAngle = 0.0f;
        float moonAngle = 0.0f;
        float starAngle = 0.0f;
        float rainBrightness = 1.0f;
        float starBrightness = 0.0f;
        float sunrise[4] = {};
        float sunTint[3] = {1, 1, 1}, moonTint[3] = {1, 1, 1};
        float sunScale = 1.0f, moonScale = 1.0f;
        // The colour of the horizon where it differs from that of the fog.
        bool ownHorizon = false;
        float horizon[3] = {};
        int moonPhase = 0;
        bool darkDisc = false;
        struct CustomLayer {
            int texture = 0;
            bool cubemap = false;
            uint8_t blend = 1;
            float brightness = 1.0f;
            float rotation[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        };
        bool endSky = false;
        int sunTexture = -1, moonTexture = -1;
        uint8_t sunBlend = 1, moonBlend = 1;
        static constexpr int kMaxCustomLayers = 16;
        CustomLayer custom[kMaxCustomLayers];
        int customCount = 0;
    };

    struct CloudDraw {
        bool enabled = false;
        bool fancy = true;
        int rangeChunks = 128;
        float color[4] = {};
        float height = 192.33f;
        double gameTicks = 0.0;
        bool bedrock = false;
        float thickness = 1.0f;
    };

    struct NativeHandleInfo {
        std::string api, adapter;
        uint64_t window = 0, display = 0, device = 0;
    };

    struct MeshSphere {
        float centre[3] = {};
        float radius = -1.0f;
    };

    enum class DrawMaterial : uint8_t { Auto, Entity, Particle, Weather, Cracks, Nametag };

    // How a whole layer of the interface is put on the picture. GUI and top layers only.
    struct UiEffect {
        enum class Kind : uint8_t { Alpha, Add, Invert, Multiply, Screen, Difference, Replace, Blur };
        Kind kind = Kind::Alpha;
        float clip[4] = {-1e5f, -1e5f, 1e5f, 1e5f}; // left, top, right, bottom in framebuffer pixels
        float corner = 0;
        // Blur draws what lies below; the vertex colour is laid over it.
        float strength = 0, saturation = 1;
    };

    struct UiDraw {
        DrawMaterial material = DrawMaterial::Auto;
        bool colorMask = false;
        uint32_t mesh = 0;
        uint32_t texture = 0;
        float model[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        bool scissor = false;
        int scissorRect[4] = {0, 0, 0, 0};
        bool premultiplied = true;
        float alphaCutoff = 0.0f;
        bool depth = false;
        bool depthWrite = true;
        uint8_t blend = 0;
        bool customBlend = false;
        BlendFactor blendSrc = BlendFactor::SrcAlpha;
        BlendFactor blendDst = BlendFactor::InvSrcAlpha;
        DepthFunc depthFunc = DepthFunc::LessEqual;
        CullMode cull = CullMode::None;
        bool colorWrite = true;
        bool alphaWrite = true;
        bool alphaToCoverage = false;
        float overlay[4] = {0, 0, 0, 0};
        float overlayLight[4] = {0, 0, 0, 0};
        uint8_t emissive = 0;
        uint32_t glintTexture = 0;
        float glintMatrix[4] = {1, 0, 0, 1};
        float glintOffset[2] = {0, 0};
        float glintStrength = 1.0f;
        bool armorGlint = false;
        bool shadowOnly = false;
        bool player = false;
        bool packOpaqueHand = false;
        const char* entityType = nullptr;
        const char* itemName = nullptr;
        const char* blockEntity = nullptr;
        int8_t blockLight = -1, skyLight = -1;
        const int8_t* vertexLight = nullptr;
        enum class PackKind : uint8_t {
            Auto,
            Clouds,
            Lightning,
            BeaconBeam,
            Line,
            Glowing,
            BlockText,
            ModMesh
        };
        PackKind packKind = PackKind::Auto;
        uint32_t firstIndex = 0, indexCount = 0; // GUI/Top: zero count means entire mesh
        float nametagOpacity = 1.0f;
        // Fades a whole draw of the interface.
        float opacity = 1.0f;
        bool particleBasis = false;
        bool particleBillboards = false;
        const UiEffect* effect = nullptr; // read while the draw is submitted
        bool wholeScreen = false;         // keeps its place when the interface leaves the edges free
    };

    struct FrameParams {
        float viewProjection[16];
        float skyViewProjection[16];
        float relativeView[16]{};
        float relativeViewProjection[16]{};
        bool hasRelativeViewProjection = false;
        bool measureFrameStages = false;
        ThreadPool* frameWorkers = nullptr;
        float cameraPosition[3];
        // What the floats above lose of the real position.
        float cameraRest[3]{};
        // Add to camera-relative geometry to get a position relative to the player.
        float relativeEyePosition[3]{};
        double CameraAxis(int axis) const {
            return static_cast<double>(cameraPosition[axis]) + cameraRest[axis];
        }
        float fogColor[4];
        float environmentalFogStart;
        float environmentalFogEnd;
        float renderDistanceFogStart;
        float renderDistanceFogEnd;
        float skyFogEnd;
        float cloudFogEnd;
        // The effects that take the player's sight, from 0 to 1.
        float blindness = 0.0f, darkness = 0.0f, darknessPulse = 0.0f;
        bool rgss = false;
        int antiAliasing = 0;
        SkyFrame sky;
        CloudDraw cloud;
        float timeSeconds;
        float motionBlur = 0.0f;
        float bloom = 0.0f;
        float glintSpeed = 1.0f, glintStrength = 1.0f;
        float glintScale = 1.0f;
        bool glintApplyItems = true;
        bool glintApplyArmor = true;
        float glintColor[4] = {1.0f, 1.0f, 1.0f, 0.0f};
        // In place of glintColor in the UI and on armor. No alpha means there is none.
        float glintUiColor[4] = {}, glintArmorColor[4] = {};
        uint32_t glintTexture = 0; // 0 keeps the texture of the game
        int shadowQuality = 2;
        int shadowDistance = 0;
        bool shadowEntities = true;
        int cameraMedium = 0;
        float waterSurfaceAbove = 0.0f;
        float menuBlur = 0.0f;
        struct ModPost {
            bool enabled = false;
            float brightness = 0, contrast = 1, saturation = 1, gamma = 1;
            float tint[3] = {0, 0, 0};
            float tintStrength = 0, vignette = 0, vignetteRadius = .75f, blur = 0, grayscale = 0, invert = 0;
        } modPost;
        // The colour grade of plugins over the world, the hand or the whole picture.
        struct ModGrade {
            bool enabled = false, hand = true, ui = false;
            float hue = 0, saturation = 1, brightness = 1, contrast = 1, gamma = 1, temperature = 0;
            float tint[3] = {1, 1, 1};
            float vignette = 0, softness = 0.5f, vignetteColor[3] = {};
            float sharpen = 0, grain = 0, chromatic = 0, pixelate = 0;
        } modGrade;
        // Fog of plugins on the ground. Its top is measured from the eye.
        bool groundFog = false;
        float groundFogTop = 0.0f;
        float renderScale = 1.0f;
        int upscaler = 0; // off, bicubic, FSR1, temporal, bilinear (0..4)
        float view[16];
        float projection[16];
        int frameGen = 1;
        bool frameGenRequested = false;
        bool teleported = false;
        // Prepare this frame without presenting it: the window keeps its last picture.
        bool holdPicture = false;
        float upscaleSharpness = 0.0f;
        bool crosshair = false;
        int guiScale = 0;
        float screenTint[4];
        float portalTile = -1.0f;
        float portalOverlay = 0.0f;
        uint32_t frameIndex;
        int worldDay = -1, worldTick = -1;
        int eyeSkyLight = 15, eyeBlockLight = 0;
        bool fullbright = false;
        int renderDistance = 8;
        char biome[48] = "minecraft:plains";
        float thunder = 0.0f;
        int biomePrecipitation = -1;
        float biomeTemperature = 0.8f, biomeDownfall = 0.4f;
        float cameraNear = 0.05f, cameraFar = 1024.0f;
        float handProjection[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        int dynMode = 0;
        int dynCount = 0;
        float dynLights[8][4] = {};
        // Red, green, blue, and what a light loses for each block.
        float dynColors[8][4] = {};
        bool dynColored = false;
        float packSettings[36] = {};
        float heldLight = 0.0f;
        float playerHealth = 20.0f, playerMaxHealth = 20.0f, playerFood = 20.0f, playerAir = 300.0f,
              playerMaxAir = 300.0f;
        int playerArmor = 0;
        bool spectatorInsideBlock = false;
        bool playerSpectator = false, playerBurning = false, playerSneaking = false, playerSprinting = false,
             playerOnGround = true, playerElytra = false, playerRiding = false, playerFeetInWater = false,
             playerSwimming = false, firstPerson = true;
        float playerLook[3] = {0, 0, -1};
        float playerVelocity[3] = {};
        float waterTile = -1.0f;
        float lavaTile = -1.0f;
        float lavaFlowTile = -1.0f;
        float waterFlowTile = -1.0f;
        uint8_t lightmap[kLightmapBytes];
    };

    namespace jshader {
        class ShaderPackInstance;
    }

    struct JavaPackOption {
        std::string name, label, comment, group;
        bool toggle = false;
        std::string current;
        std::vector<std::string> values;
    };

    class RenderContext {
    public:
        virtual ~RenderContext() = default;

        virtual bool Initialize(RenderSurface& surface, const Options& options) = 0;
        virtual void Shutdown() = 0;
        virtual void SavePipelineCache() {}
        virtual bool ReloadShaders() {
            return false;
        }
        virtual bool SetJavaShaderPack(const std::string&, const std::map<std::string, std::string>&,
                                       std::string& error) {
            error = "Java shader packs are not supported by this renderer";
            return false;
        }
        virtual void ClearJavaShaderPack() {}
        // Shader switches without flicker: the renderer keeps showing the last world image (with
        // the live hand and HUD on top) until the new shaders draw. BeginShaderSwitch() asks the
        // next frame to snapshot the world; apply the switch once ShaderSwitchCaptured(), then call
        // ShaderSwitchApplied(). EndShaderSwitch() resumes live world output.
        virtual bool BeginShaderSwitch() {
            return false;
        }
        virtual bool ShaderSwitchCaptured() const {
            return true;
        }
        virtual void ShaderSwitchApplied(bool expectJavaPack) {
            (void)expectJavaPack;
        }
        virtual bool ShaderSwitchHolding() const {
            return false;
        }
        // Whether the shaders the switch selected are drawing complete frames.
        virtual bool ShaderSwitchRendererReady() const {
            return true;
        }
        virtual void EndShaderSwitch() {}
        // Whether some draws are skipped because their pipelines are still compiling.
        virtual bool PipelinesPending() const {
            return false;
        }
        virtual bool JavaShaderPackActive() const {
            return false;
        }
        virtual bool JavaPackDrawing() const {
            return false;
        }
        virtual bool SupportsModPostEffect() const {
            return false;
        }
        struct JavaPackLoad {
            bool active = false;
            int done = 0, total = 0;
            std::string current;
        };
        virtual JavaPackLoad JavaShaderPackLoad() const {
            return {};
        }
        virtual std::vector<JavaPackOption> JavaShaderPackOptions() const {
            return {};
        }
        virtual std::shared_ptr<jshader::ShaderPackInstance> JavaShaderPackInstance() const {
            return {};
        }
        virtual std::string JavaShaderPackError() const {
            return {};
        }
        virtual void SetJavaShaderPackDimension(const std::string&) {}
        virtual void SetBlockNameLookup(std::function<std::string(uint16_t)>) {}
        virtual void SetBlockEmissionLookup(std::function<int(uint16_t)>) {}
        virtual bool WantsRayVolume() const {
            return false;
        }
        virtual void SetRayMaterials(uint64_t, int, std::span<const uint8_t>) {}
        virtual void SetRayVolume(const std::array<int, 3>&, uint64_t, std::span<const uint8_t>,
                                  const rayvolume::Changes* = nullptr) {}
        virtual bool PackShadowsActive() const {
            return false;
        }
        virtual void SetVsync(bool) {}
        virtual bool RequestRendererSwitch(const std::string&) {
            return false;
        }
        virtual bool RendererSwitchPending() const {
            return false;
        }
        virtual std::string ActiveRendererId() const {
            return {};
        }
        virtual bool GpuMemoryUsage(uint64_t& dedicated, uint64_t& shared) {
            (void)dedicated;
            (void)shared;
            return false;
        }
        virtual std::string RendererName() const {
            return {};
        }
        virtual std::string ShaderStatus() const {
            return {};
        }
        virtual std::string GpuVendor() const {
            return {};
        }
        virtual std::string GpuDescription() const {
            return {};
        }

        virtual bool FrameSlotReady() {
            return true;
        }
        virtual void WaitForInputSlot() {}
        virtual void BeginFrame(const FrameParams& params) = 0;
        virtual void SetReplayEditorPreview(int, int, int, int) {}
        // True if a complete frame was submitted.
        virtual bool EndFrame() = 0;
        virtual double LastGpuMs() const {
            return -1.0;
        }
        // The average of the few frames that were timed for the log, negative when there was none.
        virtual double TakeLogGpuMs() {
            return -1.0;
        }
        virtual double TakeGeneratedGpuMs(bool = false) {
            return -1.0;
        }
        struct GpuWork {
            uint64_t terrainVertexBytes = 0, terrainIndexBytes = 0, packedVertexBytes = 0;
            bool gpuCull = false, occlusion = false, reusedCull = false, asyncCull = false, safeMode = false;
            bool localIndices = false, lateSky = false, bloomMasked = false;
            uint32_t hizDispatches = 0;
            bool nearFirst = false;
            uint32_t parallelDrawPasses = 0;
            uint64_t parallelDrawCommands = 0;
            double deviceBeginMs = 0, imageAcquireMs = 0;
            double beginAcquireMs = 0, selectionMs = 0, submitMs = 0, presentMs = 0;
            bool replayedTerrain = false, pairedHiz = false;
        };
        virtual GpuWork LastGpuWork() const {
            return {};
        }
        // Totals since the graphics device was made. What a backend cannot tell stays 0.
        struct DriverWork {
            uint64_t draws = 0, submits = 0, pipelineBinds = 0, groupBinds = 0;
            uint64_t threadNs = 0, presentNs = 0; // of the thread that runs the driver
            uint64_t gpuNs = 0, gpuFrames = 0;
            uint64_t bufferBytes = 0, textureBytes = 0; // right now
        };
        virtual DriverWork TotalDriverWork() const {
            return {};
        }
        // phase: how far past the last real frame this one is shown, in real-frame cycles (index/total when unknown)
        virtual bool PresentGenerated(int, int, double) {
            return false;
        }
        virtual bool CanGenerateFrames() const {
            return false;
        }
        virtual bool CanPresentGenerated() const {
            return false;
        }
        virtual bool GeneratedFrameSlotReady() {
            return true;
        }
        virtual void RequestScreenshot(const std::string& path) = 0;
        using CaptureSink = std::function<void(uint32_t width, uint32_t height, uint32_t pitch,
                                               const uint8_t* bgra, bool flipY)>;
        virtual void SetForcedSize(int, int) {}
        virtual bool SetExportTarget(bool) {
            return false;
        }
        virtual bool QueryNativeHandles(NativeHandleInfo&) const {
            return false;
        }
        virtual void RequestFrameCapture(CaptureSink) {}
        // The same before the frame is complete: without the hand and HUD, or without what is drawn on top.
        virtual void RequestStageCapture(CaptureSink, [[maybe_unused]] bool withHud) {}
        // Capture the resolved world before the hand, GUI and mod overlays.
        virtual void RequestWorldCapture(CaptureSink) {}

        virtual void UploadCrosshair(const Texture& image) = 0;
        virtual void DrawHudCursor(const ui::CursorLayers& layers) = 0;
        virtual void UploadSkyTextures(const Texture& sun, const Texture& moon, const Texture& clouds) = 0;
        virtual void UploadEndSkyTexture(const Texture&) {}
        // Frees the old custom sky. A texture that is not uploaded yet is not drawn.
        virtual void ResizeCustomSky(size_t) {}
        // The levels are the texture and its halves.
        virtual void UploadCustomSkyTexture(size_t, const std::vector<Texture>&) {}

        virtual void UploadAtlas(const uint8_t* rgba, int tilePx, int tiles) = 0;

        virtual void UploadAtlasPrefix(const uint8_t* rgba, int tilePx, int count, int) {
            UploadAtlas(rgba, tilePx, count);
        }
        virtual bool AppendAtlasTiles(const uint8_t*, int, int, int) {
            return false;
        }
        virtual void UploadTileFlags(const std::vector<uint8_t>&) {}
        virtual int MaxAtlasTiles(int) const {
            return kAtlasPageTiles;
        }
        // The side of a block tile without a texture pack. Flowing liquids have frames of 32 pixels.
        virtual int VanillaTilePixels() const {
            return 32;
        }
        // Whether the world on screen can show this tile. The others need no new animation frames.
        virtual bool DrawsAtlasTile(int) const {
            return true;
        }
        virtual void UpdateAtlasRegion(int tile, const uint8_t* rgba) = 0;
        struct AtlasUpdate {
            int tile;
            const uint8_t* rgba;
        };
        // The caller owns the pixels until this batch returns. Apply writes in input order.
        virtual void UpdateAtlasRegions(std::span<const AtlasUpdate> updates, ThreadPool&) {
            for (const auto& update : updates)
                UpdateAtlasRegion(update.tile, update.rgba);
        }

        virtual uint32_t UiCreateTextureMipped(int width, int height,
                                               const std::vector<const uint8_t*>& levels) {
            return levels.empty() ? 0 : UiCreateTexture(width, height, levels[0], true);
        }
        virtual uint32_t UiCreateTexture(int width, int height, const uint8_t* rgba, bool linear,
                                         bool repeat = false) = 0;
        virtual void UiDestroyTexture(uint32_t texture) = 0;
        virtual bool UiUpdateTexture(uint32_t, int, int, int, int, const uint8_t*, int) {
            return false;
        }
        virtual uint32_t UiCreateMesh(const UiVertex* vertices, uint32_t vertexCount, const uint32_t* indices,
                                      uint32_t indexCount) = 0;
        virtual uint32_t UiCreateFrameMesh(const UiVertex* vertices, uint32_t vertexCount,
                                           const uint32_t* indices, uint32_t indexCount) {
            return UiCreateMesh(vertices, vertexCount, indices, indexCount);
        }
        // Vertices are consecutive four-vertex quads with canonical single-sided winding.
        // The sphere is measured once for a model whose positions stay the same.
        virtual uint32_t UiCreateFrameQuadMesh(const UiVertex* vertices, uint32_t vertexCount,
                                               MeshSphere* sphere = nullptr) {
            (void)sphere;
            if (!vertices || !vertexCount || vertexCount % kVerticesPerQuad ||
                vertexCount / kVerticesPerQuad > UINT32_MAX / kIndicesPerQuad)
                return 0;
            const uint32_t count = vertexCount / kVerticesPerQuad * kIndicesPerQuad;
            std::vector<uint32_t> indices(count);
            WriteQuadIndices(indices.data(), 0, vertexCount / kVerticesPerQuad);
            return UiCreateFrameMesh(vertices, vertexCount, indices.data(), count);
        }
        virtual bool UiUpdateMesh(uint32_t, const UiVertex*, uint32_t, const uint32_t*, uint32_t) {
            return false;
        }
        virtual void UiDestroyMesh(uint32_t mesh) = 0;
        virtual bool UiPreferCpuSkin(uint32_t) {
            return false;
        }
        virtual void UiReportCpuSkin(uint32_t, uint64_t) {}
        virtual uint32_t UiCreateSkin(const SkinVertex* vertices, uint32_t vertexCount) {
            (void)vertices;
            (void)vertexCount;
            return 0;
        }
        virtual void UiDestroySkin(uint32_t skin) {
            (void)skin;
        }
        virtual bool UiSkinValid(uint32_t skin) const {
            (void)skin;
            return false;
        }
        virtual uint32_t UiCreateSkinnedFrameMesh(uint32_t skin, const SkinDraw& draw) {
            (void)skin;
            (void)draw;
            return 0;
        }
        virtual uint32_t UiLiveMeshes() const {
            return 0;
        }
        virtual void UiSubmit(UiLayer layer, const UiDraw& draw) = 0;
        // Fades the models of UiLayer::Doll together with the screen that shows them.
        virtual void SetDollOpacity(float) {}
        // Optional fast path. On false, expand the same corners for the legacy/pack renderer.
        virtual bool UiSubmitParticleQuads(UiLayer, const UiDraw&, std::span<const ParticleQuadInstance>) {
            return false;
        }
        // Upright sheets of one repeating texture, as rain is. Draws only the pieces of the texture that show
        // something, which must not overlap. On false, draw the quads themselves.
        virtual bool UiSubmitSheets(UiLayer, const UiDraw&, std::span<const UiVertex>,
                                    std::span<const SheetPiece>) {
            return false;
        }
        virtual void FramebufferSize(int& width, int& height) const = 0;
        // Where the interface is. Its draws count from the corner of the area. An empty one is the whole screen.
        void SetUiArea(const UiArea& area) {
            uiArea.store(std::bit_cast<uint64_t>(area), std::memory_order_relaxed);
        }
        UiArea CurrentUiArea() const {
            return std::bit_cast<UiArea>(uiArea.load(std::memory_order_relaxed));
        }

        // On failure the previously published mesh stays drawable.
        virtual bool UpdateChunkMesh(int cx, int cz, const Tessellator& tess, uint64_t version) = 0;
        virtual void PrepareChunkMesh(Tessellator&) {}
        virtual void RemoveChunkMesh(int cx, int cz) = 0;
        virtual void ClearChunkMeshes() = 0;
        virtual void UnloadLevelResources() {
            ClearChunkMeshes();
        }
        virtual void DrawChunkMeshes(const Frustum& frustum, float camX, float camZ) = 0;
        virtual void SetChunkCullRadius(int) {}
        virtual bool TerrainUnderPressure() const {
            return false;
        }
        virtual void TrimChunkCaches() {}
        virtual uint64_t MeshFormatEpoch() const {
            return 0;
        }
        virtual bool SectionReached(int sx, int sy, int sz) const {
            return true;
        }
        // Terrain sections that plugins leave out of the picture. Replaces the previous list.
        virtual void SetHiddenSections(std::span<const glm::ivec3>) {}
        // Meshed sections around a column, all of them for a negative radius: visit(cell, drawn, hidden).
        virtual void
        VisitTerrainSections(int, int, int,
                             const std::function<void(const glm::ivec3&, bool drawn, bool hidden)>&) const {}
        enum class UiTextureStatus : uint8_t { Missing, Pending, Ready };
        virtual UiTextureStatus UiTextureState(uint32_t texture) {
            return texture ? UiTextureStatus::Ready : UiTextureStatus::Missing;
        }

    private:
        std::atomic<uint64_t> uiArea{0};
    };
}
