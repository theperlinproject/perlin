#pragma once
#include <conduit/shader_library.hpp>
#include <perlin/gpu_stream.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>
#include <span>

namespace perlin::gpu {
    enum class HubStatus : uint8_t { Ok, BadArguments, Unavailable, NotFound, Limit };

    enum class ModStage : uint8_t { Pre = 0, UnderHud = 1, Overlay = 2 };
    enum class ModResource : uint8_t { Pack = 0, Buffer = 1, Texture = 2, Sampler = 3, Pipeline = 4 };

    inline constexpr uint32_t kModWorldDepth = 0xfffffffeu;
    constexpr uint32_t kModMaxPacks = 8;
    constexpr uint32_t kModMaxResources = 4096;
    constexpr uint32_t kModMaxTextureSide = 8192;
    constexpr uint64_t kModMaxBufferBytes = 268435456;
    constexpr uint64_t kModMaxTotalBytes = 1073741824;
    constexpr uint32_t kModMaxLayers = 16;
    constexpr uint32_t kModMaxStreamBytes = 8388608;
    constexpr uint32_t kModMaxUniformBytes = 4096;
    constexpr uint32_t kModTextureSlots = 48;
    constexpr uint32_t kModMaxPendingOps = 8192;

    struct ModDeviceInfo {
        bool available = false;
        std::string api, adapter, vendor;
        bool discrete = false;
        uint8_t targetFormat = 6;
        uint32_t width = 0, height = 0;
        uint32_t maxTexture2d = 0, maxTextureLayers = 0, maxMsaa = 1, maxColorTargets = 1;
        uint64_t maxBufferBytes = 0;
        bool compute = false, multiDrawIndirect = false, float16 = false, int64 = false, subgroups = false,
             sceneCopy = false, timestampSupported = false;
        std::string shaderTarget;
        conduit::shader_target target = conduit::shader_target::spirv;
    };

    struct ModUniform {
        std::string name;
        uint32_t offset = 0, bytes = 0, elements = 1;
    };
    struct ModProgram {
        std::string name;
        uint32_t uniformBytes = 0;
        std::vector<ModUniform> uniforms;
        bool vertex = false, fragment = false, compute = false;
    };
    struct ModSlot {
        std::string name;
        uint32_t slot = 0;
        bool array = false, unfilterable = false;
    };
    struct ModPackSummary {
        uint32_t id = 0;
        std::vector<ModProgram> programs;
        std::vector<ModSlot> slots;
    };

    struct ModBufferDesc {
        uint64_t size = 0;
        uint32_t usage = 0;
        std::vector<uint8_t> data;
        std::string name;
    };

    struct ModTextureDesc {
        uint32_t width = 1, height = 1, layers = 1, mips = 1, samples = 1;
        uint8_t format = 4;
        uint32_t usage = 0;
        uint8_t dim = 0;
        bool screenSized = false;
        float scale = 1.0f;
        std::vector<uint8_t> data;
        std::string name;
    };

    struct ModTextureWrite {
        uint32_t layer = 0, mip = 0, x = 0, y = 0, width = 0, height = 0;
        std::vector<uint8_t> data;
    };

    struct ModSamplerDesc {
        uint8_t min = 1, mag = 1, mip = 1, u = 2, v = 2, w = 2;
        float anisotropy = 1, lodBias = 0, minLod = 0, maxLod = 1000;
        bool compare = false;
        uint8_t compareOp = 3;
        uint32_t border = 0;
    };

    struct ModStreamDesc {
        uint32_t stride = 0;
        bool instance = false;
    };
    struct ModAttributeDesc {
        uint32_t location = 0, stream = 0;
        uint8_t format = 13;
        uint32_t offset = 0;
    };
    struct ModStorageBinding {
        uint32_t binding = 0;
        uint8_t kind = 0;
    };
    struct ModBlendDesc {
        bool enabled = false;
        uint8_t srcColor = 1, dstColor = 0, colorOp = 0, srcAlpha = 1, dstAlpha = 0, alphaOp = 0;
        uint32_t writeMask = 15;
    };

    struct ModPipelineDesc {
        uint32_t pack = 0;
        std::string program;
        std::vector<ModStreamDesc> streams;
        std::vector<ModAttributeDesc> attributes;
        uint8_t topology = 0, cull = 0, frontFace = 0;
        float depthBiasConstant = 0, depthBiasSlope = 0;
        bool depthTest = false, depthWrite = false;
        uint8_t depthCompare = 3;
        std::vector<ModBlendDesc> blend;
        std::vector<uint8_t> colorFormats;
        uint8_t depthFormat = 0;
        uint32_t samples = 1;
        std::vector<ModStorageBinding> storage;
        std::string name;
        bool compute = false;
    };

