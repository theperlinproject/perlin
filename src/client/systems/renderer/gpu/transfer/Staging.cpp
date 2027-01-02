#include "client/systems/renderer/gpu/transfer/UploadRegions.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "render/UiPrimitives.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/device/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/transfer/StagingCopyRuns.hpp"
#include <filesystem>

#include "util/Log.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include <algorithm>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <numeric>
#include <limits>
namespace perlin::gpu {
    using namespace conduit;
    namespace upload {
        // The transfer path owns these resources only at the frame-start boundary.
        // Exclude writable GPU resources and resources with unknown ownership.
        bool TransferReadState(state s) {
            return s == state::vertex_buffer || s == state::index_buffer || s == state::shader_read ||
                   s == state::shader_read_other || s == state::shader_read_fragment ||
                   s == state::uniform_buffer || s == state::indirect_argument;
        }

        uint32_t TextureSlices(const texture_desc& desc, uint32_t mip) {
            switch (desc.dim) {
            case texture_dim::cube:
                return 6;
            case texture_dim::tex2d_array:
                return std::max(1u, desc.depth_or_layers);
            case texture_dim::tex3d:
                return std::max(1u, desc.depth_or_layers >> mip);
            default:
                return 1;
            }
        }

        // The public WriteTexture interface describes texel coordinates, with
        // layer denoting Z for volume textures. Staging uses rows of format blocks.
        bool AlignedRegion(uint32_t origin, uint32_t n, uint32_t full, uint64_t step) {
            if (!n || origin > full || n > full - origin)
                return false;
            return step ? origin % step == 0 && (n % step == 0 || n == full - origin)
                        : origin == 0 && n == full;
        }

    }
    using namespace upload;
    static constexpr uint64_t TextureBit(texture_handle texture) {
        return uint64_t{1} << (texture.value * 2654435761u >> 26);
    }

    bind_group_handle Gpu::TextureGroup(const TextureSet& set) {
        if (const auto recent = recentTextureGroups.Find(set))
            return recent;
        const auto remember = [&](bind_group_handle group) {
            recentTextureGroups.Remember(set, group);
            return group;
        };
        RetireForgottenGroups();
        if (const auto it = textureGroups.find(set); it != textureGroups.end())
            return remember(it->second.group);
        auto& entries = textureEntryScratch;
        entries.clear();
        entries.reserve(library.texture_slots().size() * 2);
        if (set.indexedAtlas) {
            if (!indexedTextureLayout || !indexedAtlasTable)
                return {};
            std::array<texture_handle, 4> pages{};
            for (size_t i = 0; i < pages.size(); ++i)
                pages[i] = set.texture[kAtlasSlots[i]];
            if (!indexedAtlasTable->Append(*device, pages, entries))
                return {};
        }
        for (const texture_slot& slot : library.texture_slots()) {
            if (set.indexedAtlas && IsAtlasSlot(slot.slot)) {
                if (slot.slot == 0) {
                    bind_group_entry s{};
                    s.binding = 1;
                    s.sampler = samplers[static_cast<size_t>(set.sampler[0])];
                    entries.push_back(s);
                }
                continue;
            }
            texture_handle tex = set.texture[slot.slot];
            if (!tex)
                tex = slot.array ? whiteArray : white2d;
            bind_group_entry t;
            t.binding = slot.slot * 2;
            t.texture.texture = tex;
            t.texture.view_dim = slot.array ? texture_dim::tex2d_array : texture_dim::tex2d;
            entries.push_back(t);
            bind_group_entry s;
            s.binding = slot.slot * 2 + 1;
            s.sampler = samplers[static_cast<size_t>(set.sampler[slot.slot])];
            entries.push_back(s);
        }
        bind_group_desc gd;
        gd.layout = set.indexedAtlas ? indexedTextureLayout : textureLayout;
        gd.entries = entries;
        gd.name = "textures";
        const bind_group_handle group = device->create_bind_group(gd);
        if (group) {
            uint64_t textures = 0;
            for (const texture_handle& t : set.texture)
                textures |= TextureBit(t);
            textureGroups.emplace(set, CachedTextureGroup{group, textures});
            remember(group);
        }
        return group;
    }

