#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cstring>

namespace perlin {
    namespace {
        constexpr uint32_t kSkinSlotBits = 20;
        constexpr uint32_t kSkinSlotMask = (1u << kSkinSlotBits) - 1;
        constexpr uint64_t kSkinOutMin = 4ull << 20;
    }

    bool RenderContext_rhi::CpuEntityFallback() const {
        static const bool forced = PERLIN_ENV("PERLIN_GPU_ENTITIES") != nullptr;
        return !forced && gpu.Api() != conduit::api::webgpu && deviceTier == conduit::tier::minimal;
    }

    bool RenderContext_rhi::UiPreferCpuSkin(uint32_t vertexCount) {
        static const bool forceGpu =
            PERLIN_ENV("PERLIN_GPU_ENTITIES") != nullptr || PERLIN_ENV("PERLIN_GPU_SKINNING") != nullptr;
        // Prefer the established CPU fallback for small models. The hard
        // per-frame budget leaves the GPU available for dense scenes.
        return initialized && frameOpen && skinning.cpuBudget.Take(vertexCount, forceGpu);
    }

    void RenderContext_rhi::UiReportCpuSkin(uint32_t vertexCount, uint64_t ns) {
        skinning.cpuBudget.Observe(vertexCount, ns);
    }

    bool RenderContext_rhi::EnsureSkinning() {
        if (skinning.pipeline)
            return true;
        if (skinning.failed)
            return false;
        skinning.failed = true;
        static const bool off = PERLIN_ENV("PERLIN_NO_GPU_SKINNING") != nullptr;
        const auto& caps = gpu.Caps();
        if (off || !gpu.RingStorage() || !caps.features.compute_dispatch)
            return false;
        const conduit::shader_target target = gpu.ShaderTarget();
        // WebGPU has no push constants. Keep the native fast path where it is
        // supported, and use the existing CPU pose path on other unsupported backends.
        skinning.uniformParams = gpu.Api() == conduit::api::webgpu;
        if (skinning.uniformParams && target != conduit::shader_target::wgsl) {
            Log("render", "WebGPU shader target mismatch; entities are posed on the cpu");
            return false;
        }
        // Low-end browser devices benefit from avoiding a compute pass and its
        // per-entity binding overhead; never risk an invalid GPU skinning dispatch.
        if (skinning.uniformParams && deviceTier <= conduit::tier::low) {
            Log("render",
                "WebGPU low-tier CPU entity skinning; world rendering remains hardware accelerated");
            return false;
        }
        if (CpuEntityFallback()) {
            Log("render", "minimal-tier device: entities are posed on the cpu");
            return false;
        }
        if (!skinning.uniformParams && caps.limits.max_push_constant_bytes < sizeof(SkinParams))
            return false;
        const char* name = skinning.uniformParams ? "entity_skin_uniform" : "entity_skin";
        const conduit::shader_library& library = gpu.Library();
        const conduit::program_info* info = library.find(name);
        if (!info || library.code(*info, conduit::shader_stage::compute, target).empty()) {
            Log("render", "{} is missing from the shader pack: entities are posed on the cpu", name);
            return false;
        }
        const auto code = library.code(*info, conduit::shader_stage::compute, target);
        conduit::device& dev = gpu.Dev();
        conduit::shader_desc sd;
        sd.stage = conduit::shader_stage::compute;
        sd.format = conduit::shader_library::format_for(target);
        sd.code = code;
        sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
        sd.name = name;
        skinning.shader = dev.create_shader(sd);
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {1, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {2, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::compute},
            {3, conduit::binding_type::uniform_buffer, conduit::shader_stage::compute},
        };
        conduit::bind_layout_desc bl;
        bl.entries = std::span(entries, skinning.uniformParams ? 4u : 3u);
        bl.name = "entity skin bindings";
        skinning.bindLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = skinning.bindLayout;
        if (!skinning.uniformParams) {
            pl.push_constant_bytes = sizeof(SkinParams);
            pl.push_constant_stages = conduit::shader_stage::compute;
        }
        pl.name = "entity skin layout";
        skinning.layout = dev.create_pipeline_layout(pl);
        conduit::compute_pipeline_desc cp;
        cp.compute = skinning.shader;
        cp.layout = skinning.layout;
        cp.name = name;
        skinning.pipeline = skinning.shader && skinning.bindLayout && skinning.layout
                                ? dev.create_compute_pipeline(cp)
                                : conduit::pipeline_handle{};
        skinning.failed = !skinning.pipeline;
        if (skinning.failed)
            Log("render", "gpu entity skinning is unavailable: entities are posed on the cpu");
        else
            Log("render", "entities are posed on the gpu ({})",
                skinning.uniformParams ? "uniform parameters" : "push constants");
        return !skinning.failed;
    }

