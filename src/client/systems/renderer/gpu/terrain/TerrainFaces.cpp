#include "client/systems/renderer/gpu/terrain/TerrainFaces.hpp"
#include "client/systems/renderer/gpu/terrain/Buffers.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

namespace perlin::gpu {
    using namespace terrain;

    namespace {
        constexpr uint32_t kReset = 0, kSplit = 1, kEarly = 2, kLate = 3;
        constexpr uint32_t kGroupFaces = 64, kGroupThreads = 64, kMaxDispatch = 65535;
        constexpr uint64_t kBindAlignment = 256;
        constexpr uint64_t kDrawBytes = 2 * sizeof(conduit::draw_indexed_indirect_command);

        struct FaceParams {
            float clipRow[4][4];
            float camera[4];
            uint32_t depthWidth, depthHeight, hizLevels, pad;
            float cameraRest[4];
            uint32_t hizOffsets[16];
        };
        static_assert(sizeof(FaceParams) == 176, "FaceParams must match terrain_faces.slang");

        struct FacePush {
            uint32_t mode = 0, page = 0, groupBase = 0, groupLimit = 0;
            uint32_t bucket = 0, commandBase = 0, commandLimit = 0, countIndex = 0;
            uint32_t lateCommands = 0, localIndices = 0, hizValid = 0, vertexWords = 0;
        };
        static_assert(sizeof(FacePush) == 48, "FacePush must match PushData in terrain_faces.slang");

        uint64_t ShownBytes(uint32_t faces) {
            return ((faces / 32 + 1) * sizeof(uint32_t) + kBindAlignment - 1) / kBindAlignment * kBindAlignment;
        }

        uint32_t Threads(uint32_t items) {
            return (items + kGroupThreads - 1) / kGroupThreads;
        }
    }

    uint64_t TerrainFaces::CommandOffset(uint32_t bucket, bool late) {
        return bucket * kDrawBytes + (late ? kDrawBytes / 2 : 0);
    }

    bool TerrainFaces::Init(Gpu& device) {
        gpu = &device;
        conduit::device& dev = gpu->Dev();
        shader = MakeCompute(*gpu, "terrain_faces");
        if (!shader)
            return false;
        const auto cs = conduit::shader_stage::compute;
        using enum conduit::binding_type;
        const conduit::bind_layout_entry entries[] = {
            {0, storage_buffer, cs},    {1, storage_buffer, cs},    {2, storage_buffer, cs},
            {3, storage_buffer, cs},    {4, uniform_buffer, cs},    {5, storage_buffer_rw, cs},
            {6, storage_buffer_rw, cs}, {7, storage_buffer_rw, cs}, {8, storage_buffer_rw, cs},
            {9, storage_buffer, cs},
        };
        const conduit::bind_layout_entry pageEntries[] = {{0, storage_buffer, cs}, {1, storage_buffer_rw, cs}};
        conduit::bind_layout_desc bindings;
        bindings.entries = entries;
        bindings.name = "terrain faces bindings";
        layout = dev.create_bind_layout(bindings);
        bindings.entries = pageEntries;
        bindings.name = "terrain faces page bindings";
        pageLayout = dev.create_bind_layout(bindings);
        if (!layout || !pageLayout)
            return false;
        conduit::pipeline_layout_desc desc;
        desc.sets[0] = layout;
        desc.sets[1] = pageLayout;
        desc.push_constant_bytes = sizeof(FacePush);
        desc.push_constant_stages = cs;
        desc.name = "terrain faces layout";
        pipelineLayout = dev.create_pipeline_layout(desc);
        if (!pipelineLayout)
            return false;
        conduit::compute_pipeline_desc compute;
        compute.compute = shader;
        compute.layout = pipelineLayout;
        compute.name = "terrain_faces";
        pipeline = dev.create_compute_pipeline(compute);
        if (!pipeline)
            return false;
        const uint32_t frames = std::max(1u, gpu->Frames());
        for (uint32_t i = 0; i < frames; i++) {
            conduit::buffer_desc buffer;
            buffer.size = sizeof(FaceParams);
            buffer.usage = conduit::buffer_usage::uniform;
            buffer.memory = conduit::memory_class::upload;
            buffer.name = "terrain faces params";
            paramBuffers.push_back(dev.create_buffer(buffer));
            paramMaps.push_back(paramBuffers.back() ? dev.map(paramBuffers.back()) : nullptr);
            if (!paramMaps.back())
                return false;
        }
        frameGroups.resize(frames);
        return true;
    }