    bool Gpu::RecordArenaCopies(command_list& list, buffer_handle src, std::span<const ArenaCopy> copies) {
        if (!src || copies.empty() || !frameOpen || liveUploadWindow ||
            list.queue() != queue_type::graphics || (Api() != api::vulkan && Api() != api::d3d12))
            return false;
        const auto* source = device->get_desc(src);
        const auto sourceState = bufferStates.find(src.value);
        if (!source || !has(source->usage, buffer_usage::copy_src) || sourceState == bufferStates.end() ||
            sourceState->second != state::vertex_buffer)
            return false;
        const uint64_t sourceBytes = source->size;
        std::unordered_set<uint32_t> destinations;
        std::vector<buffer_barrier> before{{src, state::vertex_buffer, state::copy_src}};
        std::vector<buffer_barrier> after{{src, state::copy_src, state::vertex_buffer}};
        for (const auto& c : copies) {
            if (!c.dst || c.dst == src || !c.bytes || ((c.bytes | c.dstOffset | c.srcOffset) & 3u) ||
                c.srcOffset > sourceBytes || c.bytes > sourceBytes - c.srcOffset)
                return false;
            const auto* dest = device->get_desc(c.dst);
            const auto known = bufferStates.find(c.dst.value);
            if (!dest || !has(dest->usage, buffer_usage::copy_dst) || known == bufferStates.end() ||
                known->second != state::vertex_buffer || c.dstOffset > dest->size ||
                c.bytes > dest->size - c.dstOffset)
                return false;
            if (destinations.insert(c.dst.value).second) {
                before.push_back({c.dst, state::vertex_buffer, state::copy_dst});
                after.push_back({c.dst, state::copy_dst, state::vertex_buffer});
            }
        }
        // A later pending upload must never overwrite the source or reserved
        // destination after its logical address has been changed.
        for (const auto& w : bufferWrites)
            if (w.buffer == src || destinations.contains(w.buffer.value))
                return false;
        list.barrier({}, before);
        conduit::buffer_copy_batch batch(list);
        for (const auto& c : copies)
            batch.add(c.dst, c.dstOffset, src, c.srcOffset, c.bytes);
        batch.flush();
        list.barrier({}, after);
        return true;
    }

    void Gpu::MarkFreshBuffer(buffer_handle buffer) {
        if (settings.asyncFreshUploads && buffer && !bufferStates.contains(buffer.value))
            freshBuffers.insert(buffer.value);
    }

    void Gpu::ForgetBuffer(buffer_handle buffer) {
        freshBuffers.erase(buffer.value);
        bufferStates.erase(buffer.value);
        std::erase_if(bufferWrites, [&](const BufferWrite& w) {
            return w.buffer == buffer;
        });
    }

    void Gpu::ForgetTexture(texture_handle texture) {
        if (texture)
            ++textureLifetimeEpoch;
        recentTextureGroups.ForgetIf([&](const TextureSet& set) {
            return std::ranges::find(set.texture, texture) != set.texture.end();
        });
        forgottenTextures.push_back(texture.value);
        textureStates.Erase(texture.value);
    }

    void Gpu::RetireForgottenGroups() {
        if (forgottenTextures.empty())
            return;
        std::ranges::sort(forgottenTextures);
        uint64_t forgotten = 0;
        for (const uint32_t id : forgottenTextures)
            forgotten |= TextureBit({id});
        for (auto it = textureGroups.begin(); it != textureGroups.end();) {
            const bool uses = (it->second.textures & forgotten) &&
                              std::ranges::any_of(it->first.texture, [&](texture_handle t) {
                                  return (TextureBit(t) & forgotten) &&
                                         std::ranges::binary_search(forgottenTextures, t.value);
                              });
            if (uses) {
                retiredGroups.push_back(it->second.group);
                it = textureGroups.erase(it);
            } else {
                ++it;
            }
        }
        forgottenTextures.clear();
    }

