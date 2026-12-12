#pragma once
#include "client/systems/renderer/gpu/ModGpu.hpp"
#include "client/systems/renderer/gpu/ModBindingCache.hpp"

namespace perlin::gpu {
    struct ModGpu::Uses {
        std::set<uint32_t> sampled, storageTex, storageBufRw, storageBufRo, vertex, index, indirect;
    };

    struct ModGpu::Run {
        static constexpr uint32_t kUniformMax = 4096;
        static constexpr uint32_t kUsageSampled = 1u << 0, kUsageStorage = 1u << 1, kUsageColor = 1u << 2,
                                  kUsageDepth = 1u << 3;
        static constexpr uint32_t kBufVertex = 1u << 0, kBufIndex = 1u << 1, kBufStorage = 1u << 2,
                                  kBufIndirect = 1u << 3;
        static constexpr uint32_t kMaxLayerErrors = 6;

        struct PassInfo {
            uint32_t colorCount = 0;
            conduit::format colors[4]{};
            conduit::format depth = conduit::format::unknown;
            uint32_t samples = 1;
            uint32_t width = 0, height = 0;
            std::set<uint32_t> attach;
        };
        struct Slot {
            uint32_t texture = 0, sampler = 0, layer = 0;
            bool operator==(const Slot&) const = default;
        };
        struct Vb {
            uint32_t buffer = 0;
            uint64_t offset = 0;
            bool operator==(const Vb&) const = default;
        };

        ModGpu& g;
        PluginResources& res;
        std::string plugin;
        std::string layerName;
        conduit::command_list* list = nullptr;
        const Screen* screen = nullptr;
        Uses* collect = nullptr;
        uint32_t errors = 0;
        uint32_t labels = 0;
        ModProfile profile;

        uint32_t pipelineId = 0;
        Pipeline* pipeline = nullptr;
        std::array<uint8_t, kUniformMax> uniforms{};
        RingSlice uniformSlice{};
        uint32_t uploadedUniformBytes = 0;
        bool uniformDirty = true;
        std::array<Slot, 48> slots{};
        std::array<uint32_t, 16> storage{};
        ModBindingCache bound;
        conduit::bind_group_handle resolvedTextures, resolvedStorage;
        bool texturesDirty = true, storageDirty = true;
        bool gatherDirty = true, gatheredIndex = false;
        std::array<Vb, 8> vbs{};
        Vb ib;
        bool ibWide = false;
        bool inPass = false, skip = false;
        PassInfo pass;

        Run(ModGpu& gpuIn, PluginResources& resIn, const ModLayer& layer, conduit::command_list* l,
            const Screen* s);

        Run(ModGpu& gpuIn, PluginResources& resIn, const std::string& pluginIn, const std::string& layerIn);

        void Err(const std::string& message);

        Texture* Tex(uint32_t id);
        Buffer* Buf(uint32_t id);

        void ApplyUses(const Uses& u);

        void Gather(Uses& u, bool indexed, uint32_t indirectBuffer);

        bool PassCompatible();

        conduit::bind_group_handle ResolveTextures(Pack& pack);

        conduit::bind_group_handle ResolveStorage();

        bool BindCommon(bool compute);

        void ResetPassBindings();

        void Draw(bool indexed, uint32_t count, uint32_t instances, uint32_t first, int32_t vertexOffset,
                  uint32_t firstInstance, uint32_t indirectBuffer, uint64_t indirectOffset,
                  uint32_t indirectDraws, uint32_t indirectStride);

        void Dispatch(const stream::Dispatch& d);

        void BeginPass(const stream::Command& c, const std::vector<stream::Command>& cmds, size_t index);

        void EndPass();

        void CopyBuffer(const stream::CopyBuffer& c);

        void FillBuffer(const stream::FillBuffer& f);

        void CopyTexture(const stream::CopyTexture& c);

        void CopyScreen(const stream::CopyScreen& c);

        void Exec(const stream::Command& c);
    };

}
