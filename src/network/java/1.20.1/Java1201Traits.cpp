#include "network/java/1.20.1/Java1201Traits.hpp"

#include <algorithm>
#include <bit>

namespace perlin::java::v763 {
    namespace {
#include "network/java/1.20.1/Java1201Traits.inc"
    }

    const BlockTraits* Properties(uint32_t state) {
        return state < std::size(stateIndices) ? &properties[stateIndices[state]] : nullptr;
    }

    bool Suffocates(uint32_t state) {
        return state < std::size(stateIndices) && (suffocatingStates[state / 64] & (1ULL << (state % 64)));
    }

    std::span<const Bounds> Boxes(ShapeSlice slice) {
        if (size_t(slice.first) + slice.count > std::size(bounds))
            return {};

        return std::span<const Bounds>(bounds).subspan(slice.first, slice.count);
    }

    std::array<double, 3> BlockOffset(const BlockTraits& block, int x, int z) {
        if (block.offsetXZ == 0)
            return {};

        // X overflows in 32 bits before the signed result is widened in Java.
        const auto mixedX = std::bit_cast<int32_t>(uint32_t(x) * 3129871u);
        const uint64_t seed = uint64_t(mixedX) ^ (uint64_t(z) * 116129781u);
        const auto bits = (seed * seed * 42317861u + seed * 11u) >> 16;
        const double limit = block.offsetXZ;
        const double dx = (float(bits & 15) / 15.f - 0.5) * 0.5;
        const double dy = (float((bits >> 4) & 15) / 15.f - 1.0) * block.offsetY;
        const double dz = (float((bits >> 8) & 15) / 15.f - 0.5) * 0.5;

        return {std::clamp(dx, -limit, limit), dy, std::clamp(dz, -limit, limit)};
    }

    uint32_t MapPixel(uint8_t color) {
        return mapPixels[color];
    }

    const ItemTraits* ItemProperties(uint32_t item) {
        return item < std::size(items) ? &items[item] : nullptr;
    }

    const EntitySize* DimensionsForEntity(uint32_t type) {
        return type < std::size(dimensions) ? &dimensions[type] : nullptr;
    }
}