    texture_handle Gpu::CreateSampled(texture_desc desc) {
        desc.usage = desc.usage | texture_usage::sampled | texture_usage::copy_dst | texture_usage::copy_src;
        const texture_handle h = device->create_texture(desc);
        if (h) {
            textureStates.Track(h.value) = state::undefined;
            driverWork.AddTexture();
        }
        return h;
    }

    void Gpu::DestroyTexture(texture_handle texture) {
        if (!texture || !device)
            return;

        imageWrites.erase(std::remove_if(imageWrites.begin(), imageWrites.end(),
                                         [&](const ImageWrite& w) {
                                             return w.texture == texture;
                                         }),
                          imageWrites.end());
        std::erase_if(scatterWrites, [&](const ScatterWrite& w) {
            return w.texture == texture.value;
        });
        ForgetTexture(texture);
        device->destroy(texture);
    }

    void Gpu::WriteBuffer(buffer_handle buffer, state resting, uint64_t byteOffset, const void* data,
                          uint64_t bytes) {
        if (void* out = StageBuffer(buffer, resting, byteOffset, bytes))
            std::memcpy(out, data, bytes);
    }

    void* Gpu::StageTerrain(const Arena& arena, uint64_t offset, uint64_t bytes) {
        const auto stride = arena.ElementBytes();
        const auto buffer = arena.Buffer();
        // Encode only large streaming batches. Preserve the ring fast path
        // for edits and for drivers without raw storage buffer support.
        if (!buffer || bytes < (128u << 10) || bytes > (64u << 20) ||
            (stride != 20 && stride != 24 && stride != 28 && stride != 48) || bytes % (4 * stride) ||
            !PrepareQuadExpansion())
            return StageBuffer(arena, offset, bytes);
        const uint64_t at = AlignUp(pendingBytes.size(), 16);
        pendingBytes.resize(at + bytes);
        TrackPendingPeak();
        driverWork.AddUpload(bytes);
        bufferWrites.push_back({buffer, arena.BarrierState(), offset, bytes, at, {}, false, stride});
        return pendingBytes.data() + at;
    }

    bool Gpu::StageZero(buffer_handle buffer, state resting, uint64_t offset, uint64_t bytes) {
        if (!buffer || !bytes)
            return false;
        if ((Api() == api::vulkan || Api() == api::d3d12) && !((offset | bytes) & 3)) {
            // Keep fills in graphics upload order, including any other
            // writes to this resource during the same flush.
            freshBuffers.erase(buffer.value);
            bufferWrites.push_back({buffer, resting, offset, bytes, 0, {}, true});
            return true;
        }
        void* dest = StageBuffer(buffer, resting, offset, bytes);
        if (!dest)
            return false;
        std::memset(dest, 0, static_cast<size_t>(bytes));
        return true;
    }

    void* Gpu::StageBuffer(buffer_handle buffer, state resting, uint64_t byteOffset, uint64_t bytes) {
        if (!bytes || !buffer)
            return nullptr;
        driverWork.AddUpload(bytes);
        // Keep fresh copy-queue uploads in ordinary CPU memory. Reading mapped
        // write-combined graphics upload memory back on the CPU can be very slow.
        bool mayTransferLive = false;
        if (settings.asyncLiveUploads && liveUploadWindow && TransferReadState(resting)) {
            const auto known = bufferStates.find(buffer.value);
            mayTransferLive = known != bufferStates.end() && TransferReadState(known->second);
            if (mayTransferLive) {
                const auto* desc = device->get_desc(buffer);
                mayTransferLive = desc && desc->memory == memory_class::gpu_only && !desc->cross_queue &&
                                  has(desc->usage, buffer_usage::copy_dst);
            }
        }
        if (frameOpen && bytes >= (16u << 10) && FrameSlot() < rings.size() &&
            !freshBuffers.contains(buffer.value) && !mayTransferLive) {
            const RingSlice slice = Ring(bytes, std::max<uint64_t>(256, Caps().limits.copy_offset_alignment));
            if (slice.data) {
                bufferWrites.push_back({buffer, resting, byteOffset, bytes, slice.offset, slice.buffer});
                return slice.data;
            }
        }
        const uint64_t at = AlignUp(pendingBytes.size(), 16);
        pendingBytes.resize(at + bytes);
        TrackPendingPeak();
        bufferWrites.push_back({buffer, resting, byteOffset, bytes, at});
        return &pendingBytes[at];
    }