    // The render thread retains only this ticket, never a plugin or a recycled texture ID.
    struct TargetCapture {
        bool pending = false, failed = false;
        std::vector<uint8_t> pixels;
    };
    struct ModOp {
        std::shared_ptr<TargetCapture> capture;
        bool clearColor = false;
        enum class Kind : uint8_t {
            Pack,
            Buffer,
            BufferWrite,
            BufferRead,
            Texture,
            TextureWrite,
            Sampler,
            Pipeline,
            Destroy,
            DropPlugin
        } kind = Kind::DropPlugin;
        std::string plugin;
        uint32_t id = 0;
        uint32_t generation = 0;
        ModResource resource = ModResource::Buffer;
        std::shared_ptr<const std::vector<uint8_t>> bytes;
        uint64_t offset = 0, size = 0;
        uint32_t tag = 0;
        ModBufferDesc buffer;
        ModTextureDesc texture;
        ModTextureWrite textureWrite;
        ModSamplerDesc sampler;
        ModPipelineDesc pipeline;
    };

    struct ModCommandStream {
        // Commands may refer into bytes, so never move or copy the decoded object.
        explicit ModCommandStream(std::vector<uint8_t> data) : bytes(std::move(data)) {}
        ModCommandStream(const ModCommandStream&) = delete;
        ModCommandStream& operator=(const ModCommandStream&) = delete;
        const std::vector<uint8_t> bytes;
        std::vector<stream::Command> commands;
        bool samplesWorldDepth = false;
    };

    struct ModLayer {
        std::string plugin, name;
        ModStage stage = ModStage::Overlay;
        int32_t z = 0;
        bool once = false;
        std::shared_ptr<const ModCommandStream> stream;
        bool visible = true;
    };

    struct ModReadback {
        std::string plugin;
        uint32_t tag = 0, id = 0;
        bool ok = false;
        std::vector<uint8_t> data;
    };

    struct ModBufferPatch {
        uint32_t id;
        uint64_t offset;
        std::vector<uint8_t> data;
    };
    struct ModWriteView {
        uint32_t id;
        uint64_t offset;
        std::span<const uint8_t> data;
    };
    bool PackModWrites(std::span<const ModWriteView> views, std::vector<ModBufferPatch>& writes);
    struct ModResourceUsage {
        uint32_t generation = 0, packs = 0, buffers = 0, textures = 0, samplers = 0, pipelines = 0,
                 layers = 0, pendingOps = 0;
        uint64_t estimatedResourceBytes = 0, retainedStreamBytes = 0, pendingUploadBytes = 0;
    };
    struct ModProfile {
        uint64_t epoch = 0, recordedLayers = 0, drawCommands = 0, instances = 0, indirectDraws = 0,
                 dispatches = 0, cpuRecordNanos = 0, gpuSamples = 0, gpuNanos = 0;
    };

    class ModGpuHub {
    public:
        static ModGpuHub& Instance();

        ModDeviceInfo Info() const;

