#include "client/systems/renderer/gpu/mods/ModGpuHub.hpp"

#include <perlin/gpu_stream.hpp>

#include <algorithm>
#include <cmath>

namespace perlin::gpu {
    namespace {
        constexpr uint8_t kFormatMax = 20;
        constexpr uint32_t kFormatBytes[kFormatMax + 1] = {0, 4,  1,  2, 4, 4, 4, 2, 4, 8, 4,
                                                           8, 12, 16, 4, 4, 4, 2, 4, 4, 8};
        constexpr size_t kMaxErrors = 32;
        constexpr size_t kMaxReadbacks = 64;
        constexpr uint64_t kMaxPackBytes = 64ull << 20;
        constexpr uint32_t kUsageBufferAll = 0x3F;
        constexpr uint32_t kUsageTextureAll = 0x3F;

        std::string LayerKey(const std::string& plugin, const std::string& layer) {
            return plugin + '\x1f' + layer;
        }
    }

    uint32_t ModFormatBytes(uint8_t format) {
        return format <= kFormatMax ? kFormatBytes[format] : 0;
    }

    bool ModFormatIsDepth(uint8_t format) {
        return format >= 17 && format <= 20;
    }

    ModGpuHub& ModGpuHub::Instance() {
        static ModGpuHub hub;
        return hub;
    }

    ModDeviceInfo ModGpuHub::Info() const {
        std::lock_guard lock(mutex);
        return info;
    }

    uint32_t ModGpuHub::Generation() const {
        std::lock_guard lock(mutex);
        return generation;
    }

    bool ModGpuHub::Queue(ModOp op) {
        op.generation = generation;
        // Adjacent writes which are entirely superseded cannot be observed by
        // a draw or readback. Keep partial overlaps and all ordering boundaries.
        if (!ops.empty()) {
            ModOp& prev = ops.back();
            if (prev.generation == generation && prev.kind == op.kind && prev.id == op.id &&
                prev.plugin == op.plugin) {
                const bool bufferCovered = op.kind == ModOp::Kind::BufferWrite && prev.bytes && op.bytes &&
                                           op.offset <= prev.offset &&
                                           prev.offset - op.offset <= op.bytes->size() &&
                                           prev.bytes->size() <= op.bytes->size() - (prev.offset - op.offset);
                const auto& a = prev.textureWrite;
                const auto& b = op.textureWrite;
                const bool sameTextureRegion = op.kind == ModOp::Kind::TextureWrite && a.layer == b.layer &&
                                               a.mip == b.mip && a.x == b.x && a.y == b.y &&
                                               a.width == b.width && a.height == b.height &&
                                               a.data.size() == b.data.size();
                if (bufferCovered || sameTextureRegion) {
                    prev = std::move(op);
                    return true;
                }
            }
        }
        if (ops.size() >= kModMaxPendingOps)
            return false;
        ops.push_back(std::move(op));
        pendingOps.store(true, std::memory_order_release);
        return true;
    }

    HubStatus ModGpuHub::LoadPack(const std::string& plugin, std::vector<uint8_t> bytes,
                                  ModPackSummary& out) {
        ModDeviceInfo device;
        uint32_t submittedGeneration = 0;
        {
            std::lock_guard lock(mutex);
            if (!info.available)
                return HubStatus::Unavailable;
            device = info;
            submittedGeneration = generation;
        }
        if (bytes.empty() || bytes.size() > kMaxPackBytes)
            return HubStatus::BadArguments;
        conduit::shader_library library;
        std::string error;
        if (!library.load(bytes, &error)) {
            Error(plugin, "shader pack: " + error);
            return HubStatus::BadArguments;
        }
        if (library.texture_slots().size() > kModTextureSlots) {
            Error(plugin, "shader pack has more than 48 texture slots");
            return HubStatus::BadArguments;
        }
        ModPackSummary summary;
        for (const conduit::texture_slot& s : library.texture_slots()) {
            if (s.slot >= kModTextureSlots) {
                Error(plugin, "shader pack texture slot " + std::to_string(s.slot) + " is out of range");
                return HubStatus::BadArguments;
            }
            summary.slots.push_back({s.name, s.slot, s.array, s.unfilterable});
        }
        for (const conduit::program_info& p : library.programs()) {
            if (p.uniform_bytes > kModMaxUniformBytes) {
                Error(plugin, "program " + p.name + " has a uniform block larger than 4096 bytes");
                return HubStatus::BadArguments;
            }
            ModProgram program;
            program.name = p.name;
            program.uniformBytes = p.uniform_bytes;
            for (const conduit::uniform_member& u : p.uniforms)
                program.uniforms.push_back({u.name, u.offset, u.bytes, u.elements});
            program.vertex = !library.code(p, conduit::shader_stage::vertex, device.target).empty();
            program.fragment = !library.code(p, conduit::shader_stage::fragment, device.target).empty();
            program.compute = !library.code(p, conduit::shader_stage::compute, device.target).empty();
            summary.programs.push_back(std::move(program));
        }
        std::lock_guard lock(mutex);
        if (!info.available || generation != submittedGeneration)
            return HubStatus::Unavailable;
        PluginState& st = State(plugin);
        if (st.packs.size() >= kModMaxPacks)
            return HubStatus::Limit;
        summary.id = st.nextPack++;
        ModOp op;
        op.kind = ModOp::Kind::Pack;
        op.plugin = plugin;
        op.id = summary.id;
        op.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
        if (!Queue(std::move(op))) {
            st.nextPack--;
            return HubStatus::Unavailable;
        }
        st.packs[summary.id] = summary;
        out = std::move(summary);
        return HubStatus::Ok;
    }

