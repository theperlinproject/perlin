#pragma once
#include "client/systems/gfx/Tessellator.hpp"
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>

namespace perlin::gpu {
    // Exact conversion only. Never round a custom model's texture coordinates.
    inline bool ExactHalf(float value, uint16_t& out) noexcept {
        const uint32_t b = std::bit_cast<uint32_t>(value), mag = b & 0x7fffffffu;
        const uint32_t sign = (b >> 16) & 0x8000u;
        if (!mag) {
            out = static_cast<uint16_t>(sign);
            return true;
        }
        const int e = static_cast<int>((b >> 23) & 255u) - 127;
        if (e < -24 || e > 15)
            return false;
        const uint32_t frac = b & 0x7fffffu;
        if (e >= -14) {
            if (frac & 0x1fffu)
                return false;
            out = static_cast<uint16_t>(sign | (static_cast<uint32_t>(e + 15) << 10) | (frac >> 13));
        } else {
            const uint32_t sig = frac | 0x800000u;
            const int shift = -e - 1;
            if (sig & ((1u << shift) - 1u))
                return false;
            out = static_cast<uint16_t>(sign | (sig >> shift));
        }
        return true;
    }
    using mesh::ExactNormalHalf;
    inline bool HalfUv(const Vertex& v) noexcept {
        return ExactNormalHalf(v.u) && ExactNormalHalf(v.v);
    }
    inline bool HalfPosition(const Vertex& v) noexcept {
        return ExactNormalHalf(v.x) && ExactNormalHalf(v.y) && ExactNormalHalf(v.z);
    }
    struct HalfTerrainLayout {
        bool uv = false, position = false;
    };
    inline HalfTerrainLayout CheckHalfTerrainLayout(std::span<const Vertex> vertices,
                                                    bool checkPosition) noexcept {
        bool position = checkPosition;
        for (const Vertex& v : vertices) {
            if (!HalfUv(v))
                return {};
            if (position && !HalfPosition(v))
                position = false;
        }
        return {true, position};
    }
    inline HalfTerrainLayout PreparedHalfTerrainLayout(const Tessellator& tess, bool checkPosition) noexcept {
        const auto cached = tess.PreparedHalfLayout();
        if (cached.known)
            return {cached.uv, checkPosition && cached.position};
        return CheckHalfTerrainLayout(tess.Vertices(), checkPosition);
    }
    // Only call after every source UV has passed HalfUv. No second
    // representability check or subnormal conversion in the upload loop.
    inline uint16_t ValidatedNormalHalf(float value) noexcept {
        const uint32_t bits = std::bit_cast<uint32_t>(value);
        const uint32_t mag = bits & 0x7fffffffu;
        return static_cast<uint16_t>(((bits >> 16) & 0x8000u) | (mag ? (mag - 0x38000000u) >> 13 : 0u));
    }
    inline void PackValidatedHalfUv(const Vertex& v, uint8_t* out) noexcept {
        const uint16_t uv[2] = {ValidatedNormalHalf(v.u), ValidatedNormalHalf(v.v)};
        std::memcpy(out, &v, 16);
        std::memcpy(out + 16, uv, 4);
        std::memcpy(out + 20, &v.light, 4);
    }
    // Native float4 vertex fetch supplies the first three components to
    // the existing float3 position input. The fourth component is unused.
    inline void PackValidatedHalfPosition(const Vertex& v, uint8_t* out) noexcept {
        const uint16_t position[4] = {ValidatedNormalHalf(v.x), ValidatedNormalHalf(v.y),
                                      ValidatedNormalHalf(v.z), 0x3c00u};
        const uint16_t uv[2] = {ValidatedNormalHalf(v.u), ValidatedNormalHalf(v.v)};
        std::memcpy(out, position, 8);
        std::memcpy(out + 8, &v.rgba, 4);
        std::memcpy(out + 12, uv, 4);
        std::memcpy(out + 16, &v.light, 4);
    }
    inline void PackHalfUv(const Vertex& v, uint8_t* out) noexcept {
        uint16_t uv[2]{};
        ExactHalf(v.u, uv[0]);
        ExactHalf(v.v, uv[1]);
        std::memcpy(out, &v, 16);
        std::memcpy(out + 16, uv, 4);
        std::memcpy(out + 20, &v.light, 4);
    }
}
