#include "client/systems/renderer/gpu/ModGpuRun.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>

namespace perlin::gpu {
    using stream::Cmd;
    ModGpu::Run::Run(ModGpu& gpuIn, PluginResources& resIn, const ModLayer& layer, conduit::command_list* l,
                     const Screen* s)
        : g(gpuIn), res(resIn), plugin(layer.plugin), layerName(layer.name), list(l), screen(s) {}

    ModGpu::Run::Run(ModGpu& gpuIn, PluginResources& resIn, const std::string& pluginIn,
                     const std::string& layerIn)
        : g(gpuIn), res(resIn), plugin(pluginIn), layerName(layerIn) {}

    void ModGpu::Run::Err(const std::string& message) {
        if (collect || errors >= kMaxLayerErrors)
            return;
        errors++;
        g.Report(plugin, "layer " + layerName + ": " + message);
    }

    ModGpu::Texture* ModGpu::Run::Tex(uint32_t id) {
        const auto it = res.textures.find(id);
        return it == res.textures.end() || !it->second.handle ? nullptr : &it->second;
    }

    ModGpu::Buffer* ModGpu::Run::Buf(uint32_t id) {
        const auto it = res.buffers.find(id);
        return it == res.buffers.end() ? nullptr : &it->second;
    }

    void ModGpu::Run::ApplyUses(const Uses& u) {
        for (uint32_t id : u.sampled) {
            Texture* t = Tex(id);
            if (!t || pass.attach.contains(id) || !(t->desc.usage & kUsageSampled))
                continue;
            g.gpu.Transition(*list, t->handle,
                             conduit::is_depth_format(t->format) ? conduit::state::depth_read_sampled
                                                                 : conduit::state::shader_read);
        }
        for (uint32_t id : u.storageTex) {
            Texture* t = Tex(id);
            if (!t || !(t->desc.usage & kUsageStorage))
                continue;
            if (g.gpu.StateOf(t->handle) == conduit::state::shader_write)
                list->uav_barrier(t->handle);
            else
                g.gpu.Transition(*list, t->handle, conduit::state::shader_write);
        }
        for (uint32_t id : u.storageBufRw)
            if (Buffer* b = Buf(id); b && (b->usage & kBufStorage))
                g.UseBuffer(*list, plugin, id, *b, conduit::state::shader_write);
        for (uint32_t id : u.storageBufRo)
            if (Buffer* b = Buf(id); b && (b->usage & kBufStorage))
                g.UseBuffer(*list, plugin, id, *b, conduit::state::shader_read);
        for (uint32_t id : u.vertex)
            if (Buffer* b = Buf(id); b && (b->usage & kBufVertex))
                g.UseBuffer(*list, plugin, id, *b, conduit::state::vertex_buffer);
        for (uint32_t id : u.index)
            if (Buffer* b = Buf(id); b && (b->usage & kBufIndex))
                g.UseBuffer(*list, plugin, id, *b, conduit::state::index_buffer);
        for (uint32_t id : u.indirect)
            if (Buffer* b = Buf(id); b && (b->usage & kBufIndirect))
                g.UseBuffer(*list, plugin, id, *b, conduit::state::indirect_argument);
    }

    void ModGpu::Run::Gather(Uses& u, bool indexed, uint32_t indirectBuffer) {
        if (!pipeline || !pipeline->handle)
            return;
        const auto packIt = res.packs.find(pipeline->desc.pack);
        if (packIt != res.packs.end())
            for (const conduit::texture_slot& s : packIt->second.library.texture_slots())
                if (slots[s.slot].texture)
                    u.sampled.insert(slots[s.slot].texture);
        for (const ModStorageBinding& s : pipeline->desc.storage) {
            const uint32_t resource = storage[s.binding];
            if (!resource)
                continue;
            if (s.kind == 2)
                u.storageTex.insert(resource);
            else if (s.kind == 1)
                u.storageBufRw.insert(resource);
            else
                u.storageBufRo.insert(resource);
        }
        if (!pipeline->compute) {
            for (uint32_t i = 0; i < pipeline->streamCount && i < vbs.size(); i++)
                if (vbs[i].buffer)
                    u.vertex.insert(vbs[i].buffer);
            if (indexed && ib.buffer)
                u.index.insert(ib.buffer);
            if (indirectBuffer)
                u.indirect.insert(indirectBuffer);
        }
    }