    bool ModGpuHub::FindProgram(const std::string& plugin, const std::string& name, uint32_t& pack,
                                ModProgram& program, std::vector<ModSlot>& slots) const {
        std::lock_guard lock(mutex);
        const auto owner = plugins.find(plugin);
        if (owner == plugins.end())
            return false;
        for (const auto& [id, loaded] : owner->second.packs) {
            const auto found = std::ranges::find(loaded.programs, name, &ModProgram::name);
            if (found == loaded.programs.end())
                continue;
            pack = id;
            program = *found;
            slots = loaded.slots;
            return true;
        }
        return false;
    }

    HubStatus ModGpuHub::CreateBuffer(const std::string& plugin, ModBufferDesc desc, uint32_t& id) {
        if (desc.size == 0)
            desc.size = desc.data.size();
        if (desc.size == 0 || desc.size > kModMaxBufferBytes || desc.data.size() > desc.size ||
            (desc.usage & ~kUsageBufferAll) != 0 || desc.usage == 0 || desc.name.size() > 64)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        PluginState& st = State(plugin);
        if (st.buffers.size() >= kModMaxResources || st.bytes + desc.size > kModMaxTotalBytes)
            return HubStatus::Limit;
        ModOp op;
        op.kind = ModOp::Kind::Buffer;
        op.plugin = plugin;
        op.id = st.nextBuffer;
        const uint64_t size = desc.size;
        const uint32_t usage = desc.usage;
        op.buffer = std::move(desc);
        if (!Queue(std::move(op)))
            return HubStatus::Unavailable;
        id = st.nextBuffer++;
        st.buffers[id] = size;
        st.bufferUsage[id] = static_cast<uint8_t>(usage);
        st.bytes += size;
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::WriteBuffer(const std::string& plugin, uint32_t id, uint64_t offset,
                                     std::vector<uint8_t> data) {
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        const auto p = plugins.find(plugin);
        if (p == plugins.end() || !p->second.buffers.contains(id))
            return HubStatus::NotFound;
        const uint64_t size = p->second.buffers[id];
        if (data.empty() || offset > size || data.size() > size - offset)
            return HubStatus::BadArguments;
        ModOp op;
        op.kind = ModOp::Kind::BufferWrite;
        op.plugin = plugin;
        op.id = id;
        op.offset = offset;
        op.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(data));
        return Queue(std::move(op)) ? HubStatus::Ok : HubStatus::Unavailable;
    }

