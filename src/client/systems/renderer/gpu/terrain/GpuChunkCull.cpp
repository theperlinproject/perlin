#include "client/systems/renderer/gpu/terrain/GpuChunkCull.hpp"

#include <cmath>
#include <algorithm>
#include <cstring>

namespace perlin::gpu {

    bool GpuChunkCull::Handles(RenderLayer layer) {
        for (RenderLayer l : kLayers)
            if (l == layer)
                return true;
        return false;
    }

    bool GpuChunkCull::Init(Gpu& g) {
        gpu = &g;
        ready = false;
        if (!g.Caps().features.multi_draw_indirect || !g.Caps().features.compute_dispatch ||
            !g.Caps().features.indexed_indirect || g.Caps().limits.max_push_constant_bytes < sizeof(Params))
            return false;
        const conduit::shader_library& library = g.Library();
        const conduit::program_info* info = library.find("chunk_cull");
        if (!info)
            return false;
        const conduit::shader_target target = g.ShaderTarget();
        const auto code = library.code(*info, conduit::shader_stage::compute, target);
        if (code.empty())
            return false;
        conduit::device& dev = g.Dev();
        conduit::shader_desc sd;
        sd.stage = conduit::shader_stage::compute;
        sd.format = conduit::shader_library::format_for(target);
        sd.code = code;
        sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
        sd.name = "chunk_cull";
        shader = dev.create_shader(sd);
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {1, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::compute},
        };
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "chunk cull bindings";
        bindLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = bindLayout;
        pl.push_constant_bytes = sizeof(Params);
        pl.push_constant_stages = conduit::shader_stage::compute;
        pl.name = "chunk cull layout";
        pipelineLayout = dev.create_pipeline_layout(pl);
        conduit::compute_pipeline_desc cp;
        cp.compute = shader;
        cp.layout = pipelineLayout;
        cp.name = "chunk_cull";
        pipeline = dev.create_compute_pipeline(cp);
        ready = shader && bindLayout && pipelineLayout && pipeline && Grow(4096);
        return ready;
    }

    void GpuChunkCull::Shutdown() {
        if (!gpu)
            return;
        conduit::device& dev = gpu->Dev();
        dev.destroy(group);
        gpu->ForgetBuffer(recordBuffer);
        dev.destroy(recordBuffer);
        dev.destroy(commands);
        dev.destroy(pipeline);
        dev.destroy(pipelineLayout);
        dev.destroy(bindLayout);
        dev.destroy(shader);
        *this = GpuChunkCull{};
    }

    bool GpuChunkCull::Grow(uint64_t wanted, bool trim) {
        if (wanted <= capacity && (!trim || capacity <= 4 * std::max<uint64_t>(wanted, 4096)))
            return true;
        const uint64_t limit = std::min<uint64_t>(UINT32_MAX, gpu->Caps().limits.max_buffer_size /
                                                                  sizeof(ChunkMeshStore::CullRecord));
        if (wanted > limit)
            return false;
        uint64_t size = std::min<uint64_t>(trim ? 4096 : capacity ? capacity : 4096, limit);
        while (size < wanted)
            size = std::min(size * 2, limit);
        auto& dev = gpu->Dev();
        conduit::buffer_desc b;
        b.size = size * sizeof(ChunkMeshStore::CullRecord);
        b.usage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        b.memory = conduit::memory_class::gpu_only;
        b.stride = sizeof(ChunkMeshStore::CullRecord);
        b.cross_queue = gpu->Settings().asyncTerrainCompute;
        b.name = "fixed cull records";
        const auto newRecords = dev.create_buffer(b);
        b.size = size * sizeof(conduit::draw_indexed_indirect_command);
        b.usage = conduit::buffer_usage::storage | conduit::buffer_usage::indirect;
        b.stride = 4;
        b.name = "fixed cull commands";
        const auto newCommands = dev.create_buffer(b);
        if (!newRecords || !newCommands) {
            dev.destroy(newRecords);
            dev.destroy(newCommands);
            return wanted <= capacity;
        }
        const conduit::bind_group_entry entries[] = {
            {0, 0, {newRecords, 0, 0}, {}, {}},
            {1, 0, {newCommands, 0, 0}, {}, {}},
        };
        conduit::bind_group_desc bg;
        bg.layout = bindLayout;
        bg.entries = entries;
        bg.name = "fixed cull group";
        const auto newGroup = dev.create_bind_group(bg);
        if (!newGroup) {
            dev.destroy(newRecords);
            dev.destroy(newCommands);
            return wanted <= capacity;
        }
        // Conduit retires resources after submitted work completes; no device-wide idle.
        dev.destroy(group);
        gpu->ForgetBuffer(recordBuffer);
        dev.destroy(recordBuffer);
        dev.destroy(commands);
        group = newGroup;
        recordBuffer = newRecords;
        commands = newCommands;
        capacity = size;
        commandsInitialized = false;
        cacheValid = false;
        return true;
    }

    const std::vector<GpuChunkCull::Bucket>& GpuChunkCull::Buckets(RenderLayer layer) const {
        static const std::vector<Bucket> none;
        for (size_t i = 0; i < kLayers.size(); i++)
            if (kLayers[i] == layer)
                return visibleBuckets[i];
        return none;
    }

    bool GpuChunkCull::Prepare(const ChunkMeshStore& meshes, const Frustum& frustum, float camX, float camZ,
                               int cullRadius, bool caveCulling) {
        dispatchPending = false;
        graphicsRecorded = false;
        if (!ready)
            return false;
        uint32_t dirtyFirst = 0, dirtyEnd = 0;
        const int cameraChunkX = static_cast<int>(std::floor(camX / 16.0f)),
                  cameraChunkZ = static_cast<int>(std::floor(camZ / 16.0f));
        const bool reorder = origin.Follow(cameraChunkX, cameraChunkZ);
        const bool changed = reorder || builtGeneration != meshes.MeshEpoch() || builtCaveEnabled != caveCulling ||
            (caveCulling && builtCave != meshes.CaveEpoch());
        if (changed) {
            const bool rebuild = builtGeneration == ~0ull;
            const bool keep = !rebuild && !reorder && builtCaveEnabled == caveCulling &&
                              (!caveCulling || builtCave == meshes.CaveEpoch());
            const auto kept = [&](uint32_t page) {
                return keep && page < builtPages.size() && builtPages[page] == meshes.PageRevision(page);
            };
            builtGeneration = ~0ull;
            records.swap(previous);
            records.clear();
            OrderCullColumns(
                meshes.ChunkMap(), meshes.LodMap(), ordered,
                [&](uint32_t page) {
                    return !kept(page);
                },
                &origin);
            const auto pages = static_cast<uint32_t>(meshes.Pages());
            for (size_t i = 0; i < kLayers.size(); ++i) {
                visibility[i].resize(pages);
                buckets[i].swap(previousBuckets);
                buckets[i].clear();
                // Buckets are kept in draw order, and the merge below needs page order.
                std::ranges::sort(previousBuckets, {}, &Bucket::page);
                auto old = previousBuckets.begin();
                auto column = ordered.begin();
                for (uint32_t page = 0; page < pages; ++page) {
                    if (kept(page)) {
                        while (old != previousBuckets.end() && old->page < page)
                            ++old;
                        if (old == previousBuckets.end() || old->page != page)
                            continue;
                        const auto from = previous.begin() + old->firstCommand;
                        buckets[i].push_back(
                            {page, static_cast<uint32_t>(records.size()), old->commands, old->distance});
                        records.insert(records.end(), from, from + old->commands);
                        continue;
                    }
                    const auto first = column;
                    while (column != ordered.end() && column->page == page)
                        ++column;
                    if (first == column)
                        continue;
                    meshes.BuildCullRecords(kLayers[i], records, layerBuckets, caveCulling, true,
                                            {first, column});
                    for (const auto& b : layerBuckets) {
                        buckets[i].push_back({b.page, b.first, b.count, first->distance});
                        visibility[i][b.page].Build(
                            std::span<const ChunkMeshStore::CullRecord>(records).subspan(b.first, b.count));
                    }
                }
                // A page is one draw, so pages follow the distance of their nearest column.
                std::ranges::stable_sort(buckets[i], {}, &Bucket::distance);
                // Conservative portable dispatch limit, including DX12's 65535 workgroups.
                if (records.size() > 65535u * 64u)
                    return false;
            }
            const auto oldBuffer = recordBuffer;
            if (!Grow(std::max<uint64_t>(records.size(), 1), trimRequested))
                return false;
            if (trimRequested && records.capacity() > 4 * std::max<size_t>(records.size(), 4096))
                records.shrink_to_fit();
            FixedCullWrites plan;
            plan.Plan(previous, records, rebuild || recordBuffer != oldBuffer);
            // The previous records must correspond to successfully submitted
            // commands. A cancelled upload or a replacement buffer needs a full update.
            if (plan.count && cacheValid && commandsInitialized && !rebuild && recordBuffer == oldBuffer &&
                previous.size() == cachedParams.recordCount) {
                dirtyFirst = static_cast<uint32_t>(plan.ranges[0].first);
                dirtyEnd = static_cast<uint32_t>(plan.ranges[plan.count - 1].end);
            }
            if (trimRequested) {
                decltype(previous)().swap(previous);
                decltype(ordered)().swap(ordered);
            }
            trimRequested = false;
            // The dispatch depends on the record bytes, record count and
            // camera, not the mesh generation. Params below checks the count.
            if (plan.count)
                cacheValid = false;
            constexpr auto stride = sizeof(ChunkMeshStore::CullRecord);
            for (size_t i = 0; i < plan.count; ++i) {
                const auto range = plan.ranges[i];
                const auto bytes = (range.end - range.first) * stride;
                void* out = gpu->StageBuffer(recordBuffer, conduit::state::shader_read_other,
                                             range.first * stride, bytes);
                if (!out)
                    return false;
                std::memcpy(out, records.data() + range.first, bytes);
            }
            builtPages.resize(pages);
            for (uint32_t page = 0; page < pages; ++page)
                builtPages[page] = meshes.PageRevision(page);
            builtGeneration = meshes.MeshEpoch();
            builtCave = meshes.CaveEpoch();
            builtCaveEnabled = caveCulling;
        }
        if (changed || params.cameraChunkX != cameraChunkX || params.cameraChunkZ != cameraChunkZ ||
            params.cullRadius != cullRadius ||
            std::memcmp(params.planes, frustum.planes, sizeof(params.planes)) != 0) {
            for (size_t layer = 0; layer < buckets.size(); ++layer) {
                auto& visible = visibleBuckets[layer];
                visible.clear();
                for (auto bucket : buckets[layer]) {
                    bucket.commands = visibility[layer][bucket.page].Prefix(
                        bucket.commands, frustum.planes, cameraChunkX, cameraChunkZ, cullRadius);
                    if (bucket.commands)
                        visible.push_back(bucket);
                }
            }
        }
        std::memcpy(params.planes, frustum.planes, sizeof(params.planes));
        params.recordCount = static_cast<uint32_t>(records.size());
        params.cullRadius = cullRadius;
        params.cameraChunkX = cameraChunkX;
        params.cameraChunkZ = cameraChunkZ;
        if (records.empty())
            return false;
        dispatchFirst = 0;
        dispatchEnd = params.recordCount;
        if (dirtyEnd && params.cullRadius == cachedParams.cullRadius &&
            params.cameraChunkX == cachedParams.cameraChunkX && params.cameraChunkZ == cachedParams.cameraChunkZ &&
            std::memcmp(params.planes, cachedParams.planes, sizeof(params.planes)) == 0) {
            dispatchFirst = dirtyFirst;
            dispatchEnd = dirtyEnd;
        }
        dispatchPending = !cacheValid || std::memcmp(&params, &cachedParams, sizeof(params)) != 0;
        return true;
    }

    bool GpuChunkCull::TryRecordAsync() {
        if (!ready || !dispatchPending)
            return false;
        const std::array resources{recordBuffer, commands};
        auto* list = gpu->AcquireTerrainCompute(resources, dispatchEnd - dispatchFirst);
        if (!list)
            return false;
        RecordInternal(*list);
        return gpu->SubmitTerrainCompute(*list);
    }

    void GpuChunkCull::Record(conduit::command_list& list) {
        graphicsRecorded = RecordInternal(list);
    }

    void GpuChunkCull::CommitFrame() {
        // Cache only graphics-recorded work, after graphics submission. An
        // async job may have been deferred; do not infer that it completed.
        if (graphicsRecorded) {
            cachedParams = params;
            cacheValid = true;
        }
    }

    bool GpuChunkCull::RecordInternal(conduit::command_list& list) {
        if (!ready || !dispatchPending)
            return false;
        dispatchPending = false;
        // Only a committed graphics dispatch with unchanged record bytes
        // certifies the first index and both base offsets for every slot.
        // Keep this per-dispatch hint out of the camera comparison key.
        auto push = params;
        push.recordBase = dispatchFirst;
        push.recordCount = dispatchEnd;
        push.reuseCommandTail =
            cacheValid && commandsInitialized && params.recordCount <= cachedParams.recordCount;
        cacheValid = false;
        list.set_pipeline(pipeline);
        list.set_bind_group(0, group);
        list.push_constants(&push, sizeof push);
        conduit::gpu_cull_job job;
        job.draws = {commands, 0, params.recordCount};
        job.args_before = commandsInitialized ? conduit::state::indirect_argument : conduit::state::undefined;
        job.groups_x = (dispatchEnd - dispatchFirst + 63) / 64;
        commandsInitialized = conduit::record_gpu_cull(gpu->Dev(), list, job);
        return commandsInitialized;
    }
}