    void TerrainFaces::DropGroups() {
        for (auto& group : frameGroups)
            gpu->Dev().destroy(std::exchange(group, {}));
        for (PageState& state : pages)
            gpu->Dev().destroy(std::exchange(state.group, {}));
    }

    void TerrainFaces::Shutdown() {
        if (!gpu)
            return;
        conduit::device& dev = gpu->Dev();
        DropGroups();
        for (auto* buffer : {&groups, &dispatches, &draws, &indices, &bucketIndices, &shown})
            Drop(*gpu, *buffer);
        for (auto& buffer : paramBuffers)
            Drop(*gpu, buffer);
        dev.destroy(pipeline);
        dev.destroy(pipelineLayout);
        dev.destroy(pageLayout);
        dev.destroy(layout);
        dev.destroy(shader);
        *this = TerrainFaces{};
    }

    bool TerrainFaces::Prepare(std::span<const Page> nextPages, std::span<const Bucket> nextBuckets,
                               const Sections& nextSections) {
        bool same = sections == nextSections && pages.size() == nextPages.size() &&
                    buckets.size() == nextBuckets.size() && !frameGroups.empty() && frameGroups.front();
        for (size_t i = 0; same && i < pages.size(); i++)
            same = pages[i].page == nextPages[i];
        // Chunks come and go all the time. Keep the layout while a bucket still fits in its part.
        for (size_t i = 0; same && i < buckets.size(); i++) {
            Bucket fits = nextBuckets[i];
            if (fits.faces <= buckets[i].faces && buckets[i].faces <= 4 * std::max(fits.faces, 1024u))
                fits.faces = buckets[i].faces;
            same = fits == buckets[i];
        }
        if (same)
            return true;
        DropGroups();
        pages.clear();
        for (const Page& page : nextPages)
            pages.push_back({page, {}, 0, 0});
        buckets.assign(nextBuckets.begin(), nextBuckets.end());
        for (Bucket& bucket : buckets)
            if (bucket.faces)
                bucket.faces = (bucket.faces + bucket.faces / 4 + 1023) / 1024 * 1024;
        sections = nextSections;
        if (Layout())
            return true;
        DropGroups();
        return false;
    }