    bool PackModWrites(std::span<const ModWriteView> views, std::vector<ModBufferPatch>& writes) {
        if (views.size() > 256)
            return false;
        size_t total = 0;
        for (const auto& v : views) {
            if (v.data.empty() || v.data.size() > (8u << 20) - total || v.offset > UINT64_MAX - v.data.size())
                return false;
            total += v.data.size();
        }
        // Preserve input order and boundaries at gaps, overlaps and resource changes.
        // A merged interval fits the destination iff all its component ranges fit.
        for (size_t i = 0; i < views.size();) {
            const auto& first = views[i];
            size_t end = i + 1;
            size_t bytes = first.data.size();
            while (end < views.size() && views[end].id == first.id &&
                   views[end].offset == first.offset + bytes) {
                bytes += views[end++].data.size();
            }
            auto& patch = writes.emplace_back();
            patch.id = first.id;
            patch.offset = first.offset;
            patch.data.reserve(bytes);
            for (; i < end; ++i) {
                auto data = views[i].data;
                patch.data.insert(patch.data.end(), data.begin(), data.end());
            }
        }
        return true;
    }
    HubStatus ModGpuHub::WriteBatch(const std::string& plugin, std::vector<ModBufferPatch> writes) {
        if (writes.size() > 256)
            return HubStatus::BadArguments;
        size_t total = 0;
        for (const auto& w : writes) {
            if (w.data.empty() || w.data.size() > (8u << 20) - total)
                return HubStatus::BadArguments;
            total += w.data.size();
        }
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        if (writes.empty())
            return HubStatus::Ok;
        const auto p = plugins.find(plugin);
        if (p == plugins.end())
            return HubStatus::NotFound;
        for (const auto& w : writes) {
            auto it = p->second.buffers.find(w.id);
            if (it == p->second.buffers.end())
                return HubStatus::NotFound;
            if (w.offset > it->second || w.data.size() > it->second - w.offset)
                return HubStatus::BadArguments;
        }
        if (ops.size() > kModMaxPendingOps || writes.size() > kModMaxPendingOps - ops.size())
            return HubStatus::Unavailable;
        // Prepare every allocation before publishing; Queue cannot reject at this capacity.
        std::vector<ModOp> prepared;
        prepared.reserve(writes.size());
        for (auto& w : writes) {
            ModOp op;
            op.kind = ModOp::Kind::BufferWrite;
            op.plugin = plugin;
            op.id = w.id;
            op.offset = w.offset;
            op.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(w.data));
            prepared.push_back(std::move(op));
        }
        const auto required = ops.size() + prepared.size();
        if (required > ops.capacity())
            ops.reserve(std::min<size_t>(kModMaxPendingOps, std::max(required, ops.capacity() * 2)));
        for (auto& op : prepared)
            Queue(std::move(op));
        return HubStatus::Ok;
    }
    ModResourceUsage ModGpuHub::Usage(const std::string& plugin) const {
        std::lock_guard lock(mutex);
        ModResourceUsage out;
        out.generation = generation;
        if (auto p = plugins.find(plugin); p != plugins.end()) {
            const auto& st = p->second;
            out.packs = st.packs.size();
            out.buffers = st.buffers.size();
            out.textures = st.textures.size();
            out.samplers = st.samplers.size();
            out.pipelines = st.pipelines.size();
            out.estimatedResourceBytes = st.bytes;
        }
        for (const auto& [_, layer] : layers)
            if (layer.plugin == plugin) {
                ++out.layers;
                if (layer.stream)
                    out.retainedStreamBytes += layer.stream->bytes.size();
            }
        for (const auto& op : ops)
            if (op.plugin == plugin) {
                ++out.pendingOps;
                out.pendingUploadBytes += (op.bytes ? op.bytes->size() : 0) + op.buffer.data.size() +
                                          op.texture.data.size() + op.textureWrite.data.size();
            }
        return out;
    }
    std::vector<ModLayer> ModGpuHub::OwnLayers(const std::string& plugin) const {
        std::lock_guard lock(mutex);
        std::vector<ModLayer> out;
        for (const auto& [_, layer] : layers)
            if (layer.plugin == plugin)
                out.push_back(layer);
        return out;
    }
    HubStatus ModGpuHub::ProfileEnable(const std::string& plugin, bool enabled) {
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        auto& p = State(plugin).profile;
        p = {};
        if (enabled)
            p.epoch = nextProfileEpoch++;
        return HubStatus::Ok;
    }
    ModProfile ModGpuHub::Profile(const std::string& plugin) const {
        std::lock_guard lock(mutex);
        auto it = plugins.find(plugin);
        return it == plugins.end() ? ModProfile{} : it->second.profile;
    }
    bool ModGpuHub::Profiling() const {
        std::lock_guard lock(mutex);
        return std::ranges::any_of(plugins, [](const auto& v) {
            return v.second.profile.epoch != 0;
        });
    }
    void ModGpuHub::RecordProfile(const std::string& plugin, const ModProfile& sample) {
        std::lock_guard lock(mutex);
        auto it = plugins.find(plugin);
        if (it == plugins.end() || !sample.epoch || sample.epoch != it->second.profile.epoch)
            return;
        auto& p = it->second.profile;
        p.recordedLayers += sample.recordedLayers;
        p.drawCommands += sample.drawCommands;
        p.instances += sample.instances;
        p.indirectDraws += sample.indirectDraws;
        p.dispatches += sample.dispatches;
        p.cpuRecordNanos += sample.cpuRecordNanos;
        p.gpuSamples += sample.gpuSamples;
        p.gpuNanos += sample.gpuNanos;
    }

    HubStatus ModGpuHub::ReadBuffer(const std::string& plugin, uint32_t id, uint64_t offset, uint64_t size,
                                    uint32_t tag) {
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        const auto p = plugins.find(plugin);
        if (p == plugins.end() || !p->second.buffers.contains(id))
            return HubStatus::NotFound;
        const uint64_t total = p->second.buffers[id];
        if (size == 0 || offset > total || size > total - offset || size > (64ull << 20))
            return HubStatus::BadArguments;
        ModOp op;
        op.kind = ModOp::Kind::BufferRead;
        op.plugin = plugin;
        op.id = id;
        op.offset = offset;
        op.size = size;
        op.tag = tag;
        return Queue(std::move(op)) ? HubStatus::Ok : HubStatus::Unavailable;
    }

    HubStatus ModGpuHub::CreateTarget(const std::string& plugin, ModTextureDesc desc, bool depth,
                                      uint64_t& handle) {
        if (desc.name.empty() || desc.name.size() > 64 || !desc.width || !desc.height ||
            desc.width > kModMaxTextureSide || desc.height > kModMaxTextureSide || desc.format > 16)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        if (info.maxTexture2d && std::max(desc.width, desc.height) > info.maxTexture2d)
            return HubStatus::BadArguments;
        if (!desc.format)
            desc.format = 4;
        if (desc.format == 1)
            desc.format = info.targetFormat;
        const uint64_t area = uint64_t(desc.width) * desc.height;
        const auto colorBytes = area * ModFormatBytes(desc.format);
        if (!colorBytes || colorBytes + 4 > (32u << 20))
            return HubStatus::Limit;
        const auto count = depth ? 2u : 1u;
        auto& st = State(plugin);
        const auto bytes = colorBytes + (depth ? area * 4 : 0);
        if (st.targets.size() >= 32 || st.textures.size() + count > kModMaxResources ||
            st.bytes + bytes > kModMaxTotalBytes || ops.size() + count > kModMaxPendingOps)
            return HubStatus::Limit;
        // Reserve consecutive texture slots atomically so both IDs can be used in BeginPass.
        const auto id = st.nextTexture;
        st.targets.emplace(id, Target{depth, std::make_shared<TargetCapture>()});
        for (uint32_t i = 0; i < count; ++i) {
            ModOp op;
            op.kind = ModOp::Kind::Texture;
            op.plugin = plugin;
            op.id = st.nextTexture++;
            op.clearColor = i == 0;
            op.texture.width = desc.width;
            op.texture.height = desc.height;
            op.texture.name = desc.name;
            op.texture.format = i ? 18 : desc.format;
            op.texture.usage = i ? 8u : 21u;
            st.textures[op.id] = i ? area * 4 : colorBytes;
            Queue(std::move(op));
        }
        st.bytes += bytes;
        handle = id;
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::DestroyTarget(const std::string& plugin, uint64_t handle) {
        std::lock_guard lock(mutex);
        auto p = plugins.find(plugin);
        if (p == plugins.end() || handle > UINT32_MAX)
            return HubStatus::NotFound;
        auto& st = p->second;
        const auto id = uint32_t(handle);
        auto target = st.targets.find(id);
        if (target == st.targets.end())
            return HubStatus::NotFound;
        const auto count = target->second.depth ? 2u : 1u;
        if (ops.size() + count > kModMaxPendingOps)
            return HubStatus::Limit;
        for (uint32_t i = 0; i < count; ++i) {
            ModOp op;
            op.kind = ModOp::Kind::Destroy;
            op.resource = ModResource::Texture;
            op.plugin = plugin;
            op.id = id + i;
            st.bytes -= st.textures.at(op.id);
            st.textures.erase(op.id);
            Queue(std::move(op));
        }
        st.targets.erase(target);
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::CaptureTarget(const std::string& plugin, uint64_t handle, uint32_t capacity,
                                       std::vector<uint8_t>& pixels) {
        std::lock_guard lock(mutex);
        auto p = plugins.find(plugin);
        if (p == plugins.end() || handle > UINT32_MAX)
            return HubStatus::NotFound;
        auto& st = p->second;
        const auto id = uint32_t(handle);
        auto target = st.targets.find(id);
        if (target == st.targets.end())
            return HubStatus::NotFound;
        auto& ticket = target->second.capture;
        if (ticket->failed) {
            ticket->failed = false;
            return HubStatus::Limit;
        }
        if (!ticket->pixels.empty()) {
            // The VM may immediately retry with a larger response buffer.
            if (capacity >= ticket->pixels.size() + 4)
                pixels.swap(ticket->pixels);
            else
                pixels = ticket->pixels;
            return HubStatus::Ok;
        }
        if (!ticket->pending) {
            ModOp op;
            op.kind = ModOp::Kind::BufferRead;
            op.id = id;
            op.plugin = plugin;
            op.capture = ticket;
            if (!Queue(std::move(op)))
                return HubStatus::Limit;
            ticket->pending = true;
        }
        return HubStatus::Unavailable;
    }

    void ModGpuHub::FinishCapture(const std::shared_ptr<TargetCapture>& ticket, std::vector<uint8_t> pixels) {
        std::lock_guard lock(mutex);
        ticket->pending = false;
        ticket->failed = pixels.empty();
        ticket->pixels = std::move(pixels);
    }

    HubStatus ModGpuHub::CreateTexture(const std::string& plugin, ModTextureDesc desc, uint32_t& id) {
        if (desc.format == 0 || desc.format > kFormatMax || desc.dim > 3 || desc.name.size() > 64 ||
            (desc.usage & ~kUsageTextureAll) != 0 || desc.usage == 0 || desc.layers == 0 ||
            desc.layers > 2048 || desc.mips == 0 || desc.mips > 16 ||
            (desc.samples != 1 && desc.samples != 2 && desc.samples != 4 && desc.samples != 8))
            return HubStatus::BadArguments;
        if (desc.dim == 2 && desc.layers != 6)
            return HubStatus::BadArguments;
        if (ModFormatIsDepth(desc.format) && (desc.usage & (1u << 3)) == 0 && (desc.usage & (1u << 0)) == 0)
            return HubStatus::BadArguments;
        if ((desc.usage & (1u << 3)) && !ModFormatIsDepth(desc.format))
            return HubStatus::BadArguments;
        if ((desc.usage & (1u << 2)) && ModFormatIsDepth(desc.format))
            return HubStatus::BadArguments;
        if (desc.screenSized) {
            if (!(desc.scale > 0.0f && desc.scale <= 4.0f) || desc.dim != 0 || desc.layers != 1)
                return HubStatus::BadArguments;
        } else if (desc.width == 0 || desc.height == 0 || desc.width > kModMaxTextureSide ||
                   desc.height > kModMaxTextureSide)
            return HubStatus::BadArguments;
        ModDeviceInfo device;
        {
            std::lock_guard lock(mutex);
            device = info;
        }
        const uint32_t bpp = desc.format == 1 ? 4 : ModFormatBytes(desc.format);
        uint32_t w = desc.width, h = desc.height;
        if (desc.screenSized) {
            w = std::max<uint32_t>(1,
                                   static_cast<uint32_t>(std::ceil(std::max(device.width, 1u) * desc.scale)));
            h = std::max<uint32_t>(
                1, static_cast<uint32_t>(std::ceil(std::max(device.height, 1u) * desc.scale)));
        }
        const uint64_t bytes =
            static_cast<uint64_t>(w) * h * desc.layers * bpp * desc.samples * (desc.mips > 1 ? 2 : 1);
        if (!desc.data.empty() && !desc.screenSized &&
            desc.data.size() != static_cast<uint64_t>(desc.width) * desc.height * bpp)
            return HubStatus::BadArguments;
        if (!desc.data.empty() && desc.screenSized)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        PluginState& st = State(plugin);
        if (st.textures.size() >= kModMaxResources || st.bytes + bytes > kModMaxTotalBytes)
            return HubStatus::Limit;
        ModOp op;
        op.kind = ModOp::Kind::Texture;
        op.plugin = plugin;
        op.id = st.nextTexture;
        op.texture = std::move(desc);
        if (!Queue(std::move(op)))
            return HubStatus::Unavailable;
        id = st.nextTexture++;
        st.textures[id] = bytes;
        st.bytes += bytes;
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::WriteTexture(const std::string& plugin, uint32_t id, ModTextureWrite write) {
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        const auto p = plugins.find(plugin);
        if (p == plugins.end() || !p->second.textures.contains(id))
            return HubStatus::NotFound;
        if (write.width == 0 || write.height == 0 || write.width > kModMaxTextureSide ||
            write.height > kModMaxTextureSide || write.data.empty() || write.data.size() > kModMaxBufferBytes)
            return HubStatus::BadArguments;
        ModOp op;
        op.kind = ModOp::Kind::TextureWrite;
        op.plugin = plugin;
        op.id = id;
        op.textureWrite = std::move(write);
        return Queue(std::move(op)) ? HubStatus::Ok : HubStatus::Unavailable;
    }

    HubStatus ModGpuHub::CreateSampler(const std::string& plugin, const ModSamplerDesc& desc, uint32_t& id) {
        if (desc.min > 1 || desc.mag > 1 || desc.mip > 1 || desc.u > 3 || desc.v > 3 || desc.w > 3 ||
            desc.compareOp > 7 || !std::isfinite(desc.anisotropy) || !std::isfinite(desc.lodBias) ||
            !std::isfinite(desc.minLod) || !std::isfinite(desc.maxLod) || desc.anisotropy < 1.0f ||
            desc.anisotropy > 16.0f)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        PluginState& st = State(plugin);
        if (st.samplers.size() >= kModMaxResources)
            return HubStatus::Limit;
        ModOp op;
        op.kind = ModOp::Kind::Sampler;
        op.plugin = plugin;
        op.id = st.nextSampler;
        op.sampler = desc;
        if (!Queue(std::move(op)))
            return HubStatus::Unavailable;
        id = st.nextSampler++;
        st.samplers.insert(id);
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::CreatePipeline(const std::string& plugin, ModPipelineDesc desc, uint32_t& id) {
        if (desc.streams.size() > 8 || desc.attributes.size() > 16 || desc.blend.size() > 8 ||
            desc.colorFormats.size() > 8 || desc.topology > 3 || desc.cull > 2 || desc.frontFace > 1 ||
            desc.depthCompare > 7 || desc.depthFormat > kFormatMax || desc.name.size() > 64 ||
            desc.storage.size() > 16 || !std::isfinite(desc.depthBiasConstant) ||
            !std::isfinite(desc.depthBiasSlope) ||
            (desc.samples != 1 && desc.samples != 2 && desc.samples != 4 && desc.samples != 8))
            return HubStatus::BadArguments;
        for (uint8_t f : desc.colorFormats)
            if (f == 0 || f > kFormatMax || ModFormatIsDepth(f))
                return HubStatus::BadArguments;
        if (desc.depthFormat != 0 && !ModFormatIsDepth(desc.depthFormat))
            return HubStatus::BadArguments;
        for (const ModAttributeDesc& a : desc.attributes)
            if (a.stream >= desc.streams.size() || a.format == 0 || a.format > kFormatMax ||
                ModFormatIsDepth(a.format) || a.location >= 16)
                return HubStatus::BadArguments;
        for (const ModStreamDesc& s : desc.streams)
            if (s.stride == 0 || s.stride > 2048)
                return HubStatus::BadArguments;
        for (const ModBlendDesc& b : desc.blend)
            if (b.srcColor > 10 || b.dstColor > 10 || b.srcAlpha > 10 || b.dstAlpha > 10 || b.colorOp > 4 ||
                b.alphaOp > 4 || b.writeMask > 15)
                return HubStatus::BadArguments;
        for (const ModStorageBinding& s : desc.storage)
            if (s.kind > 2 || s.binding > 15)
                return HubStatus::BadArguments;
        if (desc.colorFormats.empty() && !desc.compute)
            desc.colorFormats.push_back(1);
        std::lock_guard lock(mutex);
        if (!info.available)
            return HubStatus::Unavailable;
        PluginState& st = State(plugin);
        const auto pack = st.packs.find(desc.pack);
        if (pack == st.packs.end())
            return HubStatus::NotFound;
        const ModProgram* program = nullptr;
        for (const ModProgram& p : pack->second.programs)
            if (p.name == desc.program)
                program = &p;
        if (!program) {
            State(plugin).errors.push_back("pipeline: no program named " + desc.program);
            return HubStatus::NotFound;
        }
        if (desc.compute ? !program->compute : !(program->vertex && program->fragment)) {
            if (st.errors.size() < kMaxErrors)
                st.errors.push_back("pipeline: program " + desc.program + " has no " +
                                    (desc.compute ? "compute" : "vertex and fragment") +
                                    " stage for this renderer");
            return HubStatus::BadArguments;
        }
        if (desc.compute && !info.compute)
            return HubStatus::Unavailable;
        if (st.pipelines.size() >= kModMaxResources)
            return HubStatus::Limit;
        ModOp op;
        op.kind = ModOp::Kind::Pipeline;
        op.plugin = plugin;
        op.id = st.nextPipeline;
        op.pipeline = std::move(desc);
        if (!Queue(std::move(op)))
            return HubStatus::Unavailable;
        id = st.nextPipeline++;
        st.pipelines.insert(id);
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::Destroy(const std::string& plugin, ModResource kind, uint32_t id) {
        std::lock_guard lock(mutex);
        const auto p = plugins.find(plugin);
        if (p == plugins.end())
            return HubStatus::NotFound;
        PluginState& st = p->second;
        switch (kind) {
        case ModResource::Pack:
            if (!st.packs.erase(id))
                return HubStatus::NotFound;
            break;
        case ModResource::Buffer: {
            const auto it = st.buffers.find(id);
            if (it == st.buffers.end())
                return HubStatus::NotFound;
            st.bytes -= std::min(st.bytes, it->second);
            st.buffers.erase(it);
            st.bufferUsage.erase(id);
            break;
        }
        case ModResource::Texture: {
            if (st.targets.contains(id) || (id && st.targets.contains(id - 1) && st.targets.at(id - 1).depth))
                return HubStatus::BadArguments;
            const auto it = st.textures.find(id);
            if (it == st.textures.end())
                return HubStatus::NotFound;
            st.bytes -= std::min(st.bytes, it->second);
            st.textures.erase(it);
            break;
        }
        case ModResource::Sampler:
            if (!st.samplers.erase(id))
                return HubStatus::NotFound;
            break;
        case ModResource::Pipeline:
            if (!st.pipelines.erase(id))
                return HubStatus::NotFound;
            break;
        default:
            return HubStatus::BadArguments;
        }
        ModOp op;
        op.kind = ModOp::Kind::Destroy;
        op.plugin = plugin;
        op.id = id;
        op.resource = kind;
        Queue(std::move(op));
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::Submit(const std::string& plugin, const std::string& layer, ModStage stage,
                                int32_t z, bool once, std::span<const uint8_t> stream) {
        if (layer.empty() || layer.size() > 64 || stream.size() > kModMaxStreamBytes ||
            static_cast<uint8_t>(stage) > 2)
            return HubStatus::BadArguments;
        const std::string key = LayerKey(plugin, layer);
        uint32_t submittedGeneration = 0;
        std::shared_ptr<const ModCommandStream> existing;
        {
            std::lock_guard lock(mutex);
            if (!info.available)
                return HubStatus::Unavailable;
            submittedGeneration = generation;
            const auto it = layers.find(key);
            if (it != layers.end())
                existing = it->second.stream;
        }
        if (existing && std::ranges::equal(existing->bytes, stream)) {
            std::lock_guard lock(mutex);
            if (!info.available || generation != submittedGeneration)
                return HubStatus::Unavailable;
            const auto it = layers.find(key);
            if (it != layers.end() && it->second.stream == existing) {
                if (it->second.stage != stage || it->second.z != z || it->second.once != once) {
                    InvalidateLayers(it->second.stage);
                    InvalidateLayers(stage);
                    it->second.stage = stage;
                    it->second.z = z;
                    it->second.once = once;
                }
                return HubStatus::Ok;
            }
        }
        auto decoded = std::make_shared<ModCommandStream>(std::vector<uint8_t>(stream.begin(), stream.end()));
        stream::Reader reader(std::span<const uint8_t>(decoded->bytes.data(), decoded->bytes.size()));
        if (!reader.valid())
            return HubStatus::BadArguments;
        stream::Command command;
        while (reader.next(command)) {
            stream::BindTexture binding;
            if (command.op == stream::Cmd::BindTexture && command.read(binding) &&
                binding.texture == kModWorldDepth)
                decoded->samplesWorldDepth = true;
            decoded->commands.push_back(command);
        }
        if (!reader.complete())
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        if (!info.available || generation != submittedGeneration)
            return HubStatus::Unavailable;
        if (!layers.contains(key)) {
            uint32_t mine = 0;
            for (const auto& l : layers)
                mine += l.second.plugin == plugin ? 1 : 0;
            if (mine >= kModMaxLayers)
                return HubStatus::Limit;
        }
        ModLayer l;
        l.plugin = plugin;
        l.name = layer;
        l.stage = stage;
        l.z = z;
        l.once = once;
        l.stream = std::move(decoded);
        if (const auto it = layers.find(key); it != layers.end()) {
            l.visible = it->second.visible;
            InvalidateLayers(it->second.stage);
        }
        InvalidateLayers(stage);
        layers[key] = std::move(l);
        State(plugin);
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::SetVisibility(const std::string& plugin, const std::vector<std::string>& names,
                                       bool visible) {
        if (names.empty() || names.size() > kModMaxLayers)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        std::vector<ModLayer*> selected;
        for (const auto& name : names) {
            if (name.empty() || name.size() > 64)
                return HubStatus::BadArguments;
            auto it = layers.find(LayerKey(plugin, name));
            if (it == layers.end() || it->second.plugin != plugin)
                return HubStatus::NotFound;
            if (std::ranges::contains(selected, &it->second))
                return HubStatus::BadArguments;
            selected.push_back(&it->second);
        }
        for (auto* layer : selected) {
            if (layer->visible == visible)
                continue;
            layer->visible = visible;
            InvalidateLayers(layer->stage);
        }
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::MoveLayer(const std::string& plugin, const std::string& name, ModStage stage,
                                   int32_t z) {
        if (name.empty() || name.size() > 64 || static_cast<uint8_t>(stage) > 2)
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        auto it = layers.find(LayerKey(plugin, name));
        if (it == layers.end() || it->second.plugin != plugin)
            return HubStatus::NotFound;
        auto& layer = it->second;
        if (layer.stage != stage || layer.z != z) {
            InvalidateLayers(layer.stage);
            layer.stage = stage;
            layer.z = z;
            InvalidateLayers(stage);
        }
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::OrderLayers(const std::string& plugin, const std::vector<std::string>& names,
                                     int32_t firstZ) {
        if (names.empty() || names.size() > kModMaxLayers ||
            firstZ > INT32_MAX - static_cast<int32_t>(names.size() - 1))
            return HubStatus::BadArguments;
        std::lock_guard lock(mutex);
        std::vector<ModLayer*> ordered;
        for (const auto& name : names) {
            if (name.empty() || name.size() > 64)
                return HubStatus::BadArguments;
            auto it = layers.find(LayerKey(plugin, name));
            if (it == layers.end() || it->second.plugin != plugin)
                return HubStatus::NotFound;
            auto* layer = &it->second;
            if ((!ordered.empty() && ordered.front()->stage != layer->stage) ||
                std::ranges::contains(ordered, layer))
                return HubStatus::BadArguments;
            ordered.push_back(layer);
        }
        for (size_t i = 0; i < ordered.size(); ++i)
            ordered[i]->z = firstZ + static_cast<int32_t>(i);
        InvalidateLayers(ordered.front()->stage);
        return HubStatus::Ok;
    }

    HubStatus ModGpuHub::ClearLayer(const std::string& plugin, const std::string& layer) {
        std::lock_guard lock(mutex);
        const auto it = layers.find(LayerKey(plugin, layer));
        if (it == layers.end())
            return HubStatus::NotFound;
        InvalidateLayers(it->second.stage);
        layers.erase(it);
        return HubStatus::Ok;
    }

    std::vector<std::string> ModGpuHub::TakeErrors(const std::string& plugin) {
        std::lock_guard lock(mutex);
        const auto p = plugins.find(plugin);
        if (p == plugins.end())
            return {};
        std::vector<std::string> out;
        out.swap(p->second.errors);
        return out;
    }

    void ModGpuHub::Error(const std::string& plugin, std::string message) {
        std::lock_guard lock(mutex);
        PluginState& st = State(plugin);
        if (st.errors.size() >= kMaxErrors)
            st.errors.erase(st.errors.begin());
        if (message.size() > 300)
            message.resize(300);
        st.errors.push_back(std::move(message));
    }

    void ModGpuHub::PushReadback(ModReadback readback) {
        std::lock_guard lock(mutex);
        if (readbacks.size() >= kMaxReadbacks)
            readbacks.erase(readbacks.begin());
        readbacks.push_back(std::move(readback));
    }

    void ModGpuHub::TakeReadbacks(std::vector<ModReadback>& out) {
        std::lock_guard lock(mutex);
        for (ModReadback& r : readbacks)
            out.push_back(std::move(r));
        readbacks.clear();
    }

    void ModGpuHub::TakeResets(std::vector<std::pair<std::string, uint32_t>>& out) {
        std::lock_guard lock(mutex);
        for (auto& r : resets)
            out.push_back(std::move(r));
        resets.clear();
    }

    void ModGpuHub::ForgetLocked(const std::string& plugin) {
        for (auto it = layers.begin(); it != layers.end();) {
            if (it->second.plugin == plugin) {
                InvalidateLayers(it->second.stage);
                it = layers.erase(it);
            } else
                ++it;
        }
        plugins.erase(plugin);
    }

    void ModGpuHub::DropPlugin(const std::string& plugin) {
        std::lock_guard lock(mutex);
        if (!plugins.contains(plugin) && std::ranges::none_of(layers, [&](const auto& l) {
                return l.second.plugin == plugin;
            }))
            return;
        ForgetLocked(plugin);
        ModOp op;
        op.kind = ModOp::Kind::DropPlugin;
        op.plugin = plugin;
        op.generation = generation;
        ops.push_back(std::move(op));
        pendingOps.store(true, std::memory_order_release);
    }

    bool ModGpuHub::HasPlugin(const std::string& plugin) const {
        std::lock_guard lock(mutex);
        return plugins.contains(plugin);
    }

    std::vector<std::string> ModGpuHub::Plugins() const {
        std::lock_guard lock(mutex);
        std::vector<std::string> out;
        for (const auto& p : plugins)
            out.push_back(p.first);
        for (const auto& l : layers)
            if (!plugins.contains(l.second.plugin))
                out.push_back(l.second.plugin);
        return out;
    }

    void ModGpuHub::RendererUp(const ModDeviceInfo& device) {
        std::lock_guard lock(mutex);
        info = device;
        info.available = true;
    }

    void ModGpuHub::RendererDown() {
        std::lock_guard lock(mutex);
        generation++;
        for (const auto& p : plugins)
            resets.emplace_back(p.first, generation);
        plugins.clear();
        layers.clear();
        layerCache = {};
        layerFlags.store(0, std::memory_order_release);
        ops.clear();
        pendingOps.store(false, std::memory_order_release);
        readbacks.clear();
        info.available = false;
    }

    void ModGpuHub::SetScreen(uint32_t width, uint32_t height, uint8_t targetFormat) {
        std::lock_guard lock(mutex);
        info.width = width;
        info.height = height;
        info.targetFormat = targetFormat;
    }

    void ModGpuHub::Drain(std::vector<ModOp>& out) {
        if (!pendingOps.load(std::memory_order_acquire)) {
            out.clear();
            return;
        }
        std::lock_guard lock(mutex);
        out.swap(ops);
        ops.clear();
        pendingOps.store(false, std::memory_order_release);
    }

    unsigned ModGpuHub::LayerFlags() const {
        unsigned flags = layerFlags.load(std::memory_order_acquire);
        if (flags != dirtyLayers)
            return flags;
        std::lock_guard lock(mutex);
        flags = 0;
        for (const auto& entry : layers) {
            const auto& layer = entry.second;
            if (!layer.visible)
                continue;
            flags |= 1u << static_cast<unsigned>(layer.stage);
            if (layer.stage == ModStage::UnderHud && layer.stream && layer.stream->samplesWorldDepth)
                flags |= worldDepth;
        }
        layerFlags.store(flags, std::memory_order_release);
        return flags;
    }

    bool ModGpuHub::NeedsWorldDepth() const {
        return (LayerFlags() & worldDepth) != 0;
    }

    bool ModGpuHub::AnyLayers() const {
        return LayerFlags() != 0;
    }

    std::shared_ptr<const ModGpuHub::LayerList> ModGpuHub::SnapshotLayers(ModStage stage) {
        static const auto empty = std::make_shared<const LayerList>();
        const auto idx = static_cast<size_t>(stage);
        if (idx >= layerCache.size() || !(LayerFlags() & (1u << idx)))
            return empty;
        std::lock_guard lock(mutex);
        auto& cache = layerCache[idx];
        if (cache)
            return cache;
        auto snapshot = std::make_shared<LayerList>();
        bool consumedOnce = false;
        for (auto it = layers.begin(); it != layers.end();) {
            if (!it->second.visible || it->second.stage != stage) {
                ++it;
                continue;
            }
            snapshot->push_back(it->second);
            if (it->second.once) {
                consumedOnce = true;
                layerFlags.store(dirtyLayers, std::memory_order_release);
                it = layers.erase(it);
            } else
                ++it;
        }
        const auto order = [](const ModLayer& a, const ModLayer& b) {
            if (a.z != b.z)
                return a.z < b.z;
            if (a.plugin != b.plugin)
                return a.plugin < b.plugin;
            return a.name < b.name;
        };
        std::ranges::sort(*snapshot, order);
        // One-shot layers appear in exactly one snapshot. Retained layers can
        // be shared directly with the renderer until a submission changes them.
        if (!consumedOnce)
            cache = snapshot->empty() ? empty : std::shared_ptr<const LayerList>(snapshot);
        return snapshot;
    }

    void ModGpuHub::Layers(ModStage stage, std::vector<ModLayer>& out) {
        auto snapshot = SnapshotLayers(stage);
        const bool append = !out.empty();
        out.insert(out.end(), snapshot->begin(), snapshot->end());
        if (append)
            std::ranges::sort(out, [](const ModLayer& a, const ModLayer& b) {
                if (a.z != b.z)
                    return a.z < b.z;
                if (a.plugin != b.plugin)
                    return a.plugin < b.plugin;
                return a.name < b.name;
            });
    }
}
