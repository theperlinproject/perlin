#include "client/systems/renderer/gpu/transfer/UploadRegions.hpp"
#include "client/systems/renderer/gpu/UiTexturePolicy.hpp"
#include "render/UiPrimitives.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/StagingCopyRuns.hpp"
#include <filesystem>

#include "util/Log.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <numeric>
#include <limits>
namespace perlin::gpu {
    using namespace conduit;
    using namespace upload;
    bool Gpu::ScatterSupported() {
        if (!device)
            return false; // decided once a device exists; Shutdown resets the decision
        if (scatter.supported >= 0)
            return scatter.supported == 1;
        scatter.supported = 0;
        if ((Api() != api::d3d12 && Api() != api::vulkan) || std::getenv("PERLIN_NO_TEXTURE_SCATTER") ||
            !Caps().features.compute_dispatch || !ringStorage || SeparateIndexBuffers() ||
            Caps().limits.max_push_constant_bytes < 4 * sizeof(uint32_t) ||
            !has(Caps().format_support(format::rgba8_unorm), format_use::storage))
            return false;
        const program_info* info = library.find("atlas_scatter");
        if (!info)
            return false;
        const auto code = library.code(*info, shader_stage::compute, target);
        if (code.empty())
            return false;
        shader_desc sd;
        sd.stage = shader_stage::compute;
        sd.format = shader_library::format_for(target);
        sd.code = code;
        sd.entry = shader_library::entry_for(shader_stage::compute, target);
        sd.name = "atlas_scatter";
        scatter.shader = device->create_shader(sd);
        const bind_layout_entry entries[] = {
            {0, binding_type::storage_buffer, shader_stage::compute},
            {1, binding_type::storage_texture_rw, shader_stage::compute, 1, texture_dim::tex2d_array},
        };
        bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "texture scatter bindings";
        if (scatter.shader)
            scatter.bindLayout = device->create_bind_layout(bl);
        pipeline_layout_desc pl;
        pl.sets[0] = scatter.bindLayout;
        pl.push_constant_bytes = 4 * sizeof(uint32_t);
        pl.push_constant_stages = shader_stage::compute;
        pl.name = "texture scatter layout";
        if (scatter.bindLayout)
            scatter.layout = device->create_pipeline_layout(pl);
        compute_pipeline_desc cp;
        cp.compute = scatter.shader;
        cp.layout = scatter.layout;
        cp.name = "atlas_scatter";
        if (scatter.layout)
            scatter.pipeline = device->create_compute_pipeline(cp);
        if (!scatter.pipeline || device->get_pipeline_status(scatter.pipeline) == pipeline_status::failed) {
            DestroyScatterPipeline();
            scatter.supported = 0;
            Log("gpu", "texture scatter unavailable; animated textures use copies");
            return false;
        }
        scatter.supported = 1;
        return true;
    }

    void Gpu::DestroyScatterPipeline() {
        if (device) {
            if (scatter.pipeline)
                device->destroy(scatter.pipeline);
            if (scatter.layout)
                device->destroy(scatter.layout);
            if (scatter.bindLayout)
                device->destroy(scatter.bindLayout);
            if (scatter.shader)
                device->destroy(scatter.shader);
        }
        scatter = {};
    }

    texture_usage Gpu::ScatterUsage() {
        return ScatterSupported() ? texture_usage::storage : texture_usage::none;
    }

    void Gpu::ScatterTexture(texture_handle texture, uint32_t layer, uint32_t x, uint32_t y, uint32_t width,
                             uint32_t height, const void* rgba, uint32_t rowBytes, uint32_t mip) {
        const texture_desc* td = device && texture ? device->get_desc(texture) : nullptr;
        const uint32_t pitch = rowBytes ? rowBytes : width * 4;
        bool eligible = td && rgba && scatter.supported == 1 && td->format == format::rgba8_unorm &&
                        has(td->usage, texture_usage::storage) && td->samples == 1 &&
                        (td->dim == texture_dim::tex2d_array || td->dim == texture_dim::tex2d) &&
                        mip < td->mips && layer < TextureSlices(*td, mip) && width && height &&
                        pitch >= width * 4;
        if (eligible) {
            const uint32_t mw = std::max(1u, td->width >> mip), mh = std::max(1u, td->height >> mip);
            eligible = mw <= kScatterMaxExtent && mh <= kScatterMaxExtent && x < mw && y < mh &&
                       width <= mw - x && height <= mh - y;
        }
        // Pending copies to this texture must land first: keep the whole texture on copies.
        for (size_t i = 0; eligible && i < imageWrites.size(); ++i)
            eligible = imageWrites[i].texture != texture;
        const ScatterWrite w{texture.value, mip, layer, x, y, width, height, scatterTexels.size()};
        if (eligible) {
            // Stores of one dispatch are unordered; overlapping writes keep their order as copies.
            const bool overlaps = std::ranges::any_of(scatterWrites, [&](const ScatterWrite& other) {
                return ScatterWritesOverlap(w, other);
            });
            if (overlaps) {
                DemoteScatter(texture.value);
                eligible = false;
            }
        }
        if (!eligible) {
            WriteTexture(texture, layer, x, y, width, height, rgba, rowBytes, mip);
            return;
        }
        scatterTexels.resize(w.texel + size_t{width} * height);
        const auto* src = static_cast<const uint8_t*>(rgba);
        for (uint32_t row = 0; row < height; ++row)
            std::memcpy(scatterTexels.data() + w.texel + size_t{row} * width, src + size_t{row} * pitch,
                        size_t{width} * 4);
        scatterWrites.push_back(w);
    }