    bool ModGpu::Run::PassCompatible() {
        if (pipeline->colorCount != pass.colorCount) {
            Err("the pipeline writes " + std::to_string(pipeline->colorCount) +
                " colour targets but the pass has " + std::to_string(pass.colorCount));
            return false;
        }
        for (uint32_t i = 0; i < pass.colorCount; i++)
            if (pipeline->colors[i] != pass.colors[i]) {
                Err("a pipeline colour format does not match the pass target");
                return false;
            }
        if (pipeline->depth != pass.depth) {
            Err("the pipeline depth format does not match the pass");
            return false;
        }
        if (pipeline->desc.samples != pass.samples) {
            Err("the pipeline sample count does not match the pass");
            return false;
        }
        return true;
    }

    conduit::bind_group_handle ModGpu::Run::ResolveTextures(Pack& pack) {
        conduit::device& dev = g.gpu.Dev();
        GroupKey key;
        const auto& textureSlots = pack.library.texture_slots();
        key.values.reserve(1 + textureSlots.size() * 3);
        key.values.push_back(pack.textureLayout.value);
        std::vector<conduit::bind_group_entry> entries;
        entries.reserve(textureSlots.size() * 2);
        for (const conduit::texture_slot& s : textureSlots) {
            const Slot& b = slots[s.slot];
            conduit::texture_handle handle = s.array ? g.gpu.WhiteArray() : g.gpu.White2D();
            uint32_t layer = 0;
            bool singleLayer = false;
            if (b.texture) {
                Texture* t = Tex(b.texture);
                const bool attached = pass.attach.contains(b.texture) && inPass;
                if (!t)
                    Err("a bound texture does not exist");
                else if (attached)
                    Err("a texture is sampled while it is a target of the same pass");
                else if (!(t->desc.usage & kUsageSampled))
                    Err("a bound texture was not created with the Sampled usage");
                else if (t->desc.samples > 1)
                    Err("a multisampled texture cannot be sampled; resolve it first");
                else if (s.array && t->desc.dim != 1)
                    Err("slot " + s.name + " needs an array texture");
                else if (!s.array && t->desc.dim != 0 && !(t->desc.dim == 1 && b.layer < t->desc.layers))
                    Err("slot " + s.name + " needs a 2D texture");
                else {
                    handle = t->handle;
                    singleLayer = !s.array && t->desc.dim == 1;
                    layer = singleLayer ? b.layer : 0;
                }
            }
            conduit::sampler_handle sampler =
                g.gpu.Sampler(s.unfilterable ? SamplerKind::PointClamp : SamplerKind::LinearClamp);
            if (b.sampler) {
                const auto it = res.samplers.find(b.sampler);
                if (it != res.samplers.end())
                    sampler = it->second;
                else
                    Err("a bound sampler does not exist");
            }
            key.values.push_back(handle.value);
            key.values.push_back(sampler.value);
            key.values.push_back(layer);
            conduit::bind_group_entry t;
            t.binding = s.slot * 2;
            t.texture.texture = handle;
            t.texture.view_dim = s.array ? conduit::texture_dim::tex2d_array : conduit::texture_dim::tex2d;
            if (singleLayer) {
                t.texture.range.base_layer = layer;
                t.texture.range.layer_count = 1;
            }
            entries.push_back(t);
            conduit::bind_group_entry smp;
            smp.binding = s.slot * 2 + 1;
            smp.sampler = sampler;
            entries.push_back(smp);
        }
        conduit::bind_group_handle textures;
        if (const auto it = g.textureGroups.find(key); it != g.textureGroups.end()) {
            textures = it->second;
        } else if (const auto it = g.transientTextureGroups.find(key); it != g.transientTextureGroups.end()) {
            textures = it->second;
        } else {
            conduit::bind_group_desc gd;
            gd.layout = pack.textureLayout;
            gd.entries = entries;
            gd.per_frame = g.textureGroups.size() >= 4096;
            gd.name = "mod textures";
            textures = dev.create_bind_group(gd);
            if (!textures) {
                Err("could not create the texture bind group");
                return {};
            }
            if (g.textureGroups.size() < 4096)
                g.textureGroups.emplace(std::move(key), textures);
            else
                g.transientTextureGroups.emplace(std::move(key), textures);
        }

        return textures;
    }