        HubStatus LoadPack(const std::string& plugin, std::vector<uint8_t> bytes, ModPackSummary& out);
        // Finds a program by name in the packs that the plugin has loaded.
        bool FindProgram(const std::string& plugin, const std::string& name, uint32_t& pack,
                         ModProgram& program, std::vector<ModSlot>& slots) const;
        HubStatus CreateBuffer(const std::string& plugin, ModBufferDesc desc, uint32_t& id);
        HubStatus WriteBuffer(const std::string& plugin, uint32_t id, uint64_t offset,
                              std::vector<uint8_t> data);
        HubStatus WriteBatch(const std::string& plugin, std::vector<ModBufferPatch> writes);
        ModResourceUsage Usage(const std::string& plugin) const;
        std::vector<ModLayer> OwnLayers(const std::string& plugin) const;
        HubStatus ProfileEnable(const std::string& plugin, bool enabled);
        ModProfile Profile(const std::string& plugin) const;
        bool Profiling() const;
        void RecordProfile(const std::string& plugin, const ModProfile& sample);
        HubStatus ReadBuffer(const std::string& plugin, uint32_t id, uint64_t offset, uint64_t size,
                             uint32_t tag);
        HubStatus CreateTarget(const std::string& plugin, ModTextureDesc desc, bool depth, uint64_t& handle);
        HubStatus DestroyTarget(const std::string& plugin, uint64_t handle);
        HubStatus CaptureTarget(const std::string& plugin, uint64_t handle, uint32_t capacity,
                                std::vector<uint8_t>& pixels);
        void FinishCapture(const std::shared_ptr<TargetCapture>& ticket, std::vector<uint8_t> pixels);
        HubStatus CreateTexture(const std::string& plugin, ModTextureDesc desc, uint32_t& id);
        HubStatus WriteTexture(const std::string& plugin, uint32_t id, ModTextureWrite write);
        HubStatus CreateSampler(const std::string& plugin, const ModSamplerDesc& desc, uint32_t& id);
        HubStatus CreatePipeline(const std::string& plugin, ModPipelineDesc desc, uint32_t& id);
        HubStatus Destroy(const std::string& plugin, ModResource kind, uint32_t id);
        HubStatus Submit(const std::string& plugin, const std::string& layer, ModStage stage, int32_t z,
                         bool once, std::span<const uint8_t> stream);
        HubStatus SetVisibility(const std::string& plugin, const std::vector<std::string>& names,
                                bool visible);
        HubStatus MoveLayer(const std::string& plugin, const std::string& name, ModStage stage, int32_t z);
        HubStatus OrderLayers(const std::string& plugin, const std::vector<std::string>& names,
                              int32_t firstZ);
        HubStatus ClearLayer(const std::string& plugin, const std::string& layer);

        std::vector<std::string> TakeErrors(const std::string& plugin);
        void TakeReadbacks(std::vector<ModReadback>& out);
        void TakeResets(std::vector<std::pair<std::string, uint32_t>>& out);
        void DropPlugin(const std::string& plugin);
        bool HasPlugin(const std::string& plugin) const;
        std::vector<std::string> Plugins() const;

        void RendererUp(const ModDeviceInfo& info);
        void RendererDown();
        void SetScreen(uint32_t width, uint32_t height, uint8_t targetFormat);
        uint32_t Generation() const;
        void Drain(std::vector<ModOp>& out);
        using LayerList = std::vector<ModLayer>;
        std::shared_ptr<const LayerList> SnapshotLayers(ModStage stage);
        void Layers(ModStage stage, std::vector<ModLayer>& out);
        void Error(const std::string& plugin, std::string message);
        void PushReadback(ModReadback readback);
        bool AnyLayers() const;
        bool NeedsWorldDepth() const;

    private:
        struct Target {
            bool depth;
            std::shared_ptr<TargetCapture> capture;
        };
        struct PluginState {
            std::unordered_map<uint32_t, Target> targets;
            uint32_t nextPack = 1, nextBuffer = 1, nextTexture = 1, nextSampler = 1, nextPipeline = 1;
            std::unordered_map<uint32_t, ModPackSummary> packs;
            std::unordered_map<uint32_t, uint64_t> buffers, textures;
            std::set<uint32_t> samplers, pipelines;
            std::unordered_map<uint32_t, uint8_t> bufferUsage;
            uint64_t bytes = 0;
            ModProfile profile;
            std::vector<std::string> errors;
        };

        PluginState& State(const std::string& plugin) {
            return plugins[plugin];
        }
        bool Queue(ModOp op);
        void ForgetLocked(const std::string& plugin);
        void InvalidateLayers(ModStage stage) {
            layerCache[static_cast<size_t>(stage)].reset();
            layerFlags.store(dirtyLayers, std::memory_order_release);
        }

        // Low three bits are visible stages. Readers only take the lock after a mutation.
        static constexpr unsigned dirtyLayers = 16, worldDepth = 8;
        unsigned LayerFlags() const;
        mutable std::atomic<unsigned> layerFlags{0};
        std::atomic<bool> pendingOps{false};
        mutable std::mutex mutex;
        ModDeviceInfo info;
        uint32_t generation = 1;
        uint64_t nextProfileEpoch = 1;
        std::map<std::string, PluginState> plugins;
        std::vector<ModOp> ops;
        std::map<std::string, ModLayer> layers;
        std::array<std::shared_ptr<const LayerList>, 3> layerCache{};
        std::vector<ModReadback> readbacks;
        std::vector<std::pair<std::string, uint32_t>> resets;
    };

    uint32_t ModFormatBytes(uint8_t format);
    bool ModFormatIsDepth(uint8_t format);
}