    void Gpu::DemoteScatter(uint32_t texture) {
        std::vector<ScatterWrite> moved;
        std::erase_if(scatterWrites, [&](const ScatterWrite& w) {
            if (w.texture != texture)
                return false;
            moved.push_back(w);
            return true;
        });
        // The WriteTexture calls below re-enter here with nothing to move; only
        // this call may release the texels it is still reading.
        if (moved.empty())
            return;
        for (const ScatterWrite& w : moved)
            WriteTexture(texture_handle{w.texture}, w.layer, w.x, w.y, w.width, w.height,
                         scatterTexels.data() + w.texel, w.width * 4, w.mip);
        if (scatterWrites.empty())
            scatterTexels.clear();
    }

    void Gpu::DemoteAllScatter() {
        std::vector<ScatterWrite> moved;
        moved.swap(scatterWrites);
        scatterStaged.clear();
        for (const ScatterWrite& w : moved)
            WriteTexture(texture_handle{w.texture}, w.layer, w.x, w.y, w.width, w.height,
                         scatterTexels.data() + w.texel, w.width * 4, w.mip);
        scatterTexels.clear();
    }

    bool Gpu::StageScatter(command_list& list) {
        scatterStaged.clear();
        if (list.queue() != queue_type::graphics || !frameOpen || scatter.supported != 1 || !ringStorage ||
            device->get_pipeline_status(scatter.pipeline) != pipeline_status::ready)
            return false;
        static thread_local std::vector<uint32_t> order;
        static thread_local std::vector<ScatterBatch> batches;
        PlanScatterBatches(scatterWrites, order, batches);
        const uint64_t align = std::max<uint64_t>(256, Caps().limits.storage_buffer_alignment);
        for (const ScatterBatch& batch : batches) {
            const uint64_t bytes = batch.words * sizeof(uint32_t);
            const RingSlice slice = Ring(bytes, align);
            if (!slice.data || !ringStorage) {
                scatterStaged.clear();
                return false;
            }
            PackScatterBatch(batch, order, scatterWrites, scatterTexels,
                             reinterpret_cast<uint32_t*>(slice.data));
            bind_group_entry entries[2]{};
            entries[0].binding = 0;
            entries[0].buffer = {slice.buffer, slice.offset, bytes};
            entries[1].binding = 1;
            entries[1].texture.texture = texture_handle{batch.texture};
            entries[1].texture.range = {batch.mip, 1, 0, 0};
            // A plain 2D texture is written through a one-layer array view.
            entries[1].texture.view_dim = texture_dim::tex2d_array;
            bind_group_desc bg;
            bg.layout = scatter.bindLayout;
            bg.entries = entries;
            bg.per_frame = true;
            bg.name = "texture scatter group";
            const bind_group_handle group = device->create_bind_group(bg);
            if (!group) {
                scatterStaged.clear();
                return false;
            }
            scatterStaged.push_back({batch, group});
        }
        scatterWrites.clear();
        scatterTexels.clear();
        return true;
    }

    void Gpu::RecordScatter(command_list& list) {
        if (scatterStaged.empty())
            return;
        static thread_local std::vector<texture_barrier> toWrite, toRead;
        toWrite.clear();
        toRead.clear();
        for (const ScatterStaged& s : scatterStaged) {
            const texture_handle t{s.batch.texture};
            if (std::ranges::any_of(toWrite, [&](const texture_barrier& b) {
                    return b.texture == t;
                }))
                continue;
            texture_barrier b{};
            b.texture = t;
            b.before = StateOf(t);
            b.after = state::shader_write;
            toWrite.push_back(b);
            b.before = state::shader_write;
            b.after = state::shader_read;
            toRead.push_back(b);
        }
        list.begin_debug_label("texture scatter", 0xFF40C090u);
        list.barrier(toWrite, {});
        list.set_pipeline(scatter.pipeline);
        for (const ScatterStaged& s : scatterStaged) {
            const uint32_t push[4] = {s.batch.count, 0, 0, 0};
            list.set_bind_group(0, s.group);
            list.push_constants(push, sizeof(push));
            list.dispatch((s.batch.maxWidth + kScatterGroupSize - 1) / kScatterGroupSize,
                          (s.batch.maxHeight + kScatterGroupSize - 1) / kScatterGroupSize, s.batch.count);
        }
        list.barrier(toRead, {});
        list.end_debug_label();
        for (const texture_barrier& b : toRead)
            textureStates[b.texture.value] = state::shader_read;
        scatterStaged.clear();
    }
}