    conduit::bind_group_handle ModGpu::Run::ResolveStorage() {
        conduit::device& dev = g.gpu.Dev();
        conduit::bind_group_handle storageGroup;
        if (!pipeline->desc.storage.empty()) {
            GroupKey sk;
            sk.values.reserve(1 + pipeline->desc.storage.size() * 2);
            sk.values.push_back(pipeline->storageLayout.value);
            std::vector<conduit::bind_group_entry> se;
            se.reserve(pipeline->desc.storage.size());
            for (const ModStorageBinding& s : pipeline->desc.storage) {
                const uint32_t resource = storage[s.binding];
                if (!resource) {
                    Err("storage binding " + std::to_string(s.binding) + " has nothing bound");
                    return {};
                }
                conduit::bind_group_entry e;
                e.binding = s.binding;
                if (s.kind == 2) {
                    Texture* t = Tex(resource);
                    if (!t || !(t->desc.usage & kUsageStorage)) {
                        Err("storage binding " + std::to_string(s.binding) +
                            " needs a texture with the Storage usage");
                        return {};
                    }
                    e.texture.texture = t->handle;
                    sk.values.push_back(s.binding);
                    sk.values.push_back(t->handle.value);
                } else {
                    Buffer* b = Buf(resource);
                    if (!b || !(b->usage & kBufStorage)) {
                        Err("storage binding " + std::to_string(s.binding) +
                            " needs a buffer with the Storage usage");
                        return {};
                    }
                    e.buffer = {b->handle, 0, 0};
                    sk.values.push_back(s.binding);
                    sk.values.push_back(b->handle.value);
                }
                se.push_back(e);
            }
            if (const auto it = g.storageGroups.find(sk); it != g.storageGroups.end()) {
                storageGroup = it->second;
            } else {
                conduit::bind_group_desc gd;
                gd.layout = pipeline->storageLayout;
                gd.entries = se;
                gd.per_frame = true;
                gd.name = "mod storage";
                storageGroup = dev.create_bind_group(gd);
                if (!storageGroup) {
                    Err("could not create the storage bind group");
                    return {};
                }
                g.storageGroups.emplace(std::move(sk), storageGroup);
            }
        }
        return storageGroup;
    }

    bool ModGpu::Run::BindCommon(bool compute) {
        const auto packIt = res.packs.find(pipeline->desc.pack);
        if (packIt == res.packs.end()) {
            Err("the shader pack of the pipeline was destroyed");
            return false;
        }

        if (uniformDirty || !uniformSlice.data || uploadedUniformBytes != pipeline->uniformBytes) {
            const uint64_t ringBytes = std::max<uint64_t>(256, (pipeline->uniformBytes + 255) / 256 * 256);
            uniformSlice = g.gpu.Ring(ringBytes, 256);
            if (!uniformSlice.data) {
                Err("out of uniform memory");
                return false;
            }
            const auto bytes = std::min<uint32_t>(pipeline->uniformBytes, kUniformMax);
            std::memcpy(uniformSlice.data, uniforms.data(), bytes);
            std::memset(uniformSlice.data + bytes, 0, ringBytes - bytes);
            uploadedUniformBytes = pipeline->uniformBytes;
            uniformDirty = false;
        }
        const RingSlice& ring = uniformSlice;
        const uint32_t offset = static_cast<uint32_t>(ring.offset);

        if (texturesDirty) {
            resolvedTextures = ResolveTextures(packIt->second);
            if (!resolvedTextures)
                return false;
            texturesDirty = false;
        }
        if (storageDirty) {
            resolvedStorage = ResolveStorage();
            if (!pipeline->desc.storage.empty() && !resolvedStorage)
                return false;
            storageDirty = false;
        }
        if (compute || bound.Pipeline(pipeline->handle.value))
            list->set_pipeline(pipeline->handle);
        const auto group = g.gpu.UniformGroup(ring.chunk);
        if (compute || bound.Uniform(group.value, offset))
            list->set_bind_group(0, group, std::span<const uint32_t>(&offset, 1));
        if (compute || bound.Textures(resolvedTextures.value))
            list->set_bind_group(1, resolvedTextures);
        if (resolvedStorage && (compute || bound.Storage(resolvedStorage.value)))
            list->set_bind_group(2, resolvedStorage);
        return true;
    }