    buffer_handle Gpu::CreateStatic(const void* data, uint64_t bytes, buffer_usage usage, const char* name) {
        buffer_desc bd;
        bd.size = AlignUp(bytes, 4);
        bd.usage = usage | buffer_usage::copy_dst;
        bd.memory = memory_class::gpu_only;
        bd.name = name;
        const buffer_handle h = device->create_buffer(bd);
        MarkFreshBuffer(h);
        WriteBuffer(h, has(usage, buffer_usage::index) ? state::index_buffer : state::vertex_buffer, 0, data,
                    bytes);
        return h;
    }

    void Gpu::WriteTexture(texture_handle texture, uint32_t layer, uint32_t x, uint32_t y, uint32_t width,
                           uint32_t height, const void* data, uint32_t rowBytes, uint32_t mip) {
        // A copy must land after the scatter writes queued before it.
        if (!scatterWrites.empty())
            DemoteScatter(texture.value);
        const texture_desc* td = device->get_desc(texture);
        if (!td || !data || mip >= td->mips || mip >= 32 || layer >= TextureSlices(*td, mip) ||
            td->samples != 1)
            return;
        const auto fi = get_format_info(td->format);
        const uint32_t mw = std::max(1u, td->width >> mip), mh = std::max(1u, td->height >> mip);
        if (!fi.bytes_per_block || !fi.block_width || !fi.block_height ||
            !AlignedRegion(x, width, mw, fi.block_width) || !AlignedRegion(y, height, mh, fi.block_height))
            return;
        const uint64_t packed =
            ((uint64_t{width} + fi.block_width - 1) / fi.block_width) * fi.bytes_per_block;
        const uint64_t srcPitch = rowBytes ? rowBytes : packed;
        const uint64_t pitch64 =
            AlignUp(packed, std::lcm<uint64_t>(std::max(1u, Caps().limits.copy_row_pitch_alignment),
                                               fi.bytes_per_block));
        if (srcPitch < packed || pitch64 > UINT32_MAX)
            return;
        const uint32_t pitch = static_cast<uint32_t>(pitch64);
        const uint32_t blockRows = (height - 1) / fi.block_height + 1;
        driverWork.AddUpload(uint64_t{pitch} * blockRows);
        const uint32_t stripRows = std::max<uint32_t>(1, static_cast<uint32_t>((16ull << 20) / pitch));
        // Small layers that follow each other without a gap can go up in one copy.
        const uint64_t alignment = std::lcm<uint64_t>(
            std::max<uint64_t>(CopiesManyLayers() ? 4 : 16, Caps().limits.copy_offset_alignment),
            fi.bytes_per_block);
        // Graphics-only uploads need not make a second CPU copy. Preserve CPU
        // staging for potential dedicated-queue work (do not read back WC memory).
        const bool mayAsync =
            settings.asyncLiveUploads && liveUploadWindow && !td->cross_queue &&
            CopyQueueTakesTextures(Api() == api::d3d12 && Caps().adapter.type == adapter_type::integrated) &&
            has(td->usage, texture_usage::sampled) && !has(td->usage, texture_usage::storage) &&
            !has(td->usage, texture_usage::color_target) && !has(td->usage, texture_usage::depth_target);
        for (uint32_t first = 0; first < blockRows;) {
            const uint32_t rows = std::min(stripRows, blockRows - first);
            const uint64_t bytes = uint64_t{pitch} * rows;
            uint64_t at = 0;
            buffer_handle staged{};
            uint8_t* dest = nullptr;
            if (frameOpen && !mayAsync && bytes >= (16u << 10)) {
                const auto slice = Ring(bytes, alignment);
                if (slice.data) {
                    staged = slice.buffer;
                    at = slice.offset;
                    dest = slice.data;
                }
            }
            if (!dest) {
                at = AlignUp(pendingBytes.size(), alignment);
                if (bytes > pendingBytes.max_size() - std::min<uint64_t>(at, pendingBytes.max_size()))
                    return;
                pendingBytes.resize(at + bytes);
                TrackPendingPeak();
                dest = reinterpret_cast<uint8_t*>(pendingBytes.data()) + at;
            }
            const auto* src = static_cast<const uint8_t*>(data) + uint64_t{first} * srcPitch;
            if (srcPitch == pitch && packed == pitch)
                std::memcpy(dest, src, bytes);
            else
                for (uint32_t row = 0; row < rows; ++row)
                    std::memcpy(dest + uint64_t{row} * pitch, src + uint64_t{row} * srcPitch, packed);
            const uint32_t firstY = first * fi.block_height;
            const uint32_t texelRows =
                static_cast<uint32_t>(std::min<uint64_t>(height - firstY, uint64_t{rows} * fi.block_height));
            imageWrites.push_back(
                {texture, mip, layer, x, y + firstY, width, texelRows, at, pitch, rows, staged});
            first += rows;
        }
    }