    bool TerrainFaces::Layout() {
        conduit::device& dev = gpu->Dev();
        using enum conduit::buffer_usage;
        const uint64_t limit = std::min<uint64_t>(gpu->Caps().limits.max_buffer_size, UINT32_MAX);
        const auto ensure = [&](conduit::buffer_handle& buffer, uint64_t& have, uint64_t need,
                                conduit::buffer_usage usage, uint32_t stride, const char* name) {
            need = std::max<uint64_t>(need, 256);
            if (buffer && need <= have && have <= 4 * need)
                return true;
            const uint64_t size = std::min(limit, std::bit_ceil(need));
            if (size < need)
                return false;
            Drop(*gpu, buffer);
            buffer = MakeBuffer(*gpu, size, usage, stride, name);
            have = buffer ? size : 0;
            return static_cast<bool>(buffer);
        };
        std::vector<uint32_t> starts;
        uint64_t indexCount = 0;
        std::vector<uint64_t> groupCounts(pages.size(), 0);
        for (const Bucket& bucket : buckets) {
            starts.push_back(static_cast<uint32_t>(indexCount));
            indexCount += uint64_t{bucket.faces} * 6;
            if (indexCount > UINT32_MAX)
                return false;
            if (bucket.faces)
                groupCounts[bucket.page] += bucket.faces / kGroupFaces + bucket.commands;
        }
        uint64_t groupCount = 0, bits = 0;
        for (size_t i = 0; i < pages.size(); i++) {
            if (groupCounts[i] > kMaxDispatch)
                return false;
            pages[i].groupBase = static_cast<uint32_t>(groupCount);
            pages[i].groupLimit = static_cast<uint32_t>(groupCounts[i]);
            groupCount += groupCounts[i];
            bits += ShownBytes(pages[i].page.faces);
        }
        if (!ensure(groups, groupBytes, groupCount * 8, storage, 8, "terrain face groups") ||
            !ensure(dispatches, dispatchBytes, pages.size() * 12, storage | indirect, 4,
                    "terrain face dispatches") ||
            !ensure(draws, drawBytes, buckets.size() * kDrawBytes, storage | indirect, 4, "terrain face draws") ||
            !ensure(indices, indexBytes, indexCount * 4, storage | index, 4, "terrain shown faces") ||
            !ensure(bucketIndices, bucketBytes, starts.size() * 4, storage | copy_dst, 4,
                    "terrain face buckets") ||
            !ensure(shown, shownBytes, bits, storage, 4, "terrain faces shown last frame"))
            return false;
        void* to = gpu->StageBuffer(bucketIndices, conduit::state::shader_read_other, 0, starts.size() * 4);
        if (!to)
            return false;
        std::memcpy(to, starts.data(), starts.size() * 4);

        for (size_t i = 0; i < frameGroups.size(); i++) {
            const conduit::bind_group_entry entries[] = {
                {0, 0, {sections.early, 0, 0}, {}, {}},
                {1, 0, {sections.late, 0, 0}, {}, {}},
                {2, 0, {sections.counts, 0, 0}, {}, {}},
                {3, 0, {sections.hiz, 0, 0}, {}, {}},
                {4, 0, {paramBuffers[i], 0, sizeof(FaceParams)}, {}, {}},
                {5, 0, {groups, 0, 0}, {}, {}},
                {6, 0, {dispatches, 0, 0}, {}, {}},
                {7, 0, {draws, 0, 0}, {}, {}},
                {8, 0, {indices, 0, 0}, {}, {}},
                {9, 0, {bucketIndices, 0, 0}, {}, {}},
            };
            conduit::bind_group_desc desc;
            desc.layout = layout;
            desc.entries = entries;
            desc.name = "terrain faces group";
            if (!(frameGroups[i] = dev.create_bind_group(desc)))
                return false;
        }
        uint64_t at = 0;
        for (PageState& state : pages) {
            const uint64_t bytes = ShownBytes(state.page.faces);
            if (state.groupLimit) {
                const conduit::bind_group_entry entries[] = {{0, 0, {state.page.vertices, 0, 0}, {}, {}},
                                                             {1, 0, {shown, at, bytes}, {}, {}}};
                conduit::bind_group_desc desc;
                desc.layout = pageLayout;
                desc.entries = entries;
                desc.name = "terrain faces page group";
                if (!(state.group = dev.create_bind_group(desc)))
                    return false;
            }
            at += bytes;
        }
        return true;
    }

    void TerrainFaces::Split(conduit::command_list& list, bool late) {
        const auto count = static_cast<uint32_t>(buckets.size());
        for (uint32_t b = 0; b < count; b++) {
            const Bucket& bucket = buckets[b];
            if (!bucket.faces || !bucket.commands)
                continue;
            const PageState& page = pages[bucket.page];
            FacePush push{.mode = kSplit,
                          .page = bucket.page,
                          .groupBase = page.groupBase,
                          .groupLimit = page.groupLimit,
                          .bucket = b,
                          .commandBase = bucket.commandBase,
                          .commandLimit = bucket.commands,
                          .countIndex = late ? count + b : b,
                          .lateCommands = late,
                          .localIndices = sections.localIndices};
            list.set_bind_group(1, page.group);
            // terrain_cull keeps the solid sections close to the camera apart.
            if (!late && sections.nearCommands && b % 3 == 0) {
                FacePush close = push;
                close.commandBase += sections.nearCommands;
                close.countIndex = 3 * count + b;
                list.push_constants(&close, sizeof close);
                list.dispatch(Threads(bucket.commands), 1, 1);
            }
            list.push_constants(&push, sizeof push);
            list.dispatch(Threads(bucket.commands), 1, 1);
        }
    }

    void TerrainFaces::Test(conduit::command_list& list, uint32_t mode, bool hizValid) {
        for (uint32_t p = 0; p < pages.size(); p++) {
            const PageState& page = pages[p];
            if (!page.group)
                continue;
            const FacePush push{.mode = mode,
                                .page = p,
                                .groupBase = page.groupBase,
                                .groupLimit = page.groupLimit,
                                .hizValid = hizValid,
                                .vertexWords = page.page.vertexBytes / 4};
            list.set_bind_group(1, page.group);
            list.push_constants(&push, sizeof push);
            list.dispatch_indirect(dispatches, uint64_t{p} * 12);
        }
    }

