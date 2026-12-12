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

    namespace {
        buffer_texture_copy ImageRegion(const Gpu::ImageWrite& w, const texture_desc& desc, uint64_t offset) {
            buffer_texture_copy r{};
            r.buffer_offset = offset;
            r.buffer_row_pitch = w.rowBytes;
            r.mip = w.mip;
            r.layer = w.layer;
            if (desc.dim == texture_dim::tex3d) {
                r.z = w.layer;
                r.layer = 0;
            }
            r.x = w.x;
            r.y = w.y;
            r.width = w.width;
            r.height = w.height;
            return r;
        }

        bool TextureWriteLess(const Gpu::ImageWrite* a, const Gpu::ImageWrite* b) {
            return std::tie(a->texture.value, a->mip, a->layer, a->x, a->y) <
                   std::tie(b->texture.value, b->mip, b->layer, b->x, b->y);
        }
        // Each subresource is independent. The sweep handles large disjoint
        // atlas workloads without the old conservative 8192-comparison cutoff.
        bool TextureWritesOverlap(std::span<const Gpu::ImageWrite* const> writes) {
            for (size_t first = 0; first < writes.size();) {
                size_t end = first + 1;
                while (end < writes.size() && writes[end]->mip == writes[first]->mip &&
                       writes[end]->layer == writes[first]->layer)
                    ++end;
                if (submission::OverlappingRects(writes.subspan(first, end - first)))
                    return true;
                first = end;
            }
            return false;
        }

    }
    using namespace upload;
    void Gpu::FlushLiveUploads(command_list& list, fence_op* deferred) {
        if (!settings.asyncLiveUploads || !frameOpen || !liveUploadWindow || !transferFence ||
            list.queue() != queue_type::graphics || !transferReleaseFence ||
            FrameSlot() >= transferSlots.size() || transferValue > UINT64_MAX - 2 ||
            transferReleaseValue == UINT64_MAX || pendingBytes.size() < kMinAsyncBytes)
            return;
        auto& slot = transferSlots[FrameSlot()];
        const uint64_t limit = std::min<uint64_t>(64ull << 20, Caps().limits.max_buffer_size);
        if (slot.used > limit)
            return;
        const uint64_t start = slot.used;
        uint64_t next = start;
        const uint64_t alignment = std::max<uint64_t>(4, Caps().limits.copy_offset_alignment);
        struct BufferCopy {
            const BufferWrite* write;
            uint64_t at;
            bool live;
        };
        struct ImageCopy {
            const ImageWrite* write;
            uint64_t at;
            bool live;
        };
        static thread_local std::vector<const BufferWrite*> bOrder;
        static thread_local std::vector<const ImageWrite*> iOrder;
        static thread_local std::vector<BufferCopy> bCopies;
        static thread_local std::vector<ImageCopy> iCopies;
        static thread_local std::vector<buffer_barrier> bRelease, bBefore, bAfter;
        static thread_local std::vector<texture_barrier> iRelease, iBefore, iAfter;
        bOrder.clear();
        iOrder.clear();
        bCopies.clear();
        iCopies.clear();
        bRelease.clear();
        bBefore.clear();
        bAfter.clear();
        iRelease.clear();
        iBefore.clear();
        iAfter.clear();
        // Migrate an entire resource or keep all its writes on graphics.
        for (const auto& w : bufferWrites)
            bOrder.push_back(&w);
        const auto bufferOrder = [](const BufferWrite* a, const BufferWrite* b) {
            return a->buffer.value < b->buffer.value || (a->buffer == b->buffer && a->offset < b->offset);
        };
        if (!std::is_sorted(bOrder.begin(), bOrder.end(), bufferOrder))
            std::sort(bOrder.begin(), bOrder.end(), bufferOrder);
        const auto reserve = [&](uint64_t bytes, uint64_t align, uint64_t& at) {
            at = AlignUp(next, align);
            if (at > limit || bytes > limit - at)
                return false;
            next = at + bytes;
            return true;
        };
        for (size_t first = 0; first < bOrder.size();) {
            size_t end = first + 1;
            const auto& w = *bOrder[first];
            while (end < bOrder.size() && bOrder[end]->buffer == w.buffer)
                ++end;
            const auto known = bufferStates.find(w.buffer.value);
            const bool live = known != bufferStates.end();
            const auto before = live ? known->second : state::undefined;
            const auto* desc = device->get_desc(w.buffer);
            bool valid = desc && !desc->cross_queue && desc->memory == memory_class::gpu_only &&
                         has(desc->usage, buffer_usage::copy_dst) && TransferReadState(w.state) &&
                         (live ? TransferReadState(before) : freshBuffers.contains(w.buffer.value));
            const auto saved = next;
            const auto savedCopies = bCopies.size();
            uint64_t previousEnd = 0;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& x = *bOrder[i];
                uint64_t at = 0;
                if (x.staged || !x.bytes || ((x.offset | x.bytes) & 3) || x.state != w.state ||
                    x.offset < previousEnd || x.offset > desc->size || x.bytes > desc->size - x.offset ||
                    x.source > pendingBytes.size() || x.bytes > pendingBytes.size() - x.source ||
                    !reserve(x.bytes, 4, at)) {
                    valid = false;
                    break;
                }
                bCopies.push_back({&x, at, live});
                previousEnd = x.offset + x.bytes;
            }
            if (valid) {
                const buffer_barrier toCopy{w.buffer, before, state::copy_dst,
                                            live ? queue_type::graphics : queue_type::copy, queue_type::copy};
                bBefore.push_back(toCopy);
                if (live)
                    bRelease.push_back(toCopy);
                bAfter.push_back(
                    {w.buffer, state::copy_dst, w.state, queue_type::copy, queue_type::graphics});
            } else {
                next = saved;
                bCopies.resize(savedCopies);
            }
            first = end;
        }
        for (const auto& w : imageWrites)
            iOrder.push_back(&w);
        if (!std::is_sorted(iOrder.begin(), iOrder.end(), TextureWriteLess))
            std::sort(iOrder.begin(), iOrder.end(), TextureWriteLess);
        const auto& gran = Caps().limits.copy_image_granularity;
        for (size_t first = 0; first < iOrder.size();) {
            size_t end = first + 1;
            const auto& w = *iOrder[first];
            while (end < iOrder.size() && iOrder[end]->texture == w.texture)
                ++end;
            const auto* desc = device->get_desc(w.texture);
            const auto known = textureStates.find(w.texture.value);
            const auto before = known == textureStates.end() ? state::undefined : known->second;
            const bool live = before != state::undefined;
            bool valid =
                desc && known != textureStates.end() && !desc->cross_queue && desc->samples == 1 &&
                has(desc->usage, texture_usage::sampled) && has(desc->usage, texture_usage::copy_dst) &&
                !has(desc->usage, texture_usage::storage) && !has(desc->usage, texture_usage::color_target) &&
                !has(desc->usage, texture_usage::depth_target) && (!live || before == state::shader_read);
            const auto saved = next;
            const auto savedCopies = iCopies.size();
            const auto fi = desc ? get_format_info(desc->format) : format_info{};
            valid &= !fi.depth && fi.bytes_per_block && fi.block_width && fi.block_height &&
                     (fi.bytes_per_block & (fi.bytes_per_block - 1)) == 0;
            if (valid)
                valid = !TextureWritesOverlap(
                    std::span<const ImageWrite* const>(iOrder).subspan(first, end - first));
            // Vulkan reports granularity in compressed blocks for BC images.
            // DX12's unit granularity also respects the format block boundary.
            const uint64_t gx = uint64_t{gran[0]} * fi.block_width;
            const uint64_t gy = uint64_t{gran[1]} * fi.block_height;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& x = *iOrder[i];
                uint64_t at = 0;
                const uint64_t bytes = x.ByteSize();
                if (x.staged || x.mip >= desc->mips || x.mip >= 32 ||
                    x.layer >= TextureSlices(*desc, x.mip)) {
                    valid = false;
                    break;
                }
                const uint32_t mw = std::max(1u, desc->width >> x.mip),
                               mh = std::max(1u, desc->height >> x.mip);
                if (!x.width || !x.height || x.x > mw || x.width > mw - x.x || x.y > mh ||
                    x.height > mh - x.y || x.blockRows != (x.height - 1) / fi.block_height + 1 ||
                    x.rowBytes <
                        ((uint64_t{x.width} + fi.block_width - 1) / fi.block_width) * fi.bytes_per_block ||
                    x.rowBytes % fi.bytes_per_block || !AlignedRegion(x.x, x.width, mw, gx) ||
                    !AlignedRegion(x.y, x.height, mh, gy) ||
                    (desc->dim == texture_dim::tex3d &&
                     !AlignedRegion(x.layer, 1, TextureSlices(*desc, x.mip), gran[2])) ||
                    x.source > pendingBytes.size() || bytes > pendingBytes.size() - x.source ||
                    !reserve(bytes, std::max<uint64_t>(alignment, fi.bytes_per_block), at)) {
                    valid = false;
                    break;
                }
                iCopies.push_back({&x, at, live});
            }
            if (valid) {
                texture_barrier b{};
                b.texture = w.texture;
                b.before = before;
                b.after = state::copy_dst;
                b.src_queue = live ? queue_type::graphics : queue_type::copy;
                b.dst_queue = queue_type::copy;
                iBefore.push_back(b);
                if (live)
                    iRelease.push_back(b);
                b.before = state::copy_dst;
                b.after = state::shader_read;
                b.src_queue = queue_type::copy;
                b.dst_queue = queue_type::graphics;
                iAfter.push_back(b);
            } else {
                next = saved;
                iCopies.resize(savedCopies);
            }
            first = end;
        }
        // Tiny batches cost more in queue submits than a graphics-list upload.
        if (next - start < kMinAsyncBytes)
            return;
        if (next > slot.size) {
            if (slot.used)
                return;
            buffer_desc bd{};
            bd.size = std::min(limit, std::max<uint64_t>(2ull << 20, AlignUp(next, 1ull << 20)));
            bd.usage = buffer_usage::copy_src;
            bd.memory = memory_class::upload;
            bd.name = "live transfer staging";
            const auto h = device->create_buffer(bd);
            if (!h)
                return;
            auto* data = device->map(h);
            if (!data) {
                device->destroy(h);
                return;
            }
            if (slot.buffer)
                device->destroy(slot.buffer);
            slot = {h, data, bd.size, 0};
        }
        // Fresh destinations can be copied while the preceding graphics frame
        // is still running. A mixed batch otherwise waits for ALL live releases
        // before starting even its independent copies. Split only substantial
        // workloads: one extra submit is not worthwhile for small fresh writes.
        const bool release = !bRelease.empty() || !iRelease.empty();
        uint64_t freshBytes = 0, liveBytes = 0;
        for (const auto& c : bCopies)
            (c.live ? liveBytes : freshBytes) += c.write->bytes;
        for (const auto& c : iCopies)
            (c.live ? liveBytes : freshBytes) += c.write->ByteSize();
        const bool wantSplit = release && freshBytes >= (1ull << 20) && liveBytes >= kMinAsyncBytes;
        // Allocate every required list before recording ownership transitions.
        auto* releaseList = release ? device->acquire_command_list(queue_type::graphics) : nullptr;
        auto* copyList = device->acquire_command_list(queue_type::copy);
        auto* acquireList = deferred ? &list : device->acquire_command_list(queue_type::graphics);
        if ((release && !releaseList) || !copyList || !acquireList)
            return;
        auto* freshList = wantSplit ? device->acquire_command_list(queue_type::copy) : nullptr;
        const bool split = freshList != nullptr;
        StagingCopyRange run;
        const auto copyRun = [&](const StagingCopyRange& r) {
            std::memcpy(slot.data + r.target, &pendingBytes[r.source], r.bytes);
        };
        for (const auto& c : bCopies)
            AppendStagingCopy(run, {c.write->source, c.at, c.write->bytes}, copyRun);
        for (const auto& c : iCopies)
            AppendStagingCopy(run, {c.write->source, c.at, c.write->ByteSize()}, copyRun);
        if (run.bytes)
            copyRun(run);
        device->flush(slot.buffer, start, next - start);

        // Plan disjoint destination groups once. Workers share only immutable
        // descriptors and the staging buffer; a whole texture (including every
        // mip/layer and its ownership handoff) always stays on one worker.
        struct TransferGroup {
            size_t first, end; // cumulative copy count, for balanced partitioning
            size_t begin, finish, barrier;
            bool image;
        };
        static thread_local std::vector<TransferGroup> transferGroups;
        transferGroups.clear();
        size_t work = 0;
        for (size_t first = 0, bi = 0; first < bCopies.size(); ++bi) {
            size_t end = first + 1;
            while (end < bCopies.size() && bCopies[end].write->buffer == bCopies[first].write->buffer)
                ++end;
            transferGroups.push_back({work, work + end - first, first, end, bi, false});
            work += end - first;
            first = end;
        }
        for (size_t first = 0, ii = 0; first < iCopies.size(); ++ii) {
            size_t end = first + 1;
            while (end < iCopies.size() && iCopies[end].write->texture == iCopies[first].write->texture)
                ++end;
            transferGroups.push_back({work, work + end - first, first, end, ii, true});
            work += end - first;
            first = end;
        }
        struct TransferTask {
            std::span<const TransferGroup> groups;
            std::span<const BufferCopy> buffers;
            std::span<const ImageCopy> images;
            std::span<const buffer_barrier> bIn, bOut;
            std::span<const texture_barrier> iIn, iOut;
            buffer_handle source;
            conduit::device* dev;
        };
        const auto recordTask = [](command_list& cmd, void* ptr) noexcept {
            const auto& task = *static_cast<const TransferTask*>(ptr);
            // Scratch belongs to the recording thread, not the submission thread.
            static thread_local std::vector<buffer_barrier> beforeB, afterB;
            static thread_local std::vector<texture_barrier> beforeI, afterI;
            static thread_local std::vector<buffer_texture_copy> regions;
            beforeB.clear();
            afterB.clear();
            beforeI.clear();
            afterI.clear();
            for (const auto& group : task.groups) {
                if (group.image) {
                    beforeI.push_back(task.iIn[group.barrier]);
                    afterI.push_back(task.iOut[group.barrier]);
                } else {
                    beforeB.push_back(task.bIn[group.barrier]);
                    afterB.push_back(task.bOut[group.barrier]);
                }
            }
            cmd.barrier(beforeI, beforeB);
            for (const auto& group : task.groups) {
                if (group.image) {
                    regions.clear();
                    const auto tex = task.images[group.begin].write->texture;
                    const auto* desc = task.dev->get_desc(tex);
                    for (size_t i = group.begin; i < group.finish; ++i) {
                        const auto& copy = task.images[i];
                        regions.push_back(ImageRegion(*copy.write, *desc, copy.at));
                    }
                    cmd.copy_buffer_to_texture(tex, task.source, regions);
                } else {
                    submission::CopyRange merged{};
                    const auto emit = [&] {
                        if (merged.bytes)
                            cmd.copy_buffer(merged.dst, merged.dstOffset, merged.src, merged.srcOffset,
                                            merged.bytes);
                    };
                    for (size_t i = group.begin; i < group.finish; ++i) {
                        const auto& copy = task.buffers[i];
                        const submission::CopyRange r{copy.write->buffer, task.source, copy.write->offset,
                                                      copy.at, copy.write->bytes};
                        if (!submission::MergeCopy(merged, r)) {
                            emit();
                            merged = r;
                        }
                    }
                    emit();
                }
            }
            cmd.barrier(afterI, afterB);
        };
        static thread_local std::vector<TransferGroup> batchGroups;
        const auto recordBatch = [&](command_list*& serial, bool live) -> std::span<command_list* const> {
            batchGroups.clear();
            size_t total = 0;
            for (auto group : transferGroups) {
                const bool groupLive = group.image ? iCopies[group.begin].live : bCopies[group.begin].live;
                if (split && groupLive != live)
                    continue;
                group.first = total;
                total += group.finish - group.begin;
                group.end = total;
                batchGroups.push_back(group);
            }
            const auto makeTask = [&](std::span<const TransferGroup> groups) {
                return TransferTask{groups,  bCopies, iCopies,     bBefore,     bAfter,
                                    iBefore, iAfter,  slot.buffer, device.get()};
            };
            if (settings.parallelUploads && batchGroups.size() >= 4 && total >= 32) {
                if (!uploadRecorder)
                    uploadRecorder = std::make_unique<parallel_recorder>(3);
                std::array<submission::WorkRange, 4> ranges{};
                std::array<TransferTask, 4> tasks{};
                std::array<recording_job, 4> jobs{};
                const size_t count =
                    submission::PartitionGroups(std::span<const TransferGroup>(batchGroups), ranges);
                for (size_t i = 0; i < count; ++i) {
                    tasks[i] = makeTask(std::span<const TransferGroup>(batchGroups)
                                            .subspan(ranges[i].first, ranges[i].end - ranges[i].first));
                    jobs[i] = {recordTask, &tasks[i]};
                }
                const auto lists =
                    uploadRecorder->record(*device, queue_type::copy, std::span(jobs).first(count), true);
                if (std::ranges::none_of(lists, [](auto* cmd) {
                        return !cmd;
                    }))
                    return lists;
            }
            auto task = makeTask(batchGroups);
            recordTask(*serial, &task);
            return std::span<command_list* const>(&serial, 1);
        };
        if (split) {
            const auto freshLists = recordBatch(freshList, false);
            // Final copy completion covers every earlier list on this queue.
            device->submit(queue_type::copy, submit_desc{freshLists, {}, {}, false});
        }
        fence_op released{};
        if (release) {
            // On an aliased lane, start compute after the independent fresh
            // copy but BEFORE the live batch waits for its graphics release.
            // Pure fresh batches run before deferred compute at frame start.
            SubmitDeferredTerrainCompute();
            releaseList->barrier(iRelease, bRelease);
            released = {transferReleaseFence, ++transferReleaseValue};
            device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&releaseList, 1),
                                                             {},
                                                             std::span(&released, 1),
                                                             false});
        }
        const auto copyLists = recordBatch(copyList, true);
        // One acquisition for both batches; copy queue FIFO means the last
        // completion covers every preceding copy, including the fresh batch.
        acquireList->barrier(iAfter, bAfter);
        const fence_op copied{transferFence, ++transferValue};
        const auto waits = release ? std::span<const fence_op>(&released, 1) : std::span<const fence_op>{};
        device->submit(queue_type::copy, submit_desc{copyLists, waits, std::span(&copied, 1), false});
        if (deferred)
            *deferred = copied;
        else
            device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&acquireList, 1),
                                                             std::span(&copied, 1),
                                                             {},
                                                             false});
        slot.used = next;
        for (const auto& b : bAfter) {
            bufferStates[b.buffer.value] = b.after;
            freshBuffers.erase(b.buffer.value);
        }
        for (const auto& b : iAfter)
            textureStates[b.texture.value] = b.after;
        // Groups are already sorted by handle. No per-resource hash-node allocations.
        std::erase_if(bufferWrites, [&](const auto& w) {
            const auto it = std::lower_bound(bAfter.begin(), bAfter.end(), w.buffer.value,
                                             [](const buffer_barrier& b, uint32_t id) {
                                                 return b.buffer.value < id;
                                             });
            return it != bAfter.end() && it->buffer == w.buffer;
        });
        std::erase_if(imageWrites, [&](const auto& w) {
            const auto it = std::lower_bound(iAfter.begin(), iAfter.end(), w.texture.value,
                                             [](const texture_barrier& b, uint32_t id) {
                                                 return b.texture.value < id;
                                             });
            return it != iAfter.end() && it->texture == w.texture;
        });
    }

    void Gpu::Flush(command_list& list) {
        FlushImpl(list, nullptr);
    }

    void Gpu::FlushImpl(command_list& list, fence_op* completion) {
        liveUploadWindow = false;
        // Stage before any copy is recorded: if the scatter cannot run in this
        // list, its writes still become ordinary copies of this flush.
        if (!scatterWrites.empty() && !StageScatter(list))
            DemoteAllScatter();
        FlushFreshUploads(list, completion);
        freshBuffers.clear(); // A resource can only be fresh before its first flush/use.
        if (bufferWrites.empty() && imageWrites.empty()) {
            pendingBytes.clear();
            RecordScatter(list);
            return;
        }
        uint64_t align = std::max<uint64_t>(256, Caps().limits.copy_offset_alignment);
        // Both the staging batch start and its GPU base must preserve alignment
        // for formats with non-power-of-two texel sizes (e.g. RGB32).
        for (const auto& w : imageWrites)
            if (!w.staged)
                if (const auto* td = device->get_desc(w.texture))
                    align = std::lcm<uint64_t>(align, std::max(1u, FormatBytes(td->format)));
        constexpr uint64_t kBatchBytes = 32ull << 20;
        struct Batch {
            uint64_t begin, end;
            RingSlice slice;
        };
        static thread_local std::vector<Batch> batches;
        batches.clear();
        {
            static thread_local std::vector<std::pair<uint64_t, uint64_t>> ranges;
            ranges.clear();
            ranges.reserve(bufferWrites.size() + imageWrites.size());
            for (const BufferWrite& w : bufferWrites)
                if (!w.staged)
                    ranges.emplace_back(w.source, w.source + w.bytes);
            for (const ImageWrite& w : imageWrites)
                if (!w.staged)
                    ranges.emplace_back(w.source, w.source + w.ByteSize());
            if (!std::ranges::is_sorted(ranges))
                std::ranges::sort(ranges);
            for (const auto& [from, to] : ranges) {
                // Once async uploads remove writes, large holes can remain in the CPU
                // staging array. Do not upload those holes again to a graphics ring.
                if (batches.empty() || to - batches.back().begin > kBatchBytes ||
                    (from > batches.back().end &&
                     from - batches.back().end > std::max<uint64_t>(4096, align))) {
                    batches.push_back({from / align * align, to, {}});
                    continue;
                }
                batches.back().end = std::max(batches.back().end, to);
            }
        }
        bool lost = false;
        for (Batch& b : batches) {
            b.slice = Ring(b.end - b.begin, align);
            if (!b.slice.data) {
                lost = true;
                Log("gpu", "upload staging of {} MB could not be allocated: those writes are dropped",
                    (b.end - b.begin) >> 20);
                continue;
            }
            std::memcpy(b.slice.data, &pendingBytes[b.begin], b.end - b.begin);
        }
        const auto stagingFor = [&](uint64_t source, conduit::buffer_handle& buffer, uint64_t& offset) {
            const size_t index = submission::FindStagingBatch(std::span<const Batch>(batches), source);
            if (index == batches.size() || !batches[index].slice.data)
                return false;
            const Batch& b = batches[index];
            buffer = b.slice.buffer;
            offset = b.slice.offset + (source - b.begin);
            return true;
        };
        if (lost) {
            bufferWrites.erase(std::remove_if(bufferWrites.begin(), bufferWrites.end(),
                                              [&](const BufferWrite& w) {
                                                  conduit::buffer_handle b;
                                                  uint64_t o = 0;
                                                  return !w.staged && !stagingFor(w.source, b, o);
                                              }),
                               bufferWrites.end());
            imageWrites.erase(std::remove_if(imageWrites.begin(), imageWrites.end(),
                                             [&](const ImageWrite& w) {
                                                 conduit::buffer_handle b;
                                                 uint64_t o = 0;
                                                 return !w.staged && !stagingFor(w.source, b, o);
                                             }),
                              imageWrites.end());
        }

        static thread_local std::vector<buffer_barrier> toCopy, toUse;
        static thread_local std::vector<texture_barrier> texToCopy, texToUse;
        toCopy.clear();
        toUse.clear();
        texToCopy.clear();
        texToUse.clear();
        bufferWrites.erase(std::remove_if(bufferWrites.begin(), bufferWrites.end(),
                                          [&](const BufferWrite& w) {
                                              return device->get_desc(w.buffer) == nullptr;
                                          }),
                           bufferWrites.end());
        imageWrites.erase(std::remove_if(imageWrites.begin(), imageWrites.end(),
                                         [&](const ImageWrite& w) {
                                             return device->get_desc(w.texture) == nullptr;
                                         }),
                          imageWrites.end());
        static thread_local FrameIdSet seenBuffers;
        seenBuffers.Clear();
        for (const BufferWrite& w : bufferWrites) {

            if (!seenBuffers.Insert(w.buffer.value))
                continue;
            const auto known = bufferStates.find(w.buffer.value);
            toCopy.push_back(
                {w.buffer, known == bufferStates.end() ? state::undefined : known->second, state::copy_dst});
            toUse.push_back({w.buffer, state::copy_dst, w.state});
            bufferStates[w.buffer.value] = w.state;
        }
        static thread_local std::vector<texture_handle> touched;
        touched.clear();
        static thread_local FrameIdSet seenTextures;
        seenTextures.Clear();
        for (const ImageWrite& w : imageWrites) {
            if (!seenTextures.Insert(w.texture.value))
                continue;
            touched.push_back(w.texture);
            const state from = StateOf(w.texture);
            texture_barrier b;
            b.texture = w.texture;
            b.before = from;
            b.after = state::copy_dst;
            texToCopy.push_back(b);
            b.before = state::copy_dst;
            b.after = state::shader_read;
            texToUse.push_back(b);
        }
        // Copies to overlapping destinations need a transfer-write dependency,
        // not just submission order on Vulkan. Identify only affected resources;
        // ordinary disjoint terrain uploads keep the coalesced fast path.
        static thread_local std::vector<uint32_t> orderedBuffers, orderedImages;
        orderedBuffers.clear();
        orderedImages.clear();
        if ((Api() == api::vulkan || Api() == api::none) && toCopy.size() < bufferWrites.size()) {
            static thread_local std::vector<const BufferWrite*> byOffset;
            byOffset.clear();
            for (const auto& w : bufferWrites)
                byOffset.push_back(&w);
            const auto less = [](const BufferWrite* a, const BufferWrite* b) {
                return std::tie(a->buffer.value, a->offset) < std::tie(b->buffer.value, b->offset);
            };
            if (!std::is_sorted(byOffset.begin(), byOffset.end(), less))
                std::sort(byOffset.begin(), byOffset.end(), less);
            for (size_t first = 0; first < byOffset.size();) {
                const auto id = byOffset[first]->buffer.value;
                uint64_t endOffset = 0;
                bool overlaps = false;
                size_t i = first;
                for (; i < byOffset.size() && byOffset[i]->buffer.value == id; ++i) {
                    const auto& w = *byOffset[i];
                    overlaps |= w.offset < endOffset;
                    endOffset = std::max(endOffset, w.offset + w.bytes);
                }
                if (overlaps)
                    orderedBuffers.push_back(id);
                first = i;
            }
        }
        if (texToCopy.size() < imageWrites.size()) {
            static thread_local std::vector<const ImageWrite*> byRegion;
            byRegion.clear();
            for (const auto& w : imageWrites)
                byRegion.push_back(&w);
            if (!std::is_sorted(byRegion.begin(), byRegion.end(), TextureWriteLess))
                std::sort(byRegion.begin(), byRegion.end(), TextureWriteLess);
            for (size_t first = 0; first < byRegion.size();) {
                size_t end = first + 1;
                const auto id = byRegion[first]->texture.value;
                while (end < byRegion.size() && byRegion[end]->texture.value == id)
                    ++end;
                if (TextureWritesOverlap(
                        std::span<const ImageWrite* const>(byRegion).subspan(first, end - first)))
                    orderedImages.push_back(id);
                first = end;
            }
        }
        list.barrier(texToCopy, toCopy);
        if (!orderedBuffers.empty())
            seenBuffers.Clear();
        if (!orderedImages.empty())
            seenTextures.Clear();
        // Coalesce adjacent source AND destination ranges without changing write order.
        submission::CopyRange pending{};
        const auto emit = [&] {
            if (pending.bytes)
                list.copy_buffer(pending.dst, pending.dstOffset, pending.src, pending.srcOffset,
                                 pending.bytes);
            pending = {};
        };
        for (const BufferWrite& w : bufferWrites) {
            conduit::buffer_handle from = w.staged;
            uint64_t at = w.source;
            if (!from && !stagingFor(w.source, from, at))
                continue;
            const submission::CopyRange next{w.buffer, from, w.offset, at, w.bytes};
            if (!orderedBuffers.empty() &&
                std::binary_search(orderedBuffers.begin(), orderedBuffers.end(), w.buffer.value)) {
                emit();
                if (!seenBuffers.Insert(w.buffer.value))
                    list.barrier(buffer_barrier{w.buffer, state::copy_dst, state::copy_dst});
                list.copy_buffer(next.dst, next.dstOffset, next.src, next.srcOffset, next.bytes);
                continue;
            }
            if (!submission::MergeCopy(pending, next)) {
                emit();
                pending = next;
            }
        }
        emit();
        // Backend copy calls accept multiple regions. Batch disjoint consecutive
        // writes sharing a source and destination; never batch overlapping regions.
        std::array<buffer_texture_copy, 16> imageBatch{};
        size_t imageCount = 0;
        texture_handle imageTarget{};
        buffer_handle imageSource{};
        const auto emitImages = [&] {
            if (imageCount)
                list.copy_buffer_to_texture(
                    imageTarget, imageSource,
                    std::span<const buffer_texture_copy>(imageBatch.data(), imageCount));
            imageCount = 0;
        };
        for (const ImageWrite& w : imageWrites) {
            conduit::buffer_handle from = w.staged;
            uint64_t at = w.source;
            if (!from && !stagingFor(w.source, from, at))
                continue;
            const auto* td = device->get_desc(w.texture);
            if (!td)
                continue;
            const auto c = ImageRegion(w, *td, at);
            if (!orderedImages.empty() &&
                std::binary_search(orderedImages.begin(), orderedImages.end(), w.texture.value)) {
                emitImages();
                if (!seenTextures.Insert(w.texture.value) && (Api() == api::vulkan || Api() == api::none)) {
                    texture_barrier b{};
                    b.texture = w.texture;
                    b.before = b.after = state::copy_dst;
                    list.barrier(b);
                }
                list.copy_buffer_to_texture(w.texture, from, std::span<const buffer_texture_copy>(&c, 1));
                continue;
            }
            if (imageTarget != w.texture || imageSource != from || imageCount == imageBatch.size()) {
                emitImages();
                imageTarget = w.texture;
                imageSource = from;
            }
            imageBatch[imageCount++] = c;
        }
        emitImages();
        list.barrier(texToUse, toUse);
        for (const texture_handle& t : touched)
            textureStates[t.value] = state::shader_read;
        bufferWrites.clear();
        imageWrites.clear();
        pendingBytes.clear();
        RecordScatter(list);

        // ReclaimUploadMemory shrinks idle staging at frame boundaries instead of
        // reallocating on every large upload.
    }

}
