#pragma once
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include <glm/glm.hpp>

namespace perlin::post {
    constexpr conduit::format kPostColor = conduit::format::rgba8_unorm;
    constexpr conduit::format kPostDepth = conduit::format::d32_float;

    constexpr float kOrigin = 0.0f;
    constexpr conduit::texture_usage kColorRt =
        conduit::texture_usage::color_target | conduit::texture_usage::sampled |
        conduit::texture_usage::copy_src | conduit::texture_usage::copy_dst;
    void StoreMatrix(const glm::dmat4& m, float* out);
    conduit::texture_handle MakeTarget(gpu::Gpu& gpu, uint32_t w, uint32_t h, conduit::format format,
                                       conduit::texture_usage usage, const char* name,
                                       bool reversedDepth = false);

}