    void TerrainFaces::RecordEarly(conduit::command_list& list, const View& view) {
        FaceParams params{};
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++)
                params.clipRow[row][col] = view.clipFromRelative[col][row];
        for (int axis = 0; axis < 3; axis++) {
            params.camera[axis] = view.camera[axis];
            params.cameraRest[axis] = view.cameraRest[axis];
        }
        params.depthWidth = view.width;
        params.depthHeight = view.height;
        params.hizLevels = view.hizLevels;
        std::ranges::copy(view.hizOffsets, params.hizOffsets);
        const uint32_t slot = gpu->FrameSlot();
        std::memcpy(paramMaps[slot], &params, sizeof params);
        gpu->Dev().flush(paramBuffers[slot], 0, sizeof params);

        using enum conduit::state;
        list.begin_debug_label("terrain faces", 0xFF40C0C0u);
        std::vector<conduit::buffer_barrier> barriers{
            {sections.early, indirect_argument, shader_read_other},
            {sections.counts, indirect_argument, shader_read_other},
            {dispatches, indirect_argument, shader_write},
            {draws, indirect_argument, shader_write},
            {indices, index_buffer, shader_write},
        };
        for (const PageState& page : pages)
            if (page.group)
                barriers.push_back({page.page.vertices, vertex_buffer, shader_read_other});
        list.barrier({}, barriers);
        const std::array history{groups, shown};
        list.uav_barriers({}, history);

        const auto any = std::ranges::find_if(pages, [](const PageState& p) { return bool(p.group); });
        list.set_pipeline(pipeline);
        list.set_bind_group(0, frameGroups[slot]);
        if (any != pages.end()) {
            list.set_bind_group(1, any->group);
            const FacePush reset{.mode = kReset,
                                 .groupLimit = static_cast<uint32_t>(pages.size()),
                                 .commandLimit = static_cast<uint32_t>(buckets.size())};
            list.push_constants(&reset, sizeof reset);
            list.dispatch(Threads(std::max(reset.groupLimit, reset.commandLimit)), 1, 1);
            const std::array cleared{dispatches, draws};
            list.uav_barriers({}, cleared);
            Split(list, false);
            list.uav_barrier(groups);
            list.barrier(conduit::buffer_barrier{dispatches, shader_write, indirect_argument});
            Test(list, kEarly, false);
        }
        const conduit::buffer_barrier toDraw[] = {
            {sections.early, shader_read_other, indirect_argument},
            {sections.counts, shader_read_other, indirect_argument},
            {draws, shader_write, indirect_argument},
            {indices, shader_write, index_buffer},
        };
        // Without any page the dispatches were not written and stay in the state for writing.
        list.barrier({}, toDraw);
        if (any == pages.end())
            list.barrier(conduit::buffer_barrier{dispatches, shader_write, indirect_argument});
        barriers.clear();
        for (const PageState& page : pages)
            if (page.group)
                barriers.push_back({page.page.vertices, shader_read_other, vertex_buffer});
        if (!barriers.empty())
            list.barrier({}, barriers);
        list.end_debug_label();
    }

    void TerrainFaces::RecordLate(conduit::command_list& list, bool hizValid) {
        using enum conduit::state;
        if (std::ranges::none_of(pages, [](const PageState& p) { return bool(p.group); }))
            return;
        list.begin_debug_label("terrain faces late", 0xFF40C0C0u);
        std::vector<conduit::buffer_barrier> barriers{
            {sections.late, indirect_argument, shader_read_other},
            {sections.counts, indirect_argument, shader_read_other},
            {dispatches, indirect_argument, shader_write},
            {draws, indirect_argument, shader_write},
            {indices, index_buffer, shader_write},
        };
        for (const PageState& page : pages)
            if (page.group)
                barriers.push_back({page.page.vertices, vertex_buffer, shader_read_other});
        list.barrier({}, barriers);
        const std::array history{groups, shown};
        list.uav_barriers({}, history);
        list.set_pipeline(pipeline);
        list.set_bind_group(0, frameGroups[gpu->FrameSlot()]);
        Split(list, true);
        list.uav_barrier(groups);
        list.barrier(conduit::buffer_barrier{dispatches, shader_write, indirect_argument});
        Test(list, kLate, hizValid);
        for (conduit::buffer_barrier& barrier : barriers)
            std::swap(barrier.before, barrier.after);
        std::erase_if(barriers, [&](const auto& barrier) { return barrier.buffer == dispatches; });
        list.barrier({}, barriers);
        list.end_debug_label();
    }
}