namespace perlin::gpu {
    std::vector<std::vector<uint8_t>> Gpu::ReadTextures(std::span<const texture_handle> textures) {
        std::vector<std::vector<uint8_t>> out(textures.size());
        const uint64_t pitchAlign = std::max<uint64_t>(1, Caps().limits.copy_row_pitch_alignment);
        const uint64_t offsetAlign = std::max<uint64_t>(16, Caps().limits.copy_offset_alignment);
        std::vector<std::vector<buffer_texture_copy>> copies(textures.size());
        uint64_t total = 0;
        for (size_t i = 0; i < textures.size(); ++i) {
            const texture_desc* td = textures[i] ? device->get_desc(textures[i]) : nullptr;
            if (!td || td->format != format::rgba8_unorm || td->depth_or_layers != 1 || td->samples != 1 ||
                !ui_texture::PackedBytes(td->width, td->height, td->mips))
                continue;
            for (uint32_t mip = 0; mip < td->mips; ++mip) {
                buffer_texture_copy c{};
                c.mip = mip;
                c.width = ui_texture::MipExtent(td->width, mip);
                c.height = ui_texture::MipExtent(td->height, mip);
                const auto pitch = AlignUp(uint64_t{c.width} * 4, pitchAlign);
                if (pitch > UINT32_MAX)
                    return out;
                c.buffer_row_pitch = static_cast<uint32_t>(pitch);
                total = AlignUp(total, offsetAlign);
                c.buffer_offset = total;
                const uint64_t bytes = pitch * c.height;
                if (bytes > UINT64_MAX - total)
                    return out;
                total += bytes;
                copies[i].push_back(c);
            }
        }
        if (!total)
            return out;
        buffer_desc bd;
        bd.size = total;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        bd.name = "texture snapshot";
        const buffer_handle readback = device->create_buffer(bd);
        if (!readback)
            return out;
        command_list* list = device->acquire_command_list(queue_type::graphics);
        Flush(*list);
        for (size_t i = 0; i < textures.size(); ++i) {
            if (copies[i].empty())
                continue;
            const state resting = StateOf(textures[i]);
            Transition(*list, textures[i], state::copy_src);
            list->copy_texture_to_buffer(readback, textures[i], copies[i]);
            Transition(*list, textures[i], resting == state::undefined ? state::shader_read : resting);
        }
        FlushRings();
        device->submit(queue_type::graphics, list);
        device->wait_idle();
        device->invalidate(readback, 0, total);
        if (const uint8_t* mapped = device->map(readback)) {
            for (size_t i = 0; i < textures.size(); ++i) {
                if (copies[i].empty())
                    continue;
                const auto& base = copies[i].front();
                out[i].resize(ui_texture::PackedBytes(base.width, base.height,
                                                      static_cast<uint32_t>(copies[i].size())));
                size_t offset = 0;
                for (const auto& c : copies[i]) {
                    const size_t row = static_cast<size_t>(c.width) * 4;
                    for (uint32_t y = 0; y < c.height; ++y) {
                        std::memcpy(out[i].data() + offset,
                                    mapped + c.buffer_offset + uint64_t{c.buffer_row_pitch} * y, row);
                        offset += row;
                    }
                }
            }
        }
        device->destroy(readback);
        return out;
    }

    std::vector<std::vector<uint8_t>> Gpu::ReadBuffers(std::span<const BufferSource> sources) {
        std::vector<std::vector<uint8_t>> out(sources.size());
        uint64_t total = 0;
        std::vector<uint64_t> at(sources.size());
        for (size_t i = 0; i < sources.size(); i++) {
            at[i] = total;
            if (sources[i].buffer && device->get_desc(sources[i].buffer))
                total += (sources[i].bytes + 255) & ~255ull;
        }
        if (!total)
            return out;
        buffer_desc bd;
        bd.size = total;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        bd.name = "snapshot";
        const buffer_handle readback = device->create_buffer(bd);
        if (!readback)
            return out;
        command_list* list = device->acquire_command_list(queue_type::graphics);
        Flush(*list);
        std::vector<buffer_barrier> toRead, back;
        for (const BufferSource& s : sources) {
            if (!s.buffer || !device->get_desc(s.buffer))
                continue;
            const auto known = bufferStates.find(s.buffer.value);
            const state from = known == bufferStates.end() ? s.resting : known->second;
            toRead.push_back({s.buffer, from, state::copy_src});
            back.push_back({s.buffer, state::copy_src, from});
        }
        list->barrier({}, toRead);
        for (size_t i = 0; i < sources.size(); i++)
            if (sources[i].buffer && device->get_desc(sources[i].buffer))
                list->copy_buffer(readback, at[i], sources[i].buffer, 0, sources[i].bytes);
        list->barrier({}, back);
        FlushRings();
        device->submit(queue_type::graphics, list);
        device->wait_idle();
        device->invalidate(readback, 0, total);
        if (const uint8_t* mapped = device->map(readback))
            for (size_t i = 0; i < sources.size(); i++)
                if (sources[i].buffer && sources[i].bytes && at[i] + sources[i].bytes <= total)
                    out[i].assign(mapped + at[i], mapped + at[i] + sources[i].bytes);
        device->destroy(readback);
        return out;
    }

}