    state Gpu::StateOf(texture_handle texture) const {
        return textureStates.Find(texture.value).value_or(state::undefined);
    }

    bool Gpu::HasPendingTextureUpload(texture_handle texture) const {
        return std::ranges::any_of(imageWrites, [texture](const ImageWrite& write) {
            return write.texture == texture;
        });
    }

    void Gpu::SetState(texture_handle texture, conduit::state state) {
        textureStates.Track(texture.value) = state;
    }

    void Gpu::Transition(command_list& list, texture_handle texture, state to) {
        const state from = StateOf(texture);
        if (from == to)
            return;
        texture_barrier b;
        b.texture = texture;
        b.before = from;
        b.after = to;
        list.barrier(b);
        textureStates.Track(texture.value) = to;
    }

    void Gpu::TransitionBatch(command_list& list, std::span<const TextureTransition> transitions) {
        static thread_local std::array<texture_barrier, 64> barriers{};
        size_t count = 0;
        uint64_t occupied = 0;
        const auto flush = [&] {
            if (count)
                list.barrier(std::span<const texture_barrier>(barriers.data(), count), {});
            count = 0;
            occupied = 0;
        };
        for (const auto& t : transitions) {
            if (!t.texture)
                continue;
            auto& current = textureStates.Track(t.texture.value);
            const state from = current;
            if (from == t.to && !t.force)
                continue;
            // Test the full handle only when two transitions share a bit.
            const uint64_t bit = TextureBit(t.texture);
            if (count == barriers.size() ||
                ((occupied & bit) &&
                 std::any_of(barriers.begin(), barriers.begin() + count, [&](const texture_barrier& b) {
                     return b.texture == t.texture;
                 })))
                flush();
            occupied |= bit;
            texture_barrier b{};
            b.texture = t.texture;
            b.before = from;
            b.after = t.to;
            barriers[count++] = b;
            current = t.to;
        }
        flush();
    }

    void Gpu::PlanTransitions(std::span<const TextureTransition> transitions,
                              std::vector<texture_barrier>& barriers) {
        barriers.clear();
        for (const auto& t : transitions) {
            if (!t.texture)
                continue;
            auto& current = textureStates.Track(t.texture.value);
            if (current == t.to && !t.force)
                continue;
            texture_barrier b{};
            b.texture = t.texture;
            b.before = current;
            b.after = t.to;
            barriers.push_back(b);
            current = t.to;
        }
    }

