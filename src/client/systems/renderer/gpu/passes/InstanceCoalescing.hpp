#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <utility>

namespace perlin::gpu {
    // If a compute upload or descriptor allocation fails, replay the exact
    // indexed arguments that would have gone to the shader.
    template <class Entry, class Emit>
    bool ReplayUiArguments(std::span<const Entry> entries, uint64_t offset, uint32_t count, Emit emit) {
        constexpr size_t stride = 5 * sizeof(uint32_t);
        const uint64_t first = offset / stride;
        if (offset % stride || first > entries.size() || count > entries.size() - first)
            return false;
        for (const auto& entry : entries.subspan(static_cast<size_t>(first), count)) {
            const auto& cmd = entry.command;
            emit(cmd[0], cmd[1], cmd[2], static_cast<int32_t>(cmd[3]), cmd[4]);
        }
        return true;
    }

    enum class OpaqueOrder { Ordered, Partition, Group };

    // The caller has already split at barriers. A single opaque state needs
    // at most a stable partition, even if shadows and glint are interleaved.
    template <class Draw, class KeyFor>
    OpaqueOrder ClassifyOpaqueOrder(std::span<const Draw> draws, size_t opaque, KeyFor keyFor) {
        size_t first = 0;
        while (first < draws.size() && !draws[first].reorderable)
            ++first;
        if (first == draws.size())
            return OpaqueOrder::Ordered;
        const auto key = keyFor(draws[first]);
        size_t next = first + 1, end = draws.size();
        size_t last = first, knownOpaqueEnd = 0;
        // Avoid scanning a long matching prefix twice when states change
        // in runs. These probes only reject, never establish equality.
        if (opaque >= 16) {
            while (next < end && !draws[next].reorderable)
                ++next;
            if (next == end || keyFor(draws[next]) != key)
                return OpaqueOrder::Group;
            ++next;
            while (!draws[end - 1].reorderable)
                --end;
            knownOpaqueEnd = end;
            --end;
            if (keyFor(draws[end]) != key)
                return OpaqueOrder::Group;
            const size_t middle = first + (end - first) / 2;
            if (draws[middle].reorderable && keyFor(draws[middle]) != key)
                return OpaqueOrder::Group;
        }
        for (size_t i = next; i < end; ++i) {
            if (!draws[i].reorderable)
                continue;
            if (keyFor(draws[i]) != key)
                return OpaqueOrder::Group;
            last = i;
        }
        return std::max(last + 1, knownOpaqueEnd) == opaque ? OpaqueOrder::Ordered : OpaqueOrder::Partition;
    }

    // Ranged HUD triangles share the same uploaded transform. Extend the
    // previous draw in place without changing index, texture or clip order.
    template <class Draw> bool JoinHudTriangles(Draw& a, const Draw& b) {
        if (!a.builtinInstances || !b.builtinInstances || !a.instances || !a.indices ||
            a.instanceCount != 1 || b.instanceCount != 1 || a.indirectDraws || b.indirectDraws ||
            a.runCount || b.runCount || a.baseVertex != b.baseVertex ||
            a.countBuffer || b.countBuffer || a.compactParticles || b.compactParticles ||
            a.cullable || b.cullable || !a.count || !b.count || a.count % 3 || b.count % 3 ||
            uint64_t{a.first} + a.count != b.first || uint64_t{b.first} + b.count > UINT32_MAX ||
            a.instances != b.instances || a.instanceOffset != b.instanceOffset ||
            a.pipeline != b.pipeline || a.textures != b.textures || a.uniformChunk != b.uniformChunk ||
            a.uniformOffset != b.uniformOffset || a.vertexOffset != b.vertexOffset ||
            a.vertices != b.vertices || a.indices != b.indices || a.indexOffset != b.indexOffset ||
            a.indexType != b.indexType || a.scissor != b.scissor ||
            (a.scissor && (a.rect.x != b.rect.x || a.rect.y != b.rect.y ||
                           a.rect.width != b.rect.width || a.rect.height != b.rect.height)))
            return false;
        a.count += b.count;
        return true;
    }

    template <class Draw> bool SameInstanceCull(const Draw& a, const Draw& b) {
        return a.cullable == b.cullable &&
               (!a.cullable || std::memcmp(a.bounds, b.bounds, sizeof(a.bounds)) == 0);
    }
    template <class Draw> constexpr bool CanCoalesceInstances(const Draw& a, const Draw& b, uint64_t stride) {
        // A direct instanced draw must consume the same vertex/index range and
        // contiguous instance records. State, order and scissor are immutable.
        if (!stride || !a.instances || !a.indices || a.indirectDraws || b.indirectDraws || a.countBuffer ||
            b.countBuffer || !a.instanceCount || !b.instanceCount ||
            b.instanceCount > std::numeric_limits<uint32_t>::max() - a.instanceCount ||
            b.instanceOffset < a.instanceOffset ||
            (b.instanceOffset - a.instanceOffset) / stride != a.instanceCount ||
            (b.instanceOffset - a.instanceOffset) % stride != 0)
            return false;
        return a.pipeline == b.pipeline && a.uniformChunk == b.uniformChunk &&
               a.uniformOffset == b.uniformOffset && a.textures == b.textures && a.vertices == b.vertices &&
               a.vertexOffset == b.vertexOffset && a.indices == b.indices && a.indexOffset == b.indexOffset &&
               a.indexType == b.indexType && a.first == b.first && a.count == b.count &&
               a.instances == b.instances && a.scissor == b.scissor &&
               (!a.scissor || (a.rect.x == b.rect.x && a.rect.y == b.rect.y && a.rect.width == b.rect.width &&
                               a.rect.height == b.rect.height));
    }
    // Runtime shader packs can observe per-draw/instance IDs. Only merge known
    // builtin instance streams, and preserve order, all bindings and cull bounds.
    template <class Draw>
    constexpr bool CanCoalesceBuiltinInstances(const Draw& a, const Draw& b, uint64_t stride,
                                               bool preserveCull) {
        return a.builtinInstances && b.builtinInstances && !a.compactParticles && !b.compactParticles &&
               (!preserveCull || SameInstanceCull(a, b)) && CanCoalesceInstances(a, b, stride);
    }

    template <class Draw>
    constexpr size_t CoalesceBuiltinInstances(std::span<Draw> draws, uint64_t stride, bool preserveCull) {
        size_t written = 0;
        for (size_t i = 0; i < draws.size(); ++i) {
            if (written && CanCoalesceBuiltinInstances(draws[written - 1], draws[i], stride, preserveCull)) {
                Draw& previous = draws[written - 1];
                previous.instanceCount += draws[i].instanceCount;
                // A later sphere test is valid only when both bounds matched.
                if (!preserveCull)
                    previous.cullable = false;
                continue;
            }
            if (written != i)
                draws[written] = std::move(draws[i]);
            ++written;
        }
        return written;
    }

}
