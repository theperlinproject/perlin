#pragma once
#include <cstdint>
namespace perlin::gpu {
    constexpr bool ReversePackWinding(float modelDeterminant) {
        return modelDeterminant >= 0.0f;
    }
    constexpr float PackTangentSign(float bitangentDot) {
        return bitangentDot < 0.0f ? -1.0f : 1.0f;
    }
    // A fallback textured program must not replace the normals/material G-buffers
    // with the enchantment overlay. Explicit pack glint programs keep their own outputs.
    constexpr bool PackGlintWritesAttachment(bool explicitProgram, int colorIndex) {
        return explicitProgram || colorIndex == 0;
    }
}
