#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <vector>
#include "perlin/abi.hpp"
#include "render/UiPrimitives.hpp"

namespace perlin::mods::gfx_detail {
    struct Range {
        uint32_t texture = 0, first = 0, count = 0;
        std::array<float, 4> clip{};
    };
    struct Geometry {
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<Range> ranges;
    };
    inline bool ValidateVertices(std::span<const uint8_t> bytes) {
        if (bytes.size() % sizeof(abi::GfxVertex))
            return false;
        for (size_t offset = 0; offset < bytes.size(); offset += sizeof(abi::GfxVertex)) {
            abi::GfxVertex v;
            std::memcpy(&v, bytes.data() + offset, sizeof(v));
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.u) || !std::isfinite(v.v))
                return false;
        }
        return true;
    }
    // Validate offsets, finite coordinates and total referenced work. Commands may
    // overlap index ranges, so limiting the input index count alone is insufficient.
    inline bool Decode(std::span<const uint8_t> blob, Geometry* out = nullptr) {
        using namespace abi;
        if (blob.size() < sizeof(GfxHeader) || blob.size() > kGfxMaxBytes)
            return false;
        GfxHeader h;
        std::memcpy(&h, blob.data(), sizeof(h));
        if (h.flags & ~kGfxIndex32 || h.vertexCount > kGfxMaxVertices ||
            h.indexCount > 4u * kGfxMaxVertices || h.commandCount > 65536)
            return false;
        const size_t stride = h.flags & kGfxIndex32 ? 4 : 2;
        const uint64_t need = sizeof(h) + uint64_t(h.vertexCount) * sizeof(GfxVertex) +
                              uint64_t(h.indexCount) * stride + uint64_t(h.commandCount) * sizeof(GfxCmd);
        if (need != blob.size())
            return false;
        const auto* vtx = blob.data() + sizeof(h);
        const auto* idx = vtx + size_t(h.vertexCount) * sizeof(GfxVertex);
        const auto* cmds = idx + size_t(h.indexCount) * stride;
        if (out) {
            out->vertices.clear();
            out->indices.clear();
            out->ranges.clear();
            out->vertices.reserve(h.vertexCount);
            out->indices.reserve(h.indexCount);
        }
        for (uint32_t i = 0; i < h.vertexCount; ++i) {
            GfxVertex v;
            std::memcpy(&v, vtx + size_t(i) * sizeof(v), sizeof(v));
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.u) || !std::isfinite(v.v))
                return false;
            if (out)
                out->vertices.push_back({v.x, v.y, 0, v.color, v.u, v.v});
        }
        uint64_t referenced = 0;
        for (uint32_t i = 0; i < h.commandCount; ++i) {
            GfxCmd c;
            std::memcpy(&c, cmds + size_t(i) * sizeof(c), sizeof(c));
            if (c.indexCount % 3 || uint64_t(c.indexOffset) + c.indexCount > h.indexCount ||
                c.vertexOffset > h.vertexCount)
                return false;
            for (float f : c.clip)
                if (!std::isfinite(f))
                    return false;
            referenced += c.indexCount;
            if (referenced > 4u * kGfxMaxVertices)
                return false;
            if (!c.indexCount)
                continue;
            const uint32_t first = out ? static_cast<uint32_t>(out->indices.size()) : 0;
            for (uint32_t j = 0; j < c.indexCount; ++j) {
                uint32_t v = 0;
                const auto* at = idx + size_t(c.indexOffset + j) * stride;
                if (stride == 4)
                    std::memcpy(&v, at, 4);
                else {
                    uint16_t narrow;
                    std::memcpy(&narrow, at, 2);
                    v = narrow;
                }
                if (uint64_t(v) + c.vertexOffset >= h.vertexCount)
                    return false;
                if (out)
                    out->indices.push_back(v + c.vertexOffset);
            }
            if (out) {
                if (!out->ranges.empty() && out->ranges.back().texture == c.texture &&
                    out->ranges.back().clip == c.clip)
                    out->ranges.back().count += c.indexCount;
                else
                    out->ranges.push_back({c.texture, first, c.indexCount, c.clip});
            }
        }
        return true;
    }
    inline int ClipEdge(float edge, float scale, float offset, int limit, bool upper) {
        const double transformed = double(edge) * scale + offset;
        const double rounded = upper ? std::ceil(transformed) : std::floor(transformed);
        return static_cast<int>(std::clamp(rounded, 0.0, double(limit)));
    }
}