    void ModGpu::Run::ResetPassBindings() {
        bound.Reset();
        texturesDirty = storageDirty = true;
    }

    void ModGpu::Run::Draw(bool indexed, uint32_t count, uint32_t instances, uint32_t first,
                           int32_t vertexOffset, uint32_t firstInstance, uint32_t indirectBuffer,
                           uint64_t indirectOffset, uint32_t indirectDraws, uint32_t indirectStride) {
        if (collect) {
            if (gatherDirty || (indexed && !gatheredIndex)) {
                Gather(*collect, indexed, indirectBuffer);
                gatherDirty = false;
                gatheredIndex = indexed;
            } else if (indirectBuffer && pipeline && pipeline->handle && !pipeline->compute) {
                collect->indirect.insert(indirectBuffer);
            }
            return;
        }
        if (!inPass) {
            Err("draw outside of a pass");
            return;
        }
        if (skip)
            return;
        if (!pipeline || !pipeline->handle) {
            Err("draw without a valid pipeline");
            return;
        }
        if (pipeline->compute) {
            Err("a compute pipeline cannot draw");
            return;
        }
        if (!PassCompatible())
            return;
        std::array<Buffer*, 8> vertexBuffers{};
        for (uint32_t i = 0; i < pipeline->streamCount; i++) {
            Buffer* b = vertexBuffers[i] = Buf(vbs[i].buffer);
            if (!b || !(b->usage & kBufVertex) || vbs[i].offset >= b->size) {
                Err("vertex buffer slot " + std::to_string(i) + " is missing or invalid");
                return;
            }
        }
        Buffer* indexBuffer = nullptr;
        if (indexed) {
            indexBuffer = Buf(ib.buffer);
            if (!indexBuffer || !(indexBuffer->usage & kBufIndex) || ib.offset >= indexBuffer->size) {
                Err("indexed draw without a valid index buffer");
                return;
            }
        }
        Buffer* indirect = nullptr;
        if (indirectBuffer) {
            indirect = Buf(indirectBuffer);
            if (!indirect || !(indirect->usage & kBufIndirect) || indirectDraws == 0 ||
                indirectStride < sizeof(conduit::draw_indexed_indirect_command) ||
                (indirectOffset > indirect->size ||
                 static_cast<uint64_t>(indirectDraws) * indirectStride > indirect->size - indirectOffset)) {
                Err("indirect draw needs a buffer with the Indirect usage and a range that fits");
                return;
            }
            if (indirectDraws > 4096 || indirectOffset % 4 || indirectStride % 4) {
                Err("indirect draw count or alignment is out of range");
                return;
            }
        }
        if (!BindCommon(false))
            return;
        for (uint32_t i = 0; i < pipeline->streamCount; i++)
            if (bound.Vertex(i, vertexBuffers[i]->handle.value, vbs[i].offset))
                list->set_vertex_buffer(i, vertexBuffers[i]->handle, vbs[i].offset);
        if (indexed && bound.Index(indexBuffer->handle.value, ib.offset, ibWide))
            list->set_index_buffer(indexBuffer->handle,
                                   ibWide ? conduit::index_type::u32 : conduit::index_type::u16, ib.offset);
        if (profile.epoch) {
            ++profile.drawCommands;
            if (indirect)
                profile.indirectDraws += indirectDraws;
            else
                profile.instances += instances;
        }
        if (indirect) {
            if (g.gpu.Caps().features.multi_draw_indirect || indirectDraws == 1)
                list->draw_indexed_indirect(indirect->handle, indirectOffset, indirectDraws, indirectStride);
            else
                for (uint32_t i = 0; i < indirectDraws; ++i)
                    list->draw_indexed_indirect(
                        indirect->handle, indirectOffset + uint64_t(i) * indirectStride, 1, indirectStride);
        } else if (indexed)
            list->draw_indexed(count, instances, first, vertexOffset, firstInstance);
        else
            list->draw(count, instances, first, firstInstance);
    }

}
