#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/renderer/gpu/DepthClearPolicy.hpp"
#include <conduit/types.hpp>
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace perlin;

int main() {
    struct LegacyTextureDesc {
        float unrelated = 42.0f;
    };
    LegacyTextureDesc legacy;
    gpu::SetOptimizedDepthClear(legacy, true);
    if (legacy.unrelated != 42.0f || gpu::DepthClearValue(true) != 0.0f ||
        gpu::DepthClearValue(false) != 1.0f)
        return 1;
    struct NewTextureDesc {
        float optimized_depth_clear = 1.0f;
    };
    NewTextureDesc current;
    gpu::SetOptimizedDepthClear(current, true);
    if (current.optimized_depth_clear != gpu::DepthClearValue(true))
        return 2;
    gpu::SetOptimizedDepthClear(current, false);
    if (current.optimized_depth_clear != gpu::DepthClearValue(false))
        return 3;
    // In the real descriptor, test the member when supplied by Conduit.
    const auto checkActual = []<class Desc>(Desc desc) {
        if constexpr (requires { desc.optimized_depth_clear; }) {
            if (desc.optimized_depth_clear != 1.0f)
                return false;
            gpu::SetOptimizedDepthClear(desc, true);
            if (desc.optimized_depth_clear != 0.0f)
                return false;
            gpu::SetOptimizedDepthClear(desc, false);
            if (desc.optimized_depth_clear != 1.0f)
                return false;
        } else {
            gpu::SetOptimizedDepthClear(desc, true);
        }
        return true;
    };
    if (!checkActual(conduit::texture_desc{}))
        return 4;
    constexpr uint32_t quad[] = {0, 1, 2, 0, 2, 3};
    unsigned checks = 0;
    for (bool shadow : {false, true}) {
        for (uint32_t glyphs = 0; glyphs < 128; ++glyphs) {
            std::vector<uint32_t> vertices, shadowIndices, textIndices, expected;
            const auto emit = [&](uint32_t color, std::vector<uint32_t>& indices) {
                const auto base = static_cast<uint32_t>(vertices.size());
                for (uint32_t i = 0; i < 4; ++i)
                    vertices.push_back(color + i);
                for (uint32_t i : quad)
                    indices.push_back(base + i);
            };
            for (uint32_t g = 0; g < glyphs; ++g) {
                if (shadow)
                    emit(1000 + g * 4, shadowIndices);
                emit(2000 + g * 4, textIndices);
            }
            if (shadow)
                for (uint32_t g = 0; g < glyphs; ++g)
                    for (uint32_t i : quad)
                        expected.push_back(1000 + g * 4 + i);
            for (uint32_t g = 0; g < glyphs; ++g)
                for (uint32_t i : quad)
                    expected.push_back(2000 + g * 4 + i);
            entity::FinishNametagGlyphs(shadowIndices, textIndices);
            if (shadowIndices.size() != expected.size())
                return 5;
            for (size_t i = 0; i < expected.size(); ++i) {
                if (shadowIndices[i] >= vertices.size() || vertices[shadowIndices[i]] != expected[i])
                    return 6;
                ++checks;
            }
        }
    }
    std::cout << checks << " ordered nametag index comparisons and depth clear policies passed\n";
}
