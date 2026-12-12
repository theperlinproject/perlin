#pragma once

#include "world/movement/PerlinBlockOffset.hpp"

namespace perlin::physics {
    // Bedrock anchors both stalk widths at (0.5, 0.5), rather than centering them.
    inline constexpr bds::BlockRandomOffset kBambooOffset{
        {{{-0.25f, 0.25f, 16}, {0, 0, 0}, {-0.25f, 0.25f, 16}}}};

    inline constexpr float BambooWidth(bool thick) {
        return thick ? 3.0f / 16.0f : 2.0f / 16.0f;
    }
    inline constexpr float kBambooMin = 0.5f;

    // The baked Java stalk models are centered. Move the entire model (including
    // leaves) onto Bedrock's collision shape, without rescaling its geometry.
    inline bds::Float3 BambooModelOffset(bds::BlockPosition position, bool thick) {
        auto offset = bds::GenerateBlockOffset(kBambooOffset, position);
        const float shift = BambooWidth(thick) * 0.5f;
        offset.x += shift;
        offset.z += shift;
        return offset;
    }
}