    bool RenderContext_rhi::EnsureSkinBatch() {
        if (skinning.batchPipeline)
            return true;
        if (skinning.batchAttempted)
            return false;
        skinning.batchAttempted = true;
        if ((gpu.Api() != conduit::api::d3d12 && gpu.Api() != conduit::api::vulkan) ||
            PERLIN_ENV("PERLIN_NO_SKIN_BATCH"))
            return false;
        const auto target = gpu.ShaderTarget();
        const auto& library = gpu.Library();
        const auto* info = library.find("entity_skin_batch");
        if (!info)
            return false;
        const auto code = library.code(*info, conduit::shader_stage::compute, target);
        if (code.empty())
            return false;
        auto& dev = gpu.Dev();
        conduit::shader_desc sd;
        sd.stage = conduit::shader_stage::compute;
        sd.format = conduit::shader_library::format_for(target);
        sd.code = code;
        sd.entry = conduit::shader_library::entry_for(sd.stage, target);
        sd.name = "entity_skin_batch";
        skinning.batchShader = dev.create_shader(sd);
        if (!skinning.batchShader)
            return false;
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {1, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {2, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::compute},
            {3, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
        };
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "batched entity skin bindings";
        skinning.batchBindLayout = dev.create_bind_layout(bl);
        if (!skinning.batchBindLayout)
            return false;
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = skinning.batchBindLayout;
        pl.name = "batched entity skin layout";
        skinning.batchLayout = dev.create_pipeline_layout(pl);
        if (!skinning.batchLayout)
            return false;
        conduit::compute_pipeline_desc cp;
        cp.compute = skinning.batchShader;
        cp.layout = skinning.batchLayout;
        cp.name = "entity_skin_batch";
        skinning.batchPipeline = dev.create_compute_pipeline(cp);
        return static_cast<bool>(skinning.batchPipeline);
    }

    uint32_t RenderContext_rhi::UiCreateSkin(const SkinVertex* vertices, uint32_t vertexCount) {
        if (!initialized || !vertices || vertexCount < 4 || !EnsureSkinning())
            return 0;
        conduit::buffer_desc bd;
        bd.size = static_cast<uint64_t>(vertexCount) * sizeof(SkinVertex);
        bd.usage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        bd.memory = conduit::memory_class::gpu_only;
        bd.stride = sizeof(SkinVertex);
        bd.name = "entity skin";
        const conduit::buffer_handle buffer = gpu.Dev().create_buffer(bd);
        if (!buffer)
            return 0;
        gpu.WriteBuffer(buffer, conduit::state::shader_read, 0, vertices, bd.size);
        uint32_t slot;
        if (!skinning.freeSlots.empty()) {
            slot = skinning.freeSlots.back();
            skinning.freeSlots.pop_back();
        } else {
            if (skinning.skins.size() >= kSkinSlotMask) {
                gpu.Dev().destroy(buffer);
                return 0;
            }
            slot = static_cast<uint32_t>(skinning.skins.size());
            skinning.skins.emplace_back();
        }
        SkinGpu& rec = skinning.skins[slot];
        rec.buffer = buffer;
        rec.count = vertexCount & ~3u;
        rec.used = true;
        rec.recent = {};
        return ((rec.generation & 0xfffu) << kSkinSlotBits) | (slot + 1);
    }

    bool RenderContext_rhi::UiSkinValid(uint32_t skin) const {
        const uint32_t slot = skin & kSkinSlotMask;
        if (slot == 0 || slot > skinning.skins.size())
            return false;
        const SkinGpu& rec = skinning.skins[slot - 1];
        return rec.used && (rec.generation & 0xfffu) == (skin >> kSkinSlotBits);
    }

    void RenderContext_rhi::UiDestroySkin(uint32_t skin) {
        if (!UiSkinValid(skin))
            return;
        SkinGpu& rec = skinning.skins[(skin & kSkinSlotMask) - 1];
        skinning.history.Forget(skin);
        if (initialized)
            gpu.Dev().destroy(rec.buffer);
        rec.buffer = {};
        rec.used = false;
        rec.generation++;
        skinning.freeSlots.push_back((skin & kSkinSlotMask) - 1);
    }

    void RenderContext_rhi::BeginSkinFrame() {
        static const bool noHistory = PERLIN_ENV("PERLIN_NO_SKIN_HISTORY") != nullptr;
        skinning.historyEnabled =
            !noHistory && (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan);
        if (!skinning.historyCommitted || !skinning.historyEnabled)
            skinning.history.Clear();
        skinning.historyCommitted = false;
        skinning.jobs.clear();
        skinning.poseBytes.Reset();
        skinning.cpuBudget.Reset();
        skinning.palettes.Reset();
        const uint64_t previous = skinning.used;
        skinning.used = 0;
        if (!skinning.pipeline)
            return;
        const bool shrink = gpu::BufferShrinkDue(skinning.capacity, previous, skinning.wanted, kSkinOutMin,
                                                 skinning.lowFrames);
        if (!shrink && skinning.wanted <= skinning.capacity)
            return;
        uint64_t size = shrink ? kSkinOutMin : std::max(skinning.capacity, kSkinOutMin);
        const uint64_t wanted = shrink ? std::max(previous * 2, skinning.wanted) : skinning.wanted;
        while (size < wanted && size <= UINT64_MAX / 2)
            size *= 2;
        if (size < wanted || size == skinning.capacity)
            return;
        conduit::buffer_desc bd;
        bd.size = size;
        bd.usage = conduit::buffer_usage::storage | conduit::buffer_usage::vertex;
        bd.memory = conduit::memory_class::gpu_only;
        bd.stride = 4;
        bd.name = "skinned entity vertices";
        const auto next = gpu.Dev().create_buffer(bd);
        if (!next)
            return; // Keep the old working buffer on allocation failure.
        if (skinning.out)
            gpu.Dev().destroy(skinning.out);
        skinning.out = next;
        skinning.history.Clear();
        skinning.capacity = size;
        skinning.wanted = 0;
    }

    uint32_t RenderContext_rhi::UiCreateSkinnedFrameMesh(uint32_t skin, const SkinDraw& draw) {
        if (!initialized || !frameOpen || PackRunning() || !draw.bones || !draw.boneCount ||
            !UiSkinValid(skin) || !skinning.pipeline || !gpu.RingStorage())
            return 0;
        SkinGpu& rec = skinning.skins[(skin & kSkinSlotMask) - 1];
        const uint32_t count = rec.count;
        if (!count)
            return 0;
        const uint64_t bytes = static_cast<uint64_t>(count) * sizeof(UiVertex);
        const uint64_t bonesBytes = static_cast<uint64_t>(std::max(1u, draw.boneCount)) * 64;
        const uint32_t indexCount = count / 4 * 6;
        SkinJob job;
        job.skin = rec.buffer;
        job.skinToken = skin;
        job.bonesBytes = bonesBytes;
        job.boneCount = draw.boneCount;
        SkinParams& p = job.params;
        for (int c = 0; c < 3; c++) {
            for (int r = 0; r < 3; r++)
                p.rot[c][r] = draw.rot[c * 3 + r];
            p.rot[c][3] = 0.0f;
        }
        p.light[0] = draw.light[0];
        p.light[1] = draw.light[1];
        p.light[2] = draw.light[2];
        p.light[3] = draw.shade ? 1.0f : 0.0f;
        std::memcpy(p.tint, draw.tint, sizeof(p.tint));
        p.uv[0] = draw.uvScale[0];
        p.uv[1] = draw.uvScale[1];
        p.uv[2] = draw.uvOffset[0];
        p.uv[3] = draw.uvOffset[1];
        p.count = count;
        p.flat = draw.flat ? 1u : 0u;
        p.outBase = 0;
        p.pad = 0;
        const auto store = [&](const SkinJob& geometry) {
            UiMeshGpu mesh;
            mesh.iCount = indexCount;
            mesh.transient = true;
            mesh.skinned = true;
            std::memcpy(mesh.bounds, draw.bounds, sizeof(mesh.bounds));
            mesh.tv.buffer = skinning.out;
            mesh.tv.offset = uint64_t(geometry.params.outBase) * 4;
            mesh.ti = geometry.indices;
            const uint32_t id = StoreUiMesh(mesh);
            if (id)
                frameUiMeshes.push_back(id);
            return id;
        };
        // A small per-model MRU finds byte-identical poses even if unrelated
        // entities were submitted between them.
        rec.recent.Reset(gpu.FrameNumber());
        if (draw.boneCount) {
            const uint32_t match = rec.recent.Find(skinning.jobs.size(), [&](uint32_t index) {
                const SkinJob& last = skinning.jobs[index];
                if (last.skin != job.skin || last.boneCount != draw.boneCount ||
                    last.bonesBytes != bonesBytes)
                    return false;
                p.outBase = last.params.outBase;
                return std::memcmp(&p, &last.params, sizeof(p)) == 0 &&
                       skinning.poseBytes.Matches(last.poseOffset, draw.bones,
                                                  static_cast<size_t>(bonesBytes));
            });
            if (match != gpu::RecentSkinJobs::missing)
                return store(skinning.jobs[match]);
        }
        if (!skinning.out || skinning.used + bytes > skinning.capacity) {
            skinning.wanted = std::max(skinning.wanted, (skinning.used + bytes) * 2);
            return 0;
        }
        if (bonesBytes > SIZE_MAX)
            return 0;
        const auto paletteBytes = static_cast<size_t>(bonesBytes);
        p.outBase = static_cast<uint32_t>(skinning.used / 4);
        // Native graphics submissions are ordered on the same queue. Keep
        // this fast path off other backends until their reuse is validated.
        job.recorded = skinning.historyEnabled && skinning.history.Matches(skin, p, draw.bones, paletteBytes);
        if (job.recorded) {
            job.poseOffset = skinning.poseBytes.Append(draw.bones, paletteBytes);
        } else {
            const uint64_t align = std::max<uint64_t>(256, gpu.Caps().limits.storage_buffer_alignment);
            const auto found = skinning.palettes.Find(skinning.poseBytes, draw.bones, paletteBytes);
            job.bones = found.slice;
            job.poseOffset = found.offset;
            if (!job.bones.data) {
                job.bones = gpu.Ring(bonesBytes, align);
                if (!job.bones.data || !gpu.RingStorage())
                    return 0;
                std::memcpy(job.bones.data, draw.bones, paletteBytes);
                job.poseOffset = skinning.poseBytes.Append(draw.bones, paletteBytes);
                skinning.palettes.Remember(job.bones, job.poseOffset, paletteBytes);
            }
        }
        if (!gpu.RingStorage())
            return 0;
        job.indices.buffer = meshes.QuadIndicesFor(count / 4);
        if (!job.indices.buffer) {
            job.indices = gpu.IndexRing(static_cast<uint64_t>(indexCount) * sizeof(uint32_t), 4);
            if (!job.indices.data)
                return 0;
            GrowQuadIndices(skinning.quadIndices, indexCount);
            std::memcpy(job.indices.data, skinning.quadIndices.data(),
                        static_cast<size_t>(indexCount) * sizeof(uint32_t));
        }
        if (!job.recorded && skinning.uniformParams) {
            // A separate aligned range for every dispatch. The frame ring is
            // flushed before submission and kept alive until the GPU is done.
            const uint64_t alignment = std::max<uint64_t>(16, gpu.Caps().limits.uniform_buffer_alignment);
            job.uniform = gpu.Ring(sizeof(SkinParams), alignment);
            if (!job.uniform.data)
                return 0;
            std::memcpy(job.uniform.data, &p, sizeof(p));
        }
        const uint32_t id = store(job);
        if (!id)
            return 0;
        if (draw.boneCount && skinning.jobs.size() < gpu::RecentSkinJobs::missing)
            rec.recent.Touch(static_cast<uint32_t>(skinning.jobs.size()));
        skinning.jobs.push_back(job);
        skinning.used += (bytes + 767) / 768 * 768;
        return id;
    }

    void RenderContext_rhi::RecordSkins(conduit::command_list& list) {
        if (!skinning.pipeline || !skinning.out)
            return;
        const auto pending = std::ranges::find_if(skinning.jobs, [](const SkinJob& job) {
            return !job.recorded;
        });
        if (pending == skinning.jobs.end())
            return;
        bool begun = false;
        const auto begin = [&] {
            if (begun)
                return;
            list.begin_debug_label("entity skinning", 0xFF4090C0u);
            list.barrier(conduit::buffer_barrier{skinning.out, conduit::state::vertex_buffer,
                                                 conduit::state::shader_write});
            begun = true;
        };
        const auto recordOne = [&](SkinJob& job) {
            conduit::bind_group_entry entries[4] = {};
            entries[0].binding = 0;
            entries[0].buffer = {job.skin, 0, 0};
            entries[1].binding = 1;
            entries[1].buffer = {job.bones.buffer, job.bones.offset, job.bonesBytes};
            entries[2].binding = 2;
            entries[2].buffer = {skinning.out, 0, 0};
            conduit::bind_group_desc bg;
            if (skinning.uniformParams) {
                entries[3].binding = 3;
                entries[3].buffer = {job.uniform.buffer, job.uniform.offset, sizeof(SkinParams)};
            }
            bg.layout = skinning.bindLayout;
            bg.entries = std::span(entries, skinning.uniformParams ? 4u : 3u);
            bg.per_frame = true;
            bg.name = "entity skin group";
            const auto group = gpu.Dev().create_bind_group(bg);
            if (!group)
                return;
            begin();
            list.set_pipeline(skinning.pipeline);
            list.set_bind_group(0, group);
            if (!skinning.uniformParams)
                list.push_constants(&job.params, sizeof(job.params));
            list.dispatch((job.params.count + 63) / 64, 1, 1);
            job.recorded = true;
        };
        const auto recordBatch = [&](std::span<const uint32_t> batch) {
            if (batch.size() < 2 || batch.size() > 65535)
                return false;
            const auto range = gpu::SkinBonesRange(skinning.batchInputs, batch);
            if (!range.valid)
                return false;
            const auto& first = skinning.jobs[skinning.batchJobs[batch.front()]];
            if ((uint64_t(first.params.count) + 63) / 64 > 65535)
                return false;
            const uint64_t alignment = std::max<uint64_t>(256, gpu.Caps().limits.storage_buffer_alignment);
            const uint64_t bytes = batch.size() * sizeof(SkinParams);
            const auto slice = gpu.Ring(bytes, alignment);
            if (!slice.data || !gpu.RingStorage())
                return false;
            for (size_t i = 0; i < batch.size(); ++i) {
                const auto& job = skinning.jobs[skinning.batchJobs[batch[i]]];
                SkinParams params = job.params;
                params.pad = static_cast<uint32_t>(job.bones.offset - range.offset);
                std::memcpy(slice.data + i * sizeof(params), &params, sizeof(params));
            }
            conduit::bind_group_entry entries[4]{};
            entries[0].binding = 0;
            entries[0].buffer = {first.skin, 0, 0};
            entries[1].binding = 1;
            entries[1].buffer = {first.bones.buffer, range.offset, range.bytes};
            entries[2].binding = 2;
            entries[2].buffer = {skinning.out, 0, 0};
            entries[3].binding = 3;
            entries[3].buffer = {slice.buffer, slice.offset, bytes};
            conduit::bind_group_desc bg;
            bg.layout = skinning.batchBindLayout;
            bg.entries = entries;
            bg.per_frame = true;
            bg.name = "batched entity skin group";
            const auto group = gpu.Dev().create_bind_group(bg);
            if (!group)
                return false;
            begin();
            list.set_pipeline(skinning.batchPipeline);
            list.set_bind_group(0, group);
            list.dispatch((first.params.count + 63) / 64, static_cast<uint32_t>(batch.size()), 1);
            for (auto index : batch)
                skinning.jobs[skinning.batchJobs[index]].recorded = true;
            return true;
        };
        const bool multiple = std::any_of(pending + 1, skinning.jobs.end(), [](const SkinJob& job) {
            return !job.recorded;
        });
        if (multiple && EnsureSkinBatch()) {
            auto& inputs = skinning.batchInputs;
            inputs.clear();
            inputs.reserve(skinning.jobs.size());
            auto& jobs = skinning.batchJobs;
            jobs.clear();
            jobs.reserve(skinning.jobs.size());
            for (uint32_t i = static_cast<uint32_t>(pending - skinning.jobs.begin());
                 i < skinning.jobs.size(); ++i) {
                const auto& job = skinning.jobs[i];
                if (job.recorded)
                    continue;
                jobs.push_back(i);
                inputs.push_back({job.skin.value, job.bones.buffer.value, job.params.count, job.bones.offset,
                                  job.bonesBytes});
            }
            auto& order = skinning.batchOrder;
            gpu::OrderSkinBatches(inputs, order);
            for (size_t i = 0; i < order.size();) {
                size_t end = i + 1;
                while (end < order.size() && end - i < 65535 &&
                       gpu::SameSkinBatch(inputs[order[i]], inputs[order[end]]))
                    ++end;
                const auto batch = std::span<const uint32_t>(order).subspan(i, end - i);
                if (!recordBatch(batch))
                    for (auto index : batch)
                        recordOne(skinning.jobs[jobs[index]]);
                i = end;
            }
        } else {
            for (auto it = pending; it != skinning.jobs.end(); ++it)
                if (!it->recorded)
                    recordOne(*it);
        }
        if (begun) {
            list.barrier(conduit::buffer_barrier{skinning.out, conduit::state::shader_write,
                                                 conduit::state::vertex_buffer});
            list.end_debug_label();
        }
    }

    void RenderContext_rhi::CommitSkinFrame() {
        skinning.history.BeginCommit();
        if (skinning.historyEnabled && !gpu.Dev().lost()) {
            for (const auto& job : skinning.jobs)
                if (job.recorded && UiSkinValid(job.skinToken))
                    skinning.history.Remember(job.skinToken, job.params, job.poseOffset,
                                              static_cast<size_t>(job.bonesBytes));
            skinning.history.EndCommit(skinning.poseBytes);
        } else {
            skinning.history.Clear();
        }
        skinning.historyCommitted = true;
        skinning.jobs.clear();
        skinning.palettes.Reset();
    }

    void RenderContext_rhi::DestroySkinning() {
        if (!initialized)
            return;
        auto& dev = gpu.Dev();
        for (SkinGpu& rec : skinning.skins)
            if (rec.used)
                dev.destroy(rec.buffer);
        dev.destroy(skinning.batchPipeline);
        dev.destroy(skinning.batchLayout);
        dev.destroy(skinning.batchBindLayout);
        dev.destroy(skinning.batchShader);
        dev.destroy(skinning.pipeline);
        dev.destroy(skinning.layout);
        dev.destroy(skinning.bindLayout);
        dev.destroy(skinning.shader);
        dev.destroy(skinning.out);
        std::vector<SkinGpu> keep = std::move(skinning.skins);
        skinning = Skinning{};
        for (SkinGpu& rec : keep) {
            rec.buffer = {};
            rec.used = false;
            rec.generation++;
        }
        skinning.skins = std::move(keep);
        for (uint32_t i = 0; i < skinning.skins.size(); i++)
            skinning.freeSlots.push_back(i);
    }
}
