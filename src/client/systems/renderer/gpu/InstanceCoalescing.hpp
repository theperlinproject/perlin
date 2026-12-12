#pragma once
#include <cstdint>
#include <cstring>
#include <limits>

namespace perlin::gpu {
    template <class Draw> bool SameInstanceCull(const Draw& a, const Draw& b) {
        return a.cullable == b.cullable &&
               (!a.cullable || std::memcmp(a.bounds, b.bounds, sizeof(a.bounds)) == 0);
    }
    template <class Draw> bool CanCoalesceInstances(const Draw& a, const Draw& b, uint64_t stride) {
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
    bool CanCoalesceBuiltinInstances(const Draw& a, const Draw& b, uint64_t stride, bool preserveCull) {
        return a.builtinInstances && b.builtinInstances && !a.compactParticles && !b.compactParticles &&
               (!preserveCull || SameInstanceCull(a, b)) && CanCoalesceInstances(a, b, stride);
    }

}