    // Exclusive staging storage is separate from the graphics ring: queue ownership
    // never changes for a mapped upload buffer used by both graphics and copy.
    // Only explicitly marked, never-used destinations may enter this path.
    void Gpu::FlushFreshUploads(command_list& list, fence_op* deferred) {
        if (!frameOpen || freshBuffers.empty() || !transferFence || list.queue() != queue_type::graphics ||
            FrameSlot() >= transferSlots.size() || transferValue == UINT64_MAX)
            return;
        constexpr uint64_t kMinBytes = 256ull << 10, kMaxBytes = 64ull << 20;
        const uint64_t limit = std::min(kMaxBytes, Caps().limits.max_buffer_size);
        auto& slot = transferSlots[FrameSlot()];
        struct Copy {
            const BufferWrite* write;
            const uint8_t* data;
            uint64_t source;
        };
        struct Group {
            buffer_barrier before, after;
            size_t first, end;
        };
        static thread_local std::vector<const BufferWrite*> order;
        static thread_local std::vector<Copy> copies;
        static thread_local std::vector<Group> groups;
        order.clear();
        copies.clear();
        groups.clear();
        // Even before rejecting invalid/overlapping groups, this is an upper
        // bound on transferable bytes. Below the threshold there is no reason
        // to sort writes or build a dedicated copy-queue submission.
        uint64_t candidateBytes = 0;
        for (const auto& w : bufferWrites) {
            if (!freshBuffers.contains(w.buffer.value))
                continue;
            order.push_back(&w);
            candidateBytes += std::min(kMinBytes - candidateBytes, w.bytes);
        }
        if (candidateBytes < kMinBytes || limit < kMinBytes)
            return;
        OrderBufferWrites(order);
        const auto& chunks = rings[FrameSlot()];
        uint64_t bytes = 0;
        for (size_t first = 0; first < order.size();) {
            size_t end = first + 1;
            const auto& w0 = *order[first];
            while (end < order.size() && order[end]->buffer == w0.buffer)
                ++end;
            const buffer_desc* desc = device->get_desc(w0.buffer);
            const size_t beginCopies = copies.size();
            const uint64_t beginBytes = bytes;
            bool valid = desc && desc->memory == memory_class::gpu_only && !desc->cross_queue &&
                         has(desc->usage, buffer_usage::copy_dst) &&
                         !bufferStates.contains(w0.buffer.value) &&
                         (w0.state == state::vertex_buffer || w0.state == state::index_buffer);
            uint64_t previousEnd = 0;
            for (size_t i = first; valid && i < end; ++i) {
                const auto& w = *order[i];
                if (!w.bytes || ((w.bytes | w.offset) & 3) || w.state != w0.state || w.offset < previousEnd ||
                    w.offset > desc->size || w.bytes > desc->size - w.offset || bytes > limit ||
                    w.bytes > limit - bytes) {
                    valid = false;
                    break;
                }
                const uint8_t* data = nullptr;
                if (w.staged) {
                    const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                        return r.buffer == w.staged;
                    });
                    if (ring != chunks.end() && ring->data && w.source <= ring->used &&
                        w.bytes <= ring->used - w.source)
                        data = ring->data + w.source;
                } else if (w.source <= pendingBytes.size() && w.bytes <= pendingBytes.size() - w.source) {
                    data = reinterpret_cast<const uint8_t*>(pendingBytes.data()) + w.source;
                }
                if (!data) {
                    valid = false;
                    break;
                }
                copies.push_back({&w, data, bytes});
                bytes += w.bytes;
                previousEnd = w.offset + w.bytes;
            }
            if (valid) {
                groups.push_back(
                    {{w0.buffer, state::undefined, state::copy_dst, queue_type::copy, queue_type::copy},
                     {w0.buffer, state::copy_dst, w0.state, queue_type::copy, queue_type::graphics},
                     beginCopies,
                     copies.size()});
            } else {
                copies.resize(beginCopies);
                bytes = beginBytes;
            }
            first = end;
        }
        if (bytes < kMinBytes || slot.used > limit || bytes > limit - slot.used)
            return;
        const uint64_t needed = slot.used + bytes;
        if (needed > slot.size) {
            // A previous submission may still be reading this slot. Never replace it mid-frame.
            if (slot.used)
                return;
            buffer_desc bd;
            bd.size = TransferCapacity(needed, slot.size, limit);
            bd.usage = buffer_usage::copy_src;
            bd.memory = memory_class::upload;
            bd.name = "exclusive copy queue staging";
            const auto h = device->create_buffer(bd);
            if (!h)
                return;
            uint8_t* data = device->map(h);
            if (!data) {
                device->destroy(h);
                return;
            }
            if (slot.buffer)
                device->destroy(slot.buffer);
            slot = {h, data, bd.size, 0};
        }
        // Reserve acquisition before submission: allocation failure cannot leave resources owned by copy.
        auto* acquire = deferred ? &list : device->acquire_command_list(queue_type::graphics);
        if (!acquire)
            return;
        for (auto& c : copies) {
            c.source += slot.used;
            std::memcpy(slot.data + c.source, c.data, c.write->bytes);
        }
        device->flush(slot.buffer, slot.used, bytes);
        static thread_local std::vector<buffer_barrier> before, after;
        before.clear();
        after.clear();
        for (const auto& g : groups) {
            before.push_back(g.before);
            after.push_back(g.after);
        }
        struct Task {
            std::span<const buffer_barrier> before, after;
            std::span<const Copy> copies;
            buffer_handle source;
        };
        const auto recordGroup = [](command_list& cmd, void* context) noexcept {
            const auto& task = *static_cast<const Task*>(context);
            cmd.barrier({}, task.before);
            conduit::buffer_copy_batch batch(cmd);
            for (const auto& c : task.copies)
                batch.add(c.write->buffer, c.write->offset, task.source, c.source, c.write->bytes);
            batch.flush();
            cmd.barrier({}, task.after);
        };
        std::span<command_list* const> lists;
        command_list* serial = nullptr;
        // DX12 tracks resource states at recording time. Keep that path serial.
        // Vulkan lists touch disjoint destinations and only read the shared staging allocation.
        if (settings.parallelUploads && (Api() == api::vulkan || Api() == api::none) && groups.size() >= 4 &&
            copies.size() >= 32) {
            if (!uploadRecorder)
                uploadRecorder = std::make_unique<parallel_recorder>(settings.recordingWorkers);
            // Three workers plus the caller; bound both native command-pool
            // high-water memory and the number of submitted command lists.
            std::array<submission::WorkRange, 4> ranges{};
            std::array<Task, 4> tasks{};
            std::array<recording_job, 4> jobs{};
            const auto count = submission::PartitionGroups(std::span<const Group>(groups), ranges);
            for (size_t i = 0; i < count; ++i) {
                const auto range = ranges[i];
                const size_t first = groups[range.first].first;
                const size_t end = groups[range.end - 1].end;
                tasks[i] = {
                    std::span<const buffer_barrier>(before).subspan(range.first, range.end - range.first),
                    std::span<const buffer_barrier>(after).subspan(range.first, range.end - range.first),
                    std::span<const Copy>(copies).subspan(first, end - first), slot.buffer};
                jobs[i] = {recordGroup, &tasks[i]};
            }
            lists = uploadRecorder->record(*device, queue_type::copy, std::span(jobs).first(count), true);
            if (std::ranges::any_of(lists, [](auto* cmd) {
                    return cmd == nullptr;
                }))
                lists = {};
        }
        if (lists.empty()) {
            serial = device->acquire_command_list(queue_type::copy);
            if (!serial)
                return;
            serial->barrier({}, before);
            conduit::buffer_copy_batch batch(*serial);
            for (const auto& c : copies)
                batch.add(c.write->buffer, c.write->offset, slot.buffer, c.source, c.write->bytes);
            batch.flush();
            serial->barrier({}, after);
            lists = std::span<command_list* const>(&serial, 1);
        }
        acquire->barrier({}, after);
        const fence_op completion{transferFence, ++transferValue};
        device->submit(queue_type::copy, submit_desc{lists, {}, std::span(&completion, 1), false});
        if (deferred)
            *deferred = completion;
        else
            device->submit(queue_type::graphics, submit_desc{std::span<command_list* const>(&acquire, 1),
                                                             std::span(&completion, 1),
                                                             {},
                                                             false});
        slot.used = needed;
        for (const auto& g : groups)
            bufferStates[g.after.buffer.value] = g.after.after;
        if (copies.size() == bufferWrites.size()) {
            bufferWrites.clear();
        } else if (!copies.empty()) {
            std::erase_if(bufferWrites, [&](const BufferWrite& w) {
                const auto it = std::lower_bound(groups.begin(), groups.end(), w.buffer.value,
                                                 [](const Group& g, uint32_t id) {
                                                     return g.after.buffer.value < id;
                                                 });
                return it != groups.end() && it->after.buffer == w.buffer;
            });
        }
    }

    command_list* Gpu::AcquireTerrainCompute(std::span<const buffer_handle> resources, uint32_t workItems) {
        if (!settings.asyncTerrainCompute || !frameOpen || !liveUploadWindow || deferredTerrainCompute ||
            !computeChain.ready() || workItems < 4096 || resources.empty())
            return nullptr;
        for (const auto resource : resources) {
            const auto* desc = device->get_desc(resource);
            if (!desc || !desc->cross_queue)
                return nullptr;
        }
        // If any cull inputs are being modified this frame, the normal graphics
        // dispatch must follow those uploads. No speculative reads or stale data.
        for (const auto& write : bufferWrites)
            if (std::find(resources.begin(), resources.end(), write.buffer) != resources.end())
                return nullptr;
        return device->acquire_command_list(queue_type::compute);
    }

    bool Gpu::SubmitTerrainCompute(command_list& list) {
        if (deferredTerrainCompute || !computeChain.ready() || list.queue() != queue_type::compute)
            return false;
        // On a shared native copy/compute lane, an early compute wait on
        // previous graphics would stall independent fresh copies behind it.
        // Record now (inputs are checked before any flush), but let the
        // upload scheduler place the compute submit at the right boundary.
        if (liveUploadWindow && settings.asyncFreshUploads && pendingBytes.size() >= kMinAsyncBytes &&
            !Caps().features.independent_copy_compute) {
            deferredTerrainCompute = &list;
            return true;
        }
        return computeChain.submit_compute(list);
    }

    void Gpu::SubmitDeferredTerrainCompute() {
        if (!deferredTerrainCompute)
            return;
        auto* list = deferredTerrainCompute;
        deferredTerrainCompute = nullptr;
        if (!computeChain.submit_compute(*list))
            Log("gpu", "could not submit deferred terrain compute");
    }

    void Gpu::SubmitFrameGraphics(command_list& list, fence_op copy) {
        command_list* cmd = &list;
        SubmitFrameGraphics(std::span<command_list* const>(&cmd, 1), copy);
    }

    void Gpu::SubmitFrameGraphics(std::span<command_list* const> lists, fence_op copy) {
        SubmitDeferredTerrainCompute();
        computeChain.submit_graphics(*device, lists, copy);
    }

    bool Gpu::SubmitIndependentGraphics(std::span<command_list* const> lists, fence_op copy) {
        if (!computeChain.pending() || lists.empty())
            return false;
        FlushRingWrites();
        if (!computeChain.submit_independent_graphics(*device, lists, copy))
            return false;
        // Later overlay/mod allocations must not dirty mapped noncoherent memory
        // being read by the submitted prefix. Seal used chunks until slot reuse.
        for (auto& chunk : rings[FrameSlot()])
            if (chunk.used)
                chunk.sealed = true;
        return true;
    }

    bool Gpu::SubmitTerrainReleaseGraphics(std::span<command_list* const> lists, fence_op copy) {
        if (!computeChain.enabled() || lists.empty())
            return false;
        SubmitDeferredTerrainCompute();
        FlushRingWrites();
        if (!computeChain.submit_graphics_release(*device, lists, copy))
            return false;
        for (auto& chunk : rings[FrameSlot()])
            if (chunk.used)
                chunk.sealed = true;
        return true;
    }

    std::span<command_list* const> Gpu::RecordGraphicsJobs(std::span<const recording_job> jobs) {
        if (!settings.parallelSceneRecording || jobs.empty())
            return {};
        if (!uploadRecorder)
            uploadRecorder = std::make_unique<parallel_recorder>(settings.recordingWorkers);
        return uploadRecorder->record(*device, queue_type::graphics, jobs, true);
    }

    void Gpu::FlushAtFrameStart(command_list& list, fence_op* completion) {
        // Only the frame-start path may record deferred acquisition into the
        // caller's list. Other flush callers still submit their own acquire list.
        fence_op* deferred = liveUploadWindow ? completion : nullptr;
        FlushLiveUploads(list, deferred);
        FlushImpl(list, deferred);
        SubmitDeferredTerrainCompute();
    }

}
